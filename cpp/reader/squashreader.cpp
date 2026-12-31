// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later
#define FUSE_USE_VERSION 31
#include "memberoutput.h"
#include "readonlymount.h"
#include <cstring>
#include <climits>
#include "squashreader.h"
#include "imageformat.h"
#include <elf.h>
#include "extraction.h"
#include "snapmetadata.h"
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

// A Type 2 AppImage is an ELF runtime followed by SquashFS. Never execute
// the runtime or guess the offset by searching for a magic byte sequence.
sqfs_u64 appImageOffset(sqfs_file_t *source) {
  std::array<unsigned char, 64> header{};
  const auto size = source->get_size(source);
  if (size < header.size() || source->read_at(source, 0, header.data(), header.size()) ||
      std::memcmp(header.data(), ELFMAG, SELFMAG) || std::memcmp(header.data() + 8, "AI\x02", 3) ||
      (header[EI_CLASS] != ELFCLASS32 && header[EI_CLASS] != ELFCLASS64) ||
      (header[EI_DATA] != ELFDATA2LSB && header[EI_DATA] != ELFDATA2MSB) ||
      header[EI_VERSION] != EV_CURRENT)
    throw std::runtime_error("Expected a Type 2 AppImage with an embedded SquashFS filesystem");

  const bool wide = header[EI_CLASS] == ELFCLASS64;
  auto field = [&](size_t offset, size_t width) {
    sqfs_u64 value = 0;
    for (size_t i = 0; i < width; ++i) {
      const auto index = header[EI_DATA] == ELFDATA2MSB ? i : width - 1 - i;
      value = (value << 8) | header[offset + index];
    }
    return value;
  };
  const auto table = wide ? field(40, 8) : field(32, 4);
  const auto stride = field(wide ? 58 : 46, 2);
  const auto count = field(wide ? 60 : 48, 2);
  const auto headerSize = wide ? sizeof(Elf64_Ehdr) : sizeof(Elf32_Ehdr);
  if (field(wide ? 52 : 40, 2) != headerSize || table < headerSize || table > size ||
      stride != (wide ? sizeof(Elf64_Shdr) : sizeof(Elf32_Shdr)) ||
      count == 0 || count > (size - table) / stride)
    throw std::runtime_error("Invalid or unsupported AppImage ELF section table");
  return table + stride * count;
}

// Borrow the already-open descriptor for the lifetime of the reader. The
// SquashFS library sees only payload-relative offsets, including for previews.
struct PayloadView final : sqfs_file_t {
  sqfs_file_t *source;
  sqfs_u64 start;
  sqfs_u64 length;

  explicit PayloadView(sqfs_file_t *input)
      : sqfs_file_t{}, source(input), start(appImageOffset(input)), length(input->get_size(input)) {
    if (start > length || length - start < sizeof(sqfs_super_t))
      throw std::runtime_error("Truncated AppImage filesystem");
    length -= start;
    get_size = [](const sqfs_file_t *self) { return static_cast<const PayloadView *>(self)->length; };
    read_at = [](sqfs_file_t *self, sqfs_u64 pos, void *buffer, size_t bytes) -> int {
      auto &view = *static_cast<PayloadView *>(self);
      if (pos > view.length || bytes > view.length - pos) return SQFS_ERROR_OUT_OF_BOUNDS;
      return view.source->read_at(view.source, view.start + pos, buffer, bytes);
    };
  }
};

class SquashReader final : public IndexedReader, public Search {
  Json package;
  sqfs_super_t super{};
  Object<sqfs_file_t> source{nullptr, sqfs_destroy};
  std::optional<PayloadView> payload;
  sqfs_file_t *file = nullptr;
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
    source.reset(sqfs_open_file(path, SQFS_FILE_OPEN_READ_ONLY));
    if (!source) throw std::runtime_error("Cannot open SquashFS image");
    file = source.get();
    if (imageCapabilities(QString::fromLocal8Bit(path)).format == ImageFormat::AppImage)
      file = &payload.emplace(file);
    check(sqfs_super_read(&super, file));
    if (payload) {
      if (super.bytes_used > payload->length || super.bytes_used < sizeof(sqfs_super_t))
        throw std::runtime_error("Invalid AppImage filesystem length");
      payload->length = super.bytes_used;
    }
    sqfs_compressor_config_t cfg{};
    check(sqfs_compressor_config_init(&cfg, static_cast<SQFS_COMPRESSOR>(super.compression_id),
                                      super.block_size, SQFS_COMP_FLAG_UNCOMPRESS));
    sqfs_compressor_t *raw = nullptr;
    check(sqfs_compressor_create(&cfg, &raw));
    codec.reset(raw);
    dirs.reset(sqfs_dir_reader_create(&super, codec.get(), file, 0));
    if (!dirs) throw std::runtime_error("Cannot open SquashFS directories");
    if (imageCapabilities(QString::fromLocal8Bit(path)).format == ImageFormat::Snap)
      package = snap::metadata(*this);
  }
  void walk(Visitor const &visit, bool) const override {
    if (super.bytes_used > file->get_size(file) || super.bytes_used < sizeof(sqfs_super_t))
      throw std::runtime_error("Invalid SquashFS image length");
    Object<sqfs_id_table_t> ids(sqfs_id_table_create(0), sqfs_destroy);
    if (!ids) throw std::runtime_error("Cannot allocate SquashFS ID table");
    check(sqfs_id_table_read(ids.get(), file, &super, codec.get()));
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
    Json result{{"format", payload ? "AppImage (SquashFS)" : package.is_null() ? "SquashFS" : "Snap (SquashFS)"},
            {"version", {{"major", super.version_major}, {"minor", super.version_minor}}},
            {"block_size", super.block_size}, {"inode_count", super.inode_count},
            {"created_on", QDateTime::fromSecsSinceEpoch(super.modification_time).toUTC()
                               .toString(Qt::ISODate).toStdString()}};
    if (!package.is_null()) result["snap"] = package;
    return result;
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
      if (node->base.type == SQFS_INODE_EXT_FILE)
        st->st_nlink = node->data.file_ext.nlink;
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
    if (!extraction::localLink(target)) return -EACCES;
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

  void extract(char const *destination, std::span<char *> requested) const {
    extraction::extract(*this, destination, requested,
      [&](const std::string &path) -> std::optional<extraction::Entry> {
        auto inode = lookup(path);
        if (!inode) return {};
        extraction::Entry e{inode->base.mode, {static_cast<time_t>(inode->base.mod_time), 0}, {}, {}};
        if (inode->base.type == SQFS_INODE_EXT_FILE && inode->data.file_ext.nlink > 1)
          e.hardLink = inode->base.inode_number;
        if (S_ISLNK(e.mode))
          e.target.assign(reinterpret_cast<char const *>(inode->extra), inode->payload_bytes_used);
        return e;
      },
      [&](const std::string &path, auto &enqueue) {
        auto inode = lookup(path);
        if (!inode) throw std::runtime_error("Missing SquashFS directory");
        check(sqfs_dir_reader_open_dir(dirs.get(), inode.get(), 0));
        while (auto child = nextPath(path)) enqueue(std::move(*child));
      }, payload || !package.is_null() ? extraction::LinkPolicy::Package : extraction::LinkPolicy::Local);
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
      Object<sqfs_data_reader_t> reader(sqfs_data_reader_create(file, super.block_size,
                                                               codec.get(), 0), sqfs_destroy);
      if (!reader) throw std::runtime_error("Cannot open SquashFS data");
      check(sqfs_data_reader_load_fragment_table(reader.get(), &super));
      data = std::move(reader);
    }
    return std::make_unique<File>(data.get(), std::move(inode), bytes);
  }
};


}

int mountSquash(char const *path, char const *mountpoint) {
  if (!imageCapabilities(QString::fromLocal8Bit(path)).canMount())
    throw std::invalid_argument("Mounting this package is unsupported");
  return mounting::mount<SquashReader>(path, mountpoint, "squashfs");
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
  auto stream = [&](std::string const &path, uint64_t limit) {
    auto file = reader.open(path, limit);
    if (!file) throw std::invalid_argument("Missing, non-regular or oversized image member");
    std::array<char, 128 * 1024> buffer;
    for (uint64_t pos = 0; pos < file->size();) {
      auto n = file->read(pos, std::span(buffer).first(std::min<uint64_t>(buffer.size(), file->size() - pos)));
      if (!n) throw std::runtime_error("Unexpected end of image member");
      std::cout.write(buffer.data(), n);
      if (!std::cout) throw std::runtime_error("Cannot write image member");
      pos += n;
    }
    image::finishMemberOutput(file->size());
  };
  if (command == "find") {
    std::string filter = argc == 6 ? argv[5] : "all";
    if (filter != "all" && filter != "file" && filter != "folder")
      throw std::invalid_argument("Invalid search filter");
    std::cout << reader.find(argv[3], argc == 6 ? number(argv[4]) : 0, filter).dump() << '\n';
  } else if (command == "cat") {
    std::string path(argv[3]);
    auto limit = argc == 5 ? number(argv[4]) : UINT64_MAX;
    if (!limit || path.empty()) throw std::invalid_argument("Invalid path or size limit");
    stream(path.starts_with('/') ? path : "/" + path, limit);
  } else {
    const bool inspect = command == "inspect";
    const bool status = command == "squash-status";
    uint64_t files = 0, directories = 0, bytes = 0;
    std::string path = command == "ls" ? argv[3] : "/";
    const std::string_view mode = command == "ls" ? argv[4] : "subtree";
    if (path.find("//") != path.npos || (mode != "entry" && mode != "children" && mode != "subtree"))
      throw std::invalid_argument("Invalid listing query");
    if (path.size() > 1 && path.back() == '/') path.pop_back();
    auto root = reader.entry(path);
    if (mode == "children" && !root.at("is_dir").template get<bool>())
      throw std::invalid_argument("Expected a directory");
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
      } else if (inspect) {
        row["type"] = dir ? "directory" : row.at("size").is_null() ? "other" : "file";
        row.erase("path");
        row.erase("is_dir");
      } else if (depth || mode != "children") {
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
    } else if (inspect) {
      auto metadata = reader.metadata();
      Json result{{"format", metadata.at("format")}, {"root", std::move(root)}};
      if (metadata.contains("snap")) result["snap"] = metadata.at("snap");
      std::cout << result.dump() << '\n';
    }
    else {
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
