// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
#define FUSE_USE_VERSION 31
#include "readonlymount.h"
#include <cstring>
#include <charconv>
#include "erofsreader.h"
#include "extraction.h"
#include "erofsbridge.h"
#include "readersession.h"
#include <QString>
#include <QDateTime>
#include "usage.h"
#include <algorithm>
#include <exception>
#include <vector>

namespace image {
namespace {
using Json = nlohmann::json;

QString folded(std::string const &s) {
  return QString::fromUtf8(s).normalized(QString::NormalizationForm_C).toCaseFolded();
}

void validateName(std::string const &name) {
  if (name.empty() || name == "." || name == ".." || name.find('/') != name.npos ||
      name.find('\0') != name.npos || !QByteArrayView(name).isValidUtf8())
    throw std::runtime_error("Unsupported EROFS filename");
}

void validate(std::string const &path) {
  if (!path.starts_with('/') || path.size() > 65535 || path.find("//") != path.npos ||
      path.find('\0') != path.npos)
    throw std::invalid_argument("Invalid EROFS path");
  for (auto const &part : std::filesystem::path(path))
    if (part == "." || part == "..") throw std::invalid_argument("Invalid EROFS path");
}

class File final : public Member {
  kairna_erofs *fs;
  std::string path;
  uint64_t length;
public:
  File(kairna_erofs *fs, std::string path, uint64_t length)
      : fs(fs), path(std::move(path)), length(length) {}
  uint64_t size() const override { return length; }
  size_t read(uint64_t offset, std::span<char> bytes) const override {
    if (offset >= length || bytes.empty()) return 0;
    const auto count = std::min<uint64_t>(bytes.size(), length - offset);
    if (kairna_erofs_read(fs, path.c_str(), bytes.data(), count, offset))
      throw std::runtime_error("EROFS read failed");
    return count;
  }
};

class ErofsReader final : public IndexedReader, public Search {
  std::unique_ptr<kairna_erofs, decltype(&kairna_erofs_close)> fs;

  uint64_t length;

  struct Listing {
    std::string parent;
    std::vector<std::string> pending;
    size_t queued = 0, visited = 0, budget = 0, skip = 0;
    QString needle;
    std::string filter;
    Json rows = Json::array();
    bool truncated = false;
    std::exception_ptr error;

    bool add(std::string const &name, uint32_t mode, uint64_t length) {
      validateName(name);
      auto path = parent == "/" ? "/" + name : parent + "/" + name;
      if (path.size() > 65535 || ++visited > 4000000)
        throw std::length_error("EROFS traversal limit exceeded");
      const bool folder = S_ISDIR(mode);
      if (!needle.isEmpty()) {
        if (folder) {
          queued += path.size();
          if (queued > (16U << 20) || pending.size() >= 131072)
            throw std::length_error("EROFS directory queue too large");
          pending.push_back(path);
        }
        if ((filter == "folder" && !folder) || (filter == "file" && !S_ISREG(mode)) ||
            !folded(name).contains(needle)) return true;
        if (skip) { --skip; return true; }
        if (rows.size() == 500) return false;
      }
      Json row{{"name", name}, {"path", path}, {"is_dir", folder}, {"mode", mode},
               {"size", S_ISREG(mode) ? Json(length) : Json(nullptr)}};
      auto cost = row.dump().size() + 1;
      if (cost > budget) {
        if (needle.isEmpty() || rows.empty()) throw std::length_error("EROFS listing exceeds budget");
        return false;
      }
      budget -= cost;
      rows.push_back(std::move(row));
      return true;
    }

    static int visit(void *data, const char *name, size_t size, uint32_t mode, uint64_t length) noexcept {
      auto &list = *static_cast<Listing *>(data);
      try {
        if (list.add(std::string(name, size), mode, length)) return 0;
        list.truncated = true;
      } catch (...) {
        list.error = std::current_exception();
      }
      return 1;
    }
  };

  Json enumerate(std::string const &path, size_t budget, QString needle,
                 size_t skip, std::string const &filter) const {
    validate(path);
    Listing list;
    list.pending.push_back(path);
    list.queued = path.size();
    list.budget = budget;
    list.needle = std::move(needle);
    list.skip = skip;
    list.filter = filter;
    while (!list.pending.empty()) {
      list.parent = std::move(list.pending.back());
      list.pending.pop_back();
      list.queued -= list.parent.size();
      int rc = kairna_erofs_list(fs.get(), list.parent.c_str(), Listing::visit, &list);
      if (list.error) std::rethrow_exception(list.error);
      if (list.truncated) break;
      if (rc) throw std::runtime_error("Cannot list EROFS directory");
    }
    Json result{{"entries", std::move(list.rows)}};
    if (!list.needle.isEmpty()) result["truncated"] = list.truncated;
    return result;
  }

public:
  explicit ErofsReader(char const *path) : fs(kairna_erofs_open(path), kairna_erofs_close) {
    length = identity(path).size;
    if (!fs) throw std::runtime_error("Expected a readable, self-contained EROFS image");
  }
  void walk(Visitor const &visit, bool) const override {
    const auto info = kairna_erofs_metadata(fs.get());
    if (!info.block_size || !info.blocks || info.blocks > length / info.block_size)
      throw std::runtime_error("Invalid EROFS image length");
    if (kairna_erofs_verify(fs.get())) throw std::runtime_error("EROFS superblock checksum failed");
    std::set<uint64_t> directories;
    std::vector<std::string> pending{"/"};
    size_t queued = 1;
    while (!pending.empty()) {
      auto parent = std::move(pending.back());
      pending.pop_back();
      queued -= parent.size();
      kairna_erofs_entry dir{};
      if (kairna_erofs_stat(fs.get(), parent.c_str(), &dir) || !S_ISDIR(dir.mode) ||
          !directories.insert(dir.nid).second)
        throw std::runtime_error("Invalid EROFS directory tree");
      forEachChild(parent, [&](std::string path) {
        validate(path);
        kairna_erofs_entry node{};
        if (kairna_erofs_stat(fs.get(), path.c_str(), &node))
          throw std::runtime_error("Cannot read EROFS entry");
        Entry item;
        item.mode = node.mode;
        item.uid = node.uid;
        item.gid = node.gid;
        item.seconds = node.mtime;
        item.nanos = node.nsec;
        item.device = node.device;
        if (S_ISREG(node.mode)) item.size = node.size;
        if (S_ISLNK(node.mode)) item.target.assign(node.target, node.length);
        if (S_ISDIR(node.mode)) {
          queued += path.size();
          if (queued > (16U << 20) || pending.size() >= 131072)
            throw std::length_error("EROFS directory queue too large");
          pending.push_back(path);
        }
        visit(std::move(path), std::move(item));
      });
    }
  }

  int attributes(char const *path, struct stat *st) const {
    validate(path);
    kairna_erofs_entry e{};
    if (int rc = kairna_erofs_stat(fs.get(), path, &e)) return rc;
    *st = {};
    st->st_uid = ::getuid();
    st->st_gid = ::getgid();
    st->st_ino = e.nid;
    st->st_nlink = e.links;
    st->st_mtim = st->st_ctim = st->st_atim = {time_t(e.mtime), long(e.nsec)};
    if (S_ISDIR(e.mode)) st->st_mode = S_IFDIR | 0555;
    else if (S_ISREG(e.mode)) {
      if (e.size > INT64_MAX) return -EOVERFLOW;
      st->st_mode = S_IFREG | 0444;
      st->st_size = e.size;
      st->st_blocks = (e.size + 511) / 512;
    } else if (S_ISLNK(e.mode)) {
      st->st_mode = S_IFLNK | 0777;
      st->st_size = e.length;
    } else st->st_mode = S_IFREG;
    return 0;
  }

  int linkTarget(char const *path, char *buf, size_t size) const {
    validate(path);
    kairna_erofs_entry e{};
    if (int rc = kairna_erofs_stat(fs.get(), path, &e)) return rc;
    if (!S_ISLNK(e.mode)) return -EINVAL;
    const std::string target(e.target, e.length);
    if (!extraction::localLink(target)) return -EACCES;
    if (target.size() >= size) return -ENAMETOOLONG;
    std::memcpy(buf, target.c_str(), target.size() + 1);
    return 0;
  }

  int directory(char const *path, std::vector<std::string> &names) const {
    validate(path);
    names = {".", ".."};
    size_t budget = 32U << 20;
    forEachChild(path, [&](const std::string &child) {
      auto name = child.substr(child.rfind('/') + 1);
      if (name.size() + sizeof(name) > budget) throw std::length_error("Directory too large");
      budget -= name.size() + sizeof(name);
      names.push_back(std::move(name));
    });
    return 0;
  }

  int statistics(struct statvfs *st) const {
    const auto info = kairna_erofs_metadata(fs.get());
    *st = {};
    st->f_bsize = st->f_frsize = info.block_size;
    st->f_blocks = info.blocks;
    st->f_files = info.inodes;
    st->f_namemax = 255;
    st->f_flag = ST_RDONLY | ST_NOSUID;
    return 0;
  }

  Json entry(const std::string &path) const {
    validate(path);
    kairna_erofs_entry e{};
    if (kairna_erofs_stat(fs.get(), path.c_str(), &e))
      throw std::invalid_argument("Image entry not found");
    return {{"path", path}, {"name", path.substr(path.rfind('/') + 1)},
            {"mode", e.mode}, {"is_dir", !!S_ISDIR(e.mode)},
            {"size", S_ISREG(e.mode) ? Json(e.size) : Json(nullptr)}};
  }

  void extract(char const *destination, std::span<char *> paths) const {
    extraction::extract(*this, destination, paths,
      [&](const std::string &path) -> std::optional<extraction::Entry> {
        validate(path);
        kairna_erofs_entry entry{};
        const int rc = kairna_erofs_stat(fs.get(), path.c_str(), &entry);
        if (rc == -ENOENT) return {};
        if (rc) throw std::runtime_error("Cannot read EROFS entry: " + path);
        extraction::Entry result{entry.mode, {static_cast<time_t>(entry.mtime),
            static_cast<long>(entry.nsec)}, {}, std::string(entry.target, entry.length)};
        if (entry.links > 1) result.hardLink = entry.nid;
        return result;
      },
      [&](const std::string &path, auto &enqueue) {
        forEachChild(path, enqueue);
      });
  }

  template<class F> void forEachChild(const std::string &path, F &&enqueue) const {
    // No exceptions may cross the libEROFS callback boundary.
    struct Context {
      const std::string &parent;
      F &push;
      std::exception_ptr error;
    } context{path, enqueue, {}};
    const int rc = kairna_erofs_list(fs.get(), path.c_str(),
      [](void *opaque, const char *raw, size_t length, uint32_t, uint64_t) noexcept {
        auto &ctx = *static_cast<Context *>(opaque);
        try {
          std::string name(raw, length);
          validateName(name);
          ctx.push(ctx.parent == "/" ? "/" + name : ctx.parent + "/" + name);
          return 0;
        } catch (...) {
          ctx.error = std::current_exception();
          return 1;
        }
      }, &context);
    if (context.error) std::rethrow_exception(context.error);
    if (rc) throw std::runtime_error("Cannot enumerate EROFS directory: " + path);
  }

  // Keep a bounded summary per active directory. No file data is read.
  struct Walk {
    kairna_erofs *fs;
    std::string path;
    size_t depth;
    size_t &remaining;
    Json *sample;
    UsageAccumulator summary{depth};
    std::exception_ptr error{};

    static int visit(void *context, char const *raw, size_t size, uint32_t mode, uint64_t bytes) noexcept {
      auto &self = *static_cast<Walk *>(context);
      try {
        if (!self.remaining) throw std::length_error("EROFS statistics entry limit exceeded");
        --self.remaining;
        const std::string name(raw, size);
        validateName(name);
        const bool folder = S_ISDIR(mode);
        const auto next = self.depth + 1;
        std::string path;
        if (folder || next <= UsageNode::maxDepth || (self.sample && self.sample->size() < 200))
          path = self.path == "/" ? "/" + name : self.path + "/" + name;
        if (self.sample && self.sample->size() < 201) {
          Json entry{{"name", name}, {"path", path}, {"is_dir", folder}};
          if (S_ISREG(mode)) entry["size"] = bytes;
          self.sample->push_back(std::move(entry));
        }
        if (folder) {
          if (next > 128 || path.size() > 65535) throw std::length_error("EROFS directory too deep");
          Walk child{self.fs, std::move(path), next, self.remaining, self.sample};
          self.summary.add(child.run(name));
        } else {
          self.summary.add(UsageAccumulator(next).finish(name, path, false, S_ISREG(mode), bytes));
        }
        return 0;
      } catch (...) {
        self.error = std::current_exception();
        return 1;
      }
    }

    UsageNode run(std::string const &name) {
      const int rc = kairna_erofs_list(fs, path.c_str(), visit, this);
      if (error) std::rethrow_exception(error);
      if (rc) throw std::runtime_error("Cannot read EROFS contents");
      return std::move(summary).finish(name, path, true, false, 0);
    }
  };

  UsageNode usage(Json *sample) const {
    size_t remaining = 4000000;
    Walk root{fs.get(), "/", 0, remaining, sample};
    return root.run("");
  }

  Json metadata() const {
    const auto info = kairna_erofs_metadata(fs.get());
    Json features = Json::array();
    if (info.checksum) features.push_back("Superblock checksum");
    if (info.fragments) features.push_back("Fragments / deduplication");
    if (info.tail_packing) features.push_back("Compressed tails");
    if (info.chunks) features.push_back("Chunked files");
    Json result{{"format", "EROFS"}, {"block_size", info.block_size},
                {"block_count", info.blocks}, {"inode_count", info.inodes},
                {"features", std::move(features)}};
    if (info.created && info.created <= 253402300799ULL)
      result["created_on"] = QDateTime::fromSecsSinceEpoch(info.created).toUTC()
                                 .toString(Qt::ISODate).toStdString();
    return result;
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
    validate(path);
    uint64_t size = 0;
    if (kairna_erofs_size(fs.get(), path.c_str(), &size) || size > limit) return {};
    return std::make_unique<File>(fs.get(), path, size);
  }
};
} // namespace

void erofsStatus(char const *path, ErofsReport report) {
  reportImage<ErofsReader>(path, report);
}

std::unique_ptr<IndexedReader> openErofs(char const *path) {
  return std::make_unique<ErofsReader>(path);
}

int mountErofs(char const *path, char const *mountpoint) {
  return mounting::mount<ErofsReader>(path, mountpoint, "erofs");
}

void erofsCommand(char **argv, int argc) {
  readEntries<ErofsReader>(argv, argc);
}

void extractErofs(char const *path, char const *destination, std::span<char *> paths) {
  const auto original = identity(path);
  ErofsReader reader(path);
  reader.extract(destination, paths);
  if (original != identity(path)) throw std::runtime_error("EROFS image changed during extraction");
}

int erofsSession(char const *path, bool preview) {
  const auto original = identity(path);
  ErofsReader reader(path);
  if (preview) return servePreview(reader, path, original);
  return serveMetadata(reader, [&] { return original == identity(path); });
}
} // namespace image
