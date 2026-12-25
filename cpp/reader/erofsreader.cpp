// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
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

class ErofsReader final : public Reader, public Search {
  std::unique_ptr<kairna_erofs, decltype(&kairna_erofs_close)> fs;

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
    if (!fs) throw std::runtime_error("Expected a readable, self-contained EROFS image");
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
        // No exceptions may cross the libEROFS callback boundary.
        struct Context {
          const std::string &parent;
          decltype(enqueue) push;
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
      });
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
  const auto original = identity(path);
  ErofsReader reader(path);
  auto result = reader.metadata();
  if (report != ErofsReport::Header) {
    Json sample = Json::array();
    auto totals = reader.usage(report == ErofsReport::Peek ? &sample : nullptr);
    if (report == ErofsReport::Peek) {
      const bool truncated = sample.size() > 200;
      if (truncated) sample.erase(200);
      result = {{"format", result}, {"sample", std::move(sample)}, {"sample_limit", 200},
                {"sample_truncated", truncated}, {"counts", {{"files", totals.files},
                 {"directories", totals.directories}, {"total_size", totals.bytes}}}};
    } else if (report == ErofsReport::Usage) result = std::move(totals).result();
    else {
      result["original_filesystem_size"] = totals.bytes;
      result["file_count"] = totals.files;
      result["directory_count"] = totals.directories;
    }
  }
  if (original != identity(path)) throw std::runtime_error("EROFS image changed");
  std::cout << result.dump() << std::endl;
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
