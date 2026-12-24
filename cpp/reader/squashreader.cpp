// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later
#define FUSE_USE_VERSION 31
#include <fuse.h>
#include <cstring>
#include <climits>
#include "squashreader.h"
#include "readersession.h"

#include <sqfs/compressor.h>
#include <sqfs/data_reader.h>
#include <sqfs/dir.h>
#include <sqfs/dir_reader.h>
#include <sqfs/error.h>
#include <sqfs/inode.h>
#include <sqfs/id_table.h>
#include <sqfs/io.h>
#include <sqfs/super.h>

#include <QString>
#include <algorithm>
#include <array>
#include <cerrno>
#include <fcntl.h>
#include <optional>
#include <set>
#include <system_error>
#include <unistd.h>
#include <utility>
#include <filesystem>
#include <stdexcept>
#include <sys/stat.h>
#include <vector>

#include <openssl/evp.h>
#include <map>
#include <QDateTime>
#include <charconv>
#include <iostream>

namespace image {
namespace {
using Json = nlohmann::json;
template<class T> using Object = std::unique_ptr<T, decltype(&sqfs_destroy)>;
using Inode = std::unique_ptr<sqfs_inode_generic_t, decltype(&sqfs_free)>;

void check(int code) {
  if (code != 0)
    throw std::runtime_error("SquashFS read failed (" + std::to_string(code) + ")");
}

uint64_t length(sqfs_inode_generic_t const *inode) {
  sqfs_u64 size = 0;
  check(sqfs_inode_get_file_size(inode, &size));
  return size;
}

QString folded(std::string const &name) {
  return QString::fromUtf8(name).normalized(QString::NormalizationForm_C).toCaseFolded();
}

class File final : public Member {
  sqfs_data_reader_t *data;
  Inode inode;
  uint64_t bytes;
public:
  File(sqfs_data_reader_t *data, Inode inode, uint64_t bytes)
      : data(data), inode(std::move(inode)), bytes(bytes) {}
  uint64_t size() const override { return bytes; }
  size_t read(uint64_t offset, std::span<char> output) const override {
    if (offset >= bytes || output.empty()) return 0;
    const auto count = std::min<uint64_t>({bytes - offset, output.size(), 128 * 1024});
    auto n = sqfs_data_reader_read(data, inode.get(), offset, output.data(), count);
    if (n < 0) check(n);
    return static_cast<size_t>(n);
  }
};

[[noreturn]] void failWrite(char const *what) {
  throw std::system_error(errno, std::generic_category(), what);
}

struct Descriptor {
  int fd;
  explicit Descriptor(int value) : fd(value) {
    if (fd < 0) failWrite("Cannot open extraction destination");
  }
  Descriptor(Descriptor const &) = delete;
  Descriptor &operator=(Descriptor const &) = delete;
  ~Descriptor() { if (fd >= 0) ::close(fd); }
};

bool localLink(std::string const &target) {
  const std::filesystem::path link(target);
  return !target.empty() && !link.is_absolute() && !target.contains('\0') &&
         std::find(link.begin(), link.end(), "..") == link.end();
}

class SquashReader final : public IndexedReader, public Search {
  sqfs_super_t super{};
  Object<sqfs_file_t> file{nullptr, sqfs_destroy};
  Object<sqfs_compressor_t> codec{nullptr, sqfs_destroy};
  Object<sqfs_dir_reader_t> dirs{nullptr, sqfs_destroy};
  mutable Object<sqfs_data_reader_t> data{nullptr, sqfs_destroy};

  Inode lookup(std::string const &path) const {
    if (!path.starts_with('/') || path.size() > 65535 || path.find("//") != path.npos ||
        path.find('\0') != path.npos)
      throw std::invalid_argument("Invalid image path");
    for (auto const &part : std::filesystem::path(path))
      if (part == "." || part == "..") throw std::invalid_argument("Invalid path component");
    sqfs_inode_generic_t *raw = nullptr;
    const int result = sqfs_dir_reader_find_by_path(dirs.get(), nullptr, path.c_str(), &raw);
    if (result == SQFS_ERROR_NO_ENTRY || result == SQFS_ERROR_NOT_DIR) return {nullptr, sqfs_free};
    check(result);
    return {raw, sqfs_free};
  }

  std::optional<std::string> nextPath(std::string const &parent) const {
    sqfs_dir_entry_t *raw = nullptr;
    const int rc = sqfs_dir_reader_read(dirs.get(), &raw);
    if (rc > 0) return {};
    check(rc);
    std::unique_ptr<sqfs_dir_entry_t, decltype(&sqfs_free)> entry(raw, sqfs_free);
    std::string name(reinterpret_cast<char const *>(raw->name), size_t(raw->size) + 1);
    if (name.empty() || name == "." || name == ".." || name.find('/') != name.npos ||
        name.find('\0') != name.npos || !QByteArrayView(name).isValidUtf8())
      throw std::runtime_error("Unrepresentable SquashFS entry name");
    auto path = parent == "/" ? "/" + name : parent + "/" + name;
    if (path.size() > 65535) throw std::length_error("SquashFS path too long");
    return path;
  }

  // Each cursor has one active directory. Keep only directory paths for the
  // next traversal step, never the entire hierarchy or any file contents.
  Json enumerate(std::string const &root, size_t budget, QString const &needle,
                 size_t skip, std::string const &filter) const {
    const bool search = !needle.isEmpty();
    Json rows = Json::array();
    std::vector<std::string> pending{root};
    size_t pendingBytes = root.size();
    bool truncated = false;
    while (!pending.empty() && !truncated) {
      auto parent = std::move(pending.back());
      pending.pop_back();
      pendingBytes -= parent.size();
      auto dir = lookup(parent);
      if (!dir || !S_ISDIR(dir->base.mode)) throw std::invalid_argument("Expected a directory");
      check(sqfs_dir_reader_open_dir(dirs.get(), dir.get(), 0));
      while (true) {
        auto next = nextPath(parent);
        if (!next) break;
        auto const &path = *next;
        auto name = path.substr(path.rfind('/') + 1);
        sqfs_inode_generic_t *child = nullptr;
        check(sqfs_dir_reader_get_inode(dirs.get(), &child));
        Inode inode(child, sqfs_free);
        const auto mode = inode->base.mode;
        const bool folder = S_ISDIR(mode);
        if (search) {
          if (folder) {
            pendingBytes += path.size();
            if (pendingBytes > (16U << 20) || pending.size() >= 131072)
              throw std::length_error("SquashFS directory queue too large");
            pending.push_back(path);
          }
          if ((filter == "folder" && !folder) || (filter == "file" && !S_ISREG(mode)) ||
              !folded(name).contains(needle)) continue;
          if (skip) { --skip; continue; }
          if (rows.size() == 500) { truncated = true; break; }
        }
        Json row{{"path", path}, {"name", name}, {"mode", mode}, {"is_dir", folder},
                 {"size", S_ISREG(mode) ? Json(length(inode.get())) : Json(nullptr)}};
        auto bytes = row.dump().size() + 1;
        if (bytes > budget) {
          if (!search || rows.empty()) throw std::length_error("Listing exceeds reader budget");
          truncated = true;
          break;
        }
        budget -= bytes;
        rows.push_back(std::move(row));
      }
    }
    Json result{{"entries", std::move(rows)}};
    if (search) result["truncated"] = truncated;
    return result;
  }

public:
  explicit SquashReader(char const *path) {
    file.reset(sqfs_open_file(path, SQFS_FILE_OPEN_READ_ONLY));
    if (!file) throw std::runtime_error("Cannot open SquashFS image");
    check(sqfs_super_read(&super, file.get()));
    sqfs_compressor_config_t cfg{};
    check(sqfs_compressor_config_init(&cfg, static_cast<SQFS_COMPRESSOR>(super.compression_id),
                                      super.block_size, SQFS_COMP_FLAG_UNCOMPRESS));
    sqfs_compressor_t *raw = nullptr;
    check(sqfs_compressor_create(&cfg, &raw));
    codec.reset(raw);
    dirs.reset(sqfs_dir_reader_create(&super, codec.get(), file.get(), 0));
    if (!dirs) throw std::runtime_error("Cannot open SquashFS directories");
  }
  void walk(Visitor const &visit, bool) const override {
    if (super.bytes_used > file->get_size(file.get()) || super.bytes_used < sizeof(sqfs_super_t))
      throw std::runtime_error("Invalid SquashFS image length");
    Object<sqfs_id_table_t> ids(sqfs_id_table_create(0), sqfs_destroy);
    if (!ids) throw std::runtime_error("Cannot allocate SquashFS ID table");
    check(sqfs_id_table_read(ids.get(), file.get(), &super, codec.get()));
    std::vector<std::string> pending{"/"};
    size_t queued = 1;
    std::set<uint32_t> directories;
    auto describe = [&](auto const &inode) {
      Entry item;
      item.mode = inode->base.mode;
      item.seconds = inode->base.mod_time;
      check(sqfs_id_table_index_to_id(ids.get(), inode->base.uid_idx, &item.uid));
      check(sqfs_id_table_index_to_id(ids.get(), inode->base.gid_idx, &item.gid));
      if (S_ISREG(item.mode)) item.size = length(inode.get());
      if (S_ISLNK(item.mode))
        item.target.assign(reinterpret_cast<char const *>(inode->extra), inode->payload_bytes_used);
      if (S_ISCHR(item.mode) || S_ISBLK(item.mode))
        item.device = inode->base.type == SQFS_INODE_EXT_CDEV || inode->base.type == SQFS_INODE_EXT_BDEV
                        ? inode->data.dev_ext.devno : inode->data.dev.devno;
      return item;
    };
    while (!pending.empty()) {
      auto parent = std::move(pending.back());
      pending.pop_back();
      queued -= parent.size();
      auto dir = lookup(parent);
      if (!dir || !S_ISDIR(dir->base.mode) || !directories.insert(dir->base.inode_number).second)
        throw std::runtime_error("Invalid SquashFS directory tree");
      if (parent == "/") describe(dir);
      check(sqfs_dir_reader_open_dir(dirs.get(), dir.get(), 0));
      // A visitor may open a file, which repositions the directory cursor.
      std::vector<std::pair<std::string, Entry>> files;
      size_t bytes = 0;
      while (auto path = nextPath(parent)) {
        sqfs_inode_generic_t *raw = nullptr;
        check(sqfs_dir_reader_get_inode(dirs.get(), &raw));
        Inode inode(raw, sqfs_free);
        auto item = describe(inode);
        if (S_ISDIR(item.mode)) {
          queued += path->size();
          if (queued > (16U << 20) || pending.size() >= 131072)
            throw std::length_error("SquashFS directory queue too large");
          pending.push_back(*path);
        }
        bytes += path->size() + item.target.size() + sizeof(Entry);
        if (bytes > (64U << 20)) throw std::length_error("SquashFS directory too large");
        files.emplace_back(std::move(*path), std::move(item));
      }
      for (auto &[path, item] : files) visit(std::move(path), std::move(item));
    }
  }

  Json metadata() const {
    return {{"format", "SquashFS"},
            {"version", {{"major", super.version_major}, {"minor", super.version_minor}}},
            {"block_size", super.block_size}, {"inode_count", super.inode_count},
            {"created_on", QDateTime::fromSecsSinceEpoch(super.modification_time).toUTC()
                               .toString(Qt::ISODate).toStdString()}};
  }

  Json entry(std::string const &path) const {
    auto node = lookup(path);
    if (!node) throw std::invalid_argument("Image entry not found");
    auto mode = node->base.mode;
    return {{"path", path}, {"name", path.substr(path.rfind('/') + 1)},
            {"mode", mode}, {"is_dir", !!S_ISDIR(mode)},
            {"size", S_ISREG(mode) ? Json(length(node.get())) : Json(nullptr)}};
  }
  int attributes(char const *path, struct stat *st) const {
    auto node = lookup(path);
    if (!node) return -ENOENT;
    *st = {};
    st->st_uid = ::getuid();
    st->st_gid = ::getgid();
    st->st_ino = node->base.inode_number;
    st->st_nlink = 1;
    st->st_mtime = st->st_ctime = st->st_atime = node->base.mod_time;
    const auto mode = node->base.mode;
    if (S_ISDIR(mode)) {
      st->st_mode = S_IFDIR | 0555;
      st->st_nlink = 2;
    } else if (S_ISREG(mode)) {
      st->st_mode = S_IFREG | 0444;
      const auto size = length(node.get());
      if (size > INT64_MAX) return -EOVERFLOW;
      st->st_size = static_cast<off_t>(size);
      st->st_blocks = size / 512 + (size % 512 != 0);
    } else if (S_ISLNK(mode)) {
      st->st_mode = S_IFLNK | 0777;
      st->st_size = node->payload_bytes_used;
    } else {
      // Expose the name but do not instantiate devices or IPC endpoints.
      st->st_mode = S_IFREG;
    }
    return 0;
  }

  int linkTarget(char const *path, char *buffer, size_t size) const {
    auto node = lookup(path);
    if (!node) return -ENOENT;
    if (!size || !S_ISLNK(node->base.mode)) return -EINVAL;
    std::string target(reinterpret_cast<char const *>(node->extra), node->payload_bytes_used);
    if (!localLink(target)) return -EACCES;
    if (target.size() >= size) return -ENAMETOOLONG;
    std::memcpy(buffer, target.c_str(), target.size() + 1);
    return 0;
  }

  int directory(char const *path, std::vector<std::string> &names) const {
    auto dir = lookup(path);
    if (!dir) return -ENOENT;
    if (!S_ISDIR(dir->base.mode)) return -ENOTDIR;
    check(sqfs_dir_reader_open_dir(dirs.get(), dir.get(), 0));
    names = {".", ".."};
    size_t bytes = 0;
    while (auto child = nextPath(path)) {
      auto name = child->substr(child->rfind('/') + 1);
      bytes += name.size() + sizeof(std::string);
      if (bytes > (32U << 20)) return -EOVERFLOW;
      names.push_back(std::move(name));
    }
    return 0;
  }

  int statistics(struct statvfs *st) const {
    *st = {};
    st->f_bsize = st->f_frsize = super.block_size;
    st->f_blocks = super.bytes_used / super.block_size + (super.bytes_used % super.block_size != 0);
    st->f_files = super.inode_count;
    st->f_namemax = 256;
    st->f_flag = ST_RDONLY | ST_NOSUID;
    return 0;
  }

  // The CLI owns an empty, private staging directory. Walk every output
  // component relative to its descriptor, never through an extracted link.
  void extract(char const *destination, std::span<char *> requested) const {
    constexpr int flags = O_DIRECTORY | O_RDONLY | O_NOFOLLOW | O_CLOEXEC;
    Descriptor root(::open(destination, flags));
    if (!std::filesystem::is_empty(destination))
      throw std::invalid_argument("Expected an empty extraction directory");

    std::set<std::string> selected;
    if (requested.empty()) selected.insert("/");
    for (auto arg : requested) {
      std::string path(arg);
      if (!lookup(path)) throw std::invalid_argument("Selected item not found: " + path);
      selected.insert(path);
    }
    // Apply directory times after their children have been created. Only
    // keep link targets from this extraction, never from the source tree.
    struct Task { std::string path; bool finish; };
    std::vector<Task> pending;
    std::map<uint32_t, std::string> links;
    size_t linkBytes = 0;
    size_t queued = 0;
    auto enqueue = [&](std::string path, bool finish = false) {
      queued += path.size();
      if (queued > (16U << 20) || pending.size() >= 131072)
        throw std::length_error("SquashFS extraction queue too large");
      pending.push_back({std::move(path), finish});
    };
    for (auto const &path : selected) {
      auto parent = std::filesystem::path(path).parent_path();
      while (parent != "/" && !selected.contains(parent.string()))
        parent = parent.parent_path();
      if (path == "/" || !selected.contains(parent.string())) enqueue(path);
    }

    std::array<char, 128 * 1024> buffer;
    while (!pending.empty()) {
      auto [path, finish] = std::move(pending.back());
      pending.pop_back();
      queued -= path.size();
      auto inode = lookup(path);
      if (!inode) throw std::runtime_error("SquashFS entry disappeared");
      const auto mode = inode->base.mode;
      const auto relative = std::filesystem::path(path).relative_path();
      Descriptor parent(::dup(root.fd));
      for (auto const &part : relative.parent_path()) {
        if (::mkdirat(parent.fd, part.c_str(), 0700) && errno != EEXIST)
          failWrite("Cannot create output directory");
        Descriptor next(::openat(parent.fd, part.c_str(), flags));
        std::swap(parent.fd, next.fd);
      }
      auto name = relative.filename().string();
      const timespec times[] = {{0, UTIME_OMIT}, {static_cast<time_t>(inode->base.mod_time), 0}};
      if (finish) {
        Descriptor dir(path == "/" ? ::dup(root.fd) : ::openat(parent.fd, name.c_str(), flags));
        if (::futimens(dir.fd, times)) failWrite("Cannot restore directory time");
        continue;
      }
      if (S_ISDIR(mode)) {
        enqueue(path, true);
        if (path != "/" && ::mkdirat(parent.fd, name.c_str(), 0700))
          failWrite("Cannot create output directory");
        check(sqfs_dir_reader_open_dir(dirs.get(), inode.get(), 0));
        while (auto child = nextPath(path)) enqueue(std::move(*child));
      } else if (S_ISREG(mode)) {
        if (inode->base.type == SQFS_INODE_EXT_FILE && inode->data.file_ext.nlink > 1) {
          auto [it, first] = links.try_emplace(inode->base.inode_number, path);
          if (!first) {
            const auto previous = std::filesystem::path(it->second).relative_path();
            Descriptor source(::dup(root.fd));
            for (const auto &part : previous.parent_path()) {
              Descriptor next(::openat(source.fd, part.c_str(), flags));
              std::swap(source.fd, next.fd);
            }
            if (::linkat(source.fd, previous.filename().c_str(), parent.fd, name.c_str(), 0))
              failWrite("Cannot restore hard link");
            continue;
          }
          linkBytes += path.size();
          if (links.size() > 131072 || linkBytes > (16U << 20))
            throw std::length_error("SquashFS hard-link table too large");
        }
        auto input = open(path, UINT64_MAX);
        if (!input) throw std::runtime_error("Cannot open SquashFS member");
        Descriptor out(::openat(parent.fd, name.c_str(),
            O_CREAT | O_EXCL | O_WRONLY | O_NOFOLLOW | O_CLOEXEC, 0600));
        for (uint64_t offset = 0; offset < input->size();) {
          const size_t count = input->read(offset, buffer);
          if (!count) throw std::runtime_error("Unexpected end of SquashFS file");
          size_t done = 0;
          while (done < count) {
            auto n = ::write(out.fd, buffer.data() + done, count - done);
            if (n < 0 && errno == EINTR) continue;
            if (n < 0) failWrite("Cannot write SquashFS file");
            if (!n) throw std::runtime_error("Short output write");
            done += static_cast<size_t>(n);
          }
          offset += count;
        }
        if (::futimens(out.fd, times)) failWrite("Cannot restore file time");
        if (::fchmod(out.fd, 0600 | (mode & 0100))) failWrite("Cannot apply file mode");
        if (::close(std::exchange(out.fd, -1))) failWrite("Cannot finish output file");
      } else if (S_ISLNK(mode)) {
        std::string target(reinterpret_cast<char const *>(inode->extra), inode->payload_bytes_used);
        if (!localLink(target))
          throw std::runtime_error("Cannot extract a link with an absolute or parent path: " + path);
        if (::symlinkat(target.c_str(), parent.fd, name.c_str())) failWrite("Cannot create link");
        if (::utimensat(parent.fd, name.c_str(), times, AT_SYMLINK_NOFOLLOW))
          failWrite("Cannot restore symbolic link time");
      } else {
        throw std::runtime_error("Cannot extract special file: " + path);
      }
    }
  }

  Json children(std::string const &path, size_t budget) const override {
    return enumerate(path, budget, {}, 0, "all");
  }
  Search const *search() const override { return this; }
  Json find(std::string const &term, size_t skip, std::string const &filter) const override {
    auto needle = folded(term);
    if (needle.trimmed().isEmpty() || term.size() > 4096 || term.find('/') != term.npos)
      throw std::invalid_argument("Expected a filename search term");
    return enumerate("/", 2U << 20, needle, skip, filter);
  }
  std::unique_ptr<Member> open(std::string const &path, uint64_t limit) const override {
    auto inode = lookup(path);
    if (!inode || !S_ISREG(inode->base.mode)) return {};
    const auto bytes = length(inode.get());
    if (bytes > limit) return {};
    if (!data) {
      Object<sqfs_data_reader_t> reader(sqfs_data_reader_create(file.get(), super.block_size,
                                                               codec.get(), 0), sqfs_destroy);
      if (!reader) throw std::runtime_error("Cannot open SquashFS data");
      check(sqfs_data_reader_load_fragment_table(reader.get(), &super));
      data = std::move(reader);
    }
    return std::make_unique<File>(data.get(), std::move(inode), bytes);
  }
};

// Each mount runs one single-threaded FUSE loop. The SquashFS metadata
// cursor and decompression cache belong exclusively to that loop.
SquashReader &mountedReader() {
  return *static_cast<SquashReader *>(fuse_get_context()->private_data);
}

template<class F> int request(F fn) noexcept {
  try { return fn(); }
  catch (std::bad_alloc const &) { return -ENOMEM; }
  catch (std::invalid_argument const &) { return -EINVAL; }
  catch (...) { return -EIO; }
}

using Names = std::vector<std::string>;

fuse_operations mountOperations() {
  fuse_operations ops{};
  ops.getattr = [](const char *path, struct stat *st, fuse_file_info *) {
    return request([&] { return mountedReader().attributes(path, st); });
  };
  ops.statfs = [](const char *, struct statvfs *st) {
    return request([&] { return mountedReader().statistics(st); });
  };
  ops.readlink = [](const char *path, char *buf, size_t size) {
    return request([&] { return mountedReader().linkTarget(path, buf, size); });
  };
  ops.opendir = [](const char *path, fuse_file_info *fi) {
    return request([&] {
      auto names = std::make_unique<Names>();
      int rc = mountedReader().directory(path, *names);
      if (!rc) fi->fh = reinterpret_cast<uintptr_t>(names.release());
      return rc;
    });
  };
  ops.readdir = [](const char *, void *buf, fuse_fill_dir_t fill, off_t offset,
                   fuse_file_info *fi, fuse_readdir_flags) {
    if (offset < 0) return -EINVAL;
    auto const &names = *reinterpret_cast<Names *>(fi->fh);
    for (size_t i = offset; i < names.size(); ++i)
      if (fill(buf, names[i].c_str(), nullptr, i + 1, fuse_fill_dir_flags{})) break;
    return 0;
  };
  ops.releasedir = [](const char *, fuse_file_info *fi) {
    delete reinterpret_cast<Names *>(fi->fh);
    return 0;
  };
  ops.open = [](const char *path, fuse_file_info *fi) {
    return request([&] {
      if ((fi->flags & O_ACCMODE) != O_RDONLY || (fi->flags & O_TRUNC)) return -EROFS;
      auto member = mountedReader().open(path, INT64_MAX);
      if (!member) return -EACCES;
      fi->fh = reinterpret_cast<uintptr_t>(member.release());
      return 0;
    });
  };
  ops.read = [](const char *, char *buf, size_t size, off_t offset, fuse_file_info *fi) {
    return request([&] {
      if (offset < 0 || size > INT_MAX) return -EINVAL;
      auto const &member = *reinterpret_cast<Member *>(fi->fh);
      size_t done = 0;
      while (done < size && uint64_t(offset) + done < member.size()) {
        const auto count = member.read(uint64_t(offset) + done, {buf + done, size - done});
        if (!count) return -EIO;
        done += count;
      }
      return static_cast<int>(done);
    });
  };
  ops.release = [](const char *, fuse_file_info *fi) {
    delete reinterpret_cast<Member *>(fi->fh);
    return 0;
  };
  return ops;
}

}

int mountSquash(char const *path, char const *mountpoint) {
  const auto source = std::filesystem::canonical(path).string();
  const auto original = identity(source.c_str());
  SquashReader reader(source.c_str());
  struct stat st{};
  if (reader.attributes("/", &st) || !S_ISDIR(st.st_mode) ||
      original != identity(source.c_str()))
    throw std::runtime_error("Cannot open SquashFS root directory");
  std::string options = "ro,nodev,nosuid,noexec,default_permissions,subtype=squashfs,fsname=";
  for (char c : source) {
    if (c == ',' || c == '\\') options += '\\';
    options += c;
  }
  std::array<std::string, 5> args{"kairna-squashfs", "-s", "-o", options,
                                  std::filesystem::canonical(mountpoint).string()};
  std::array<char *, 6> argv{};
  for (size_t i = 0; i < args.size(); ++i) argv[i] = args[i].data();
  const auto ops = mountOperations();
  return fuse_main(static_cast<int>(args.size()), argv.data(), &ops, &reader);
}

void squashCommand(char **argv, int argc) {
  const std::string_view command(argv[1]);
  const auto original = identity(argv[2]);
  SquashReader reader(argv[2]);
  auto number = [](std::string_view raw) {
    uint64_t value{};
    auto end = raw.data() + raw.size();
    auto result = std::from_chars(raw.data(), end, value);
    if (result.ec != std::errc{} || result.ptr != end)
      throw std::invalid_argument("Invalid numeric argument");
    return value;
  };
  auto stream = [&](std::string const &path, uint64_t limit, EVP_MD_CTX *hash) {
    auto file = reader.open(path, limit);
    if (!file) throw std::invalid_argument("Missing, non-regular or oversized image member");
    std::array<char, 128 * 1024> buffer;
    for (uint64_t pos = 0; pos < file->size();) {
      auto n = file->read(pos, std::span(buffer).first(std::min<uint64_t>(buffer.size(), file->size() - pos)));
      if (!n) throw std::runtime_error("Unexpected end of image member");
      if (hash) {
        if (EVP_DigestUpdate(hash, buffer.data(), n) != 1)
          throw std::runtime_error("Checksum update failed");
      }
      else std::cout.write(buffer.data(), n);
      if (!std::cout) throw std::runtime_error("Cannot write image member");
      pos += n;
    }
  };
  if (command == "squash-check") {
    const bool full = std::string_view(argv[3]) == "full";
    if (!full && std::string_view(argv[3]) != "structure")
      throw std::invalid_argument("Invalid SquashFS check mode");
    uint64_t files = 0, bytes = 0;
    std::set<std::string> seen;
    size_t pathBytes = 0;
    std::array<char, 128 * 1024> buffer;
    reader.walk([&](std::string path, Entry item) {
      pathBytes += path.size();
      if (pathBytes > (128U << 20) || seen.size() >= 1000000)
        throw std::length_error("SquashFS check exceeds the entry limit");
      if (!seen.insert(path).second) throw std::runtime_error("Duplicate SquashFS path");
      if (!S_ISREG(item.mode)) return;
      ++files;
      if (!full) return;
      auto member = reader.open(path, item.size);
      if (!member || member->size() != item.size) throw std::runtime_error("Invalid SquashFS file");
      for (uint64_t pos = 0; pos < item.size;) {
        auto n = member->read(pos, buffer);
        if (!n || n > item.size - pos || n > UINT64_MAX - bytes)
          throw std::runtime_error("Incomplete SquashFS file read");
        bytes += n;
        pos += n;
      }
    }, false);
    std::cout << Json{{"mode", argv[3]}, {"files", files}, {"bytes_read", bytes}}.dump() << '\n';
  } else if (command == "find") {
    std::string filter = argc == 6 ? argv[5] : "all";
    if (filter != "all" && filter != "file" && filter != "folder")
      throw std::invalid_argument("Invalid search filter");
    std::cout << reader.find(argv[3], argc == 6 ? number(argv[4]) : 0, filter).dump() << '\n';
  } else if (command == "cat") {
    std::string path(argv[3]);
    auto limit = argc == 5 ? number(argv[4]) : UINT64_MAX;
    if (!limit || path.empty()) throw std::invalid_argument("Invalid path or size limit");
    stream(path.starts_with('/') ? path : "/" + path, limit, nullptr);
  } else {
    const bool checksum = command == "squash-checksums";
    const bool inspect = command == "inspect";
    const bool status = command == "squash-status";
    uint64_t files = 0, directories = 0, bytes = 0;
    const std::string_view algo = checksum ? argv[3] : "";
    if (checksum && algo != "sha256" && algo != "sha512" && algo != "sha512-256")
      throw std::invalid_argument("Unsupported SquashFS checksum");
    std::string path = command == "ls" ? argv[3] : "/";
    const std::string_view mode = command == "ls" ? argv[4] : "subtree";
    if (path.find("//") != path.npos || (mode != "entry" && mode != "children" && mode != "subtree"))
      throw std::invalid_argument("Invalid listing query");
    if (path.size() > 1 && path.back() == '/') path.pop_back();
    auto root = reader.entry(path);
    Json rows = Json::array();
    size_t budget = 64U << 20;
    auto visit = [&](auto &self, Json &row, unsigned depth) -> void {
      if (depth > 256) throw std::length_error("SquashFS tree too deep");
      auto name = row.at("path").get<std::string>();
      const bool dir = row.at("is_dir").get<bool>();
      if (status) {
        if (dir && depth) ++directories;
        if (!row.at("size").is_null()) {
          const auto size = row.at("size").get<uint64_t>();
          if (size > INT64_MAX - bytes) throw std::overflow_error("Image size exceeds reporting limit");
          bytes += size;
          ++files;
        }
      } else if (checksum && !row.at("size").is_null()) {
        const EVP_MD *method = algo == "sha256" ? EVP_sha256() :
                               algo == "sha512" ? EVP_sha512() : EVP_sha512_256();
        std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> hash(EVP_MD_CTX_new(), EVP_MD_CTX_free);
        if (!hash || EVP_DigestInit_ex(hash.get(), method, nullptr) != 1)
          throw std::runtime_error("Checksum algorithm unavailable");
        stream(name, UINT64_MAX, hash.get());
        unsigned char digest[EVP_MAX_MD_SIZE];
        unsigned int size = 0;
        if (EVP_DigestFinal_ex(hash.get(), digest, &size) != 1)
          throw std::runtime_error("Checksum failed");
        // GNU checksum lists escape unusual filenames and prefix the digest.
        std::string escaped;
        for (auto ch : name.substr(1)) {
          if (ch == '\\') escaped += "\\\\";
          else if (ch == '\n') escaped += "\\n";
          else if (ch == '\r') escaped += "\\r";
          else escaped += ch;
        }
        if (escaped.size() != name.size() - 1) std::cout << '\\';
        std::cout << QByteArray(reinterpret_cast<const char *>(digest), size).toHex().toStdString() << "  " << escaped << '\n';
      } else if (inspect) {
        row["type"] = dir ? "directory" : row.at("size").is_null() ? "other" : "file";
        row.erase("path");
        row.erase("is_dir");
      } else if (!checksum && (depth || mode != "children")) {
        rows.push_back(row);
      }
      if (!dir || mode == "entry" || (depth && mode == "children")) return;
      auto page = reader.children(name, budget);
      auto &children = page.at("entries");
      for (auto const &child : children) {
        auto cost = child.dump().size() + 1;
        if (cost > budget) throw std::length_error("SquashFS traversal budget exceeded");
        budget -= cost;
      }
      for (auto &child : children) self(self, child, depth + 1);
      if (inspect) row["inodes"] = std::move(children);
    };
    visit(visit, root, 0);
    if (status) {
      auto summary = reader.metadata();
      summary["original_filesystem_size"] = bytes;
      summary["file_count"] = files;
      summary["directory_count"] = directories;
      std::cout << summary.dump() << '\n';
    } else if (inspect) std::cout << Json{{"format", "SquashFS"}, {"root", std::move(root)}}.dump() << '\n';
    else if (!checksum) {
      std::sort(rows.begin(), rows.end(), [](Json const &a, Json const &b) { return a.at("path") < b.at("path"); });
      std::cout << Json{{"entries", std::move(rows)}}.dump() << '\n';
    }
  }
  if (!std::cout.flush() || original != identity(argv[2]))
    throw std::runtime_error("Image changed or output failed");
}

std::unique_ptr<IndexedReader> openSquash(char const *path) {
  return std::make_unique<SquashReader>(path);
}

void extractSquash(char const *path, char const *destination, std::span<char *> paths) {
  const auto original = identity(path);
  SquashReader reader(path);
  reader.extract(destination, paths);
  if (original != identity(path)) throw std::runtime_error("The image changed during extraction");
}

int squashSession(char const *path, bool preview) {
  const auto original = identity(path);
  auto reader = openSquash(path);
  if (preview) return servePreview(*reader, path, original);
  return serveMetadata(*reader, [&] { return original == identity(path); });
}
} // namespace image
