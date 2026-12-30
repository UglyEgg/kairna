// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
#include "isoreader.h"
#include "extraction.h"
#include "imagecommands.h"
#include "readersession.h"
#include "usage.h"
#include <QString>
#include <archive.h>
#include <archive_entry.h>
#include <clocale>

namespace image {
namespace {
struct Node {
  uint32_t mode{};
  uint64_t size{}, ordinal{};
  std::string target;
  std::vector<std::string> children;
};

// Enable only the ISO reader. libarchive chooses Rock Ridge when present,
// otherwise Joliet or the primary volume directory.
class Cursor {
  std::unique_ptr<archive, decltype(&archive_read_free)> input{archive_read_new(), archive_read_free};

public:
  explicit Cursor(const char *file) {
    if (!input || archive_read_support_format_iso9660(input.get()) != ARCHIVE_OK ||
        archive_read_open_filename(input.get(), file, 65536) != ARCHIVE_OK)
      throw std::runtime_error("Cannot open ISO 9660 image");
  }
  archive_entry *next() {
    archive_entry *e = nullptr;
    auto rc = archive_read_next_header(input.get(), &e);
    if (rc == ARCHIVE_EOF)
      return nullptr;
    if (rc != ARCHIVE_OK || !e)
      throw std::runtime_error("Cannot read ISO 9660 directory");
    return e;
  }
  size_t read(std::span<char> out) {
    auto n = archive_read_data(input.get(), out.data(), out.size());
    if (n <= 0)
      throw std::runtime_error("Truncated ISO 9660 member");
    return n;
  }
};
std::string canonical(const char *raw) {
  if (!raw || !QByteArrayView(raw).isValidUtf8())
    throw std::runtime_error("Invalid ISO filename");
  std::string path(raw);
  if (path == ".")
    return "/";
  if (path.starts_with("./"))
    path.erase(0, 2);
  if (path.ends_with('/'))
    path.pop_back();
  if (path.empty() || path.size() > 65534 || path.front() == '/' || path.find("//") != path.npos)
    throw std::runtime_error("Invalid ISO path");
  path.insert(0, "/");
  auto check = path + "/";
  if (check.find("/../") != path.npos || check.find("/./") != path.npos ||
      std::count(path.begin(), path.end(), '/') > 128)
    throw std::runtime_error("Invalid ISO directory tree");
  return path;
}
class IsoReader final : public Reader, public Search {
  std::string source;
  Identity original;
  std::map<std::string, Node> nodes;
  std::set<uint64_t> shared;
  // Reader sessions are serial. Reuse the stream across consecutive members,
  // and reopen for a backward seek or when a different member was read.
  mutable std::unique_ptr<Cursor> stream;
  mutable uint64_t active = 0, position = 0;

  size_t read(const Node &node, uint64_t offset, std::span<char> out) const {
    if (offset >= node.size || out.empty())
      return 0;
    if (!stream || active > node.ordinal || (active == node.ordinal && position > offset)) {
      stream = std::make_unique<Cursor>(source.c_str());
      active = 0;
      position = 0;
      if (!stream->next())
        throw std::runtime_error("Missing ISO root");
    }
    while (active < node.ordinal) {
      auto *entry = stream->next();
      if (!entry)
        throw std::runtime_error("ISO member missing");
      ++active;
      position = 0;
      if (active == node.ordinal && (!S_ISREG(archive_entry_mode(entry)) ||
                                     archive_entry_size(entry) != static_cast<int64_t>(node.size)))
        throw std::runtime_error("ISO member changed");
    }
    std::array<char, 65536> skip;
    while (position < offset)
      position +=
          stream->read(std::span(skip).first(std::min<uint64_t>(skip.size(), offset - position)));
    auto count = stream->read(out.first(std::min<uint64_t>(node.size - position, out.size())));
    position += count;
    return count;
  }
  class File final : public Member {
    const IsoReader &reader;
    const Node &node;

  public:
    File(const IsoReader &reader, const Node &node) : reader(reader), node(node) {}
    uint64_t size() const override { return node.size; }
    size_t read(uint64_t offset, std::span<char> out) const override {
      return reader.read(node, offset, out);
    }
  };

public:
  explicit IsoReader(const char *file) : source(file), original(identity(file)) {
    Cursor cursor(file);
    uint64_t total = 0, ordinal = 0;
    while (auto e = cursor.next()) {
      auto path = canonical(archive_entry_pathname_utf8(e));
      Node n;
      n.mode = archive_entry_mode(e);
      n.ordinal = ordinal++;
      if (archive_entry_hardlink(e)) {
        auto &prior = nodes.at(canonical(archive_entry_hardlink_utf8(e)));
        if (!S_ISREG(prior.mode))
          throw std::runtime_error("Unsupported ISO hard link");
        n.mode = prior.mode;
        n.ordinal = prior.ordinal;
        shared.insert(n.ordinal);
        n.size = prior.size;
      } else if (S_ISREG(n.mode)) {
        auto size = archive_entry_size(e);
        if (size < 0 || !archive_entry_size_is_set(e))
          throw std::runtime_error("Invalid ISO member size");
        n.size = size;
      } else if (S_ISLNK(n.mode)) {
        auto target = archive_entry_symlink_utf8(e);
        if (!target || !*target || std::strlen(target) > 4095)
          throw std::runtime_error("Invalid ISO link");
        n.target = target;
      }
      total += path.size() + n.target.size();
      if (total > (32U << 20) || nodes.size() >= 500000)
        throw std::length_error("ISO directory index exceeds limits");
      if (!nodes.emplace(path, std::move(n)).second)
        throw std::runtime_error("Duplicate ISO path");
    }
    if (!nodes.contains("/") || !S_ISDIR(nodes.at("/").mode))
      throw std::runtime_error("Missing ISO root");
    for (auto &[path, n] : nodes) {
      if (path == "/")
        continue;
      auto &parent = nodes.at(path.substr(0, std::max<size_t>(1, path.rfind('/'))));
      if (!S_ISDIR(parent.mode))
        throw std::runtime_error("Invalid ISO parent");
      parent.children.push_back(path);
    }
    if (identity(file) != original)
      throw std::runtime_error("ISO image changed");
  }
  Json entry(const std::string &path) const {
    const auto &n = nodes.at(path);
    return {{"path", path},
            {"name", path.substr(path.rfind('/') + 1)},
            {"mode", n.mode},
            {"is_dir", !!S_ISDIR(n.mode)},
            {"size", S_ISREG(n.mode) ? Json(n.size) : Json(nullptr)}};
  }
  Json children(const std::string &path, size_t budget) const override {
    const auto &dir = nodes.at(path);
    if (!S_ISDIR(dir.mode))
      throw std::invalid_argument("Expected an ISO 9660 directory");
    Json rows = Json::array();
    for (auto &p : dir.children) {
      auto row = entry(p);
      auto cost = row.dump().size() + 1;
      if (cost > budget)
        throw std::length_error("ISO 9660 listing exceeds budget");
      budget -= cost;
      rows.push_back(std::move(row));
    }
    return {{"entries", std::move(rows)}};
  }
  Search const *search() const override { return this; }
  Json find(const std::string &term, size_t skip, const std::string &filter) const override {
    auto fold = [](const std::string &s) {
      return QString::fromUtf8(s).normalized(QString::NormalizationForm_C).toCaseFolded();
    };
    auto needle = fold(term);
    if (needle.trimmed().isEmpty() || term.size() > 4096 || term.find('/') != term.npos)
      throw std::invalid_argument("Expected a filename search term");
    Json rows = Json::array();
    size_t budget = 2U << 20;
    bool truncated = false;
    for (auto &[p, n] : nodes) {
      if (p == "/" || (filter == "folder" && !S_ISDIR(n.mode)) ||
          (filter == "file" && !S_ISREG(n.mode)) || !fold(p.substr(p.rfind('/') + 1)).contains(needle))
        continue;
      if (skip) {
        --skip;
        continue;
      }
      auto row = entry(p);
      auto cost = row.dump().size() + 1;
      if (rows.size() == 500 || cost > budget) {
        truncated = true;
        break;
      }
      budget -= cost;
      rows.push_back(std::move(row));
    }
    return {{"entries", std::move(rows)}, {"truncated", truncated}};
  }
  std::unique_ptr<Member> open(const std::string &path, uint64_t max) const override {
    auto it = nodes.find(path);
    if (it == nodes.end() || !S_ISREG(it->second.mode) || it->second.size > max)
      return {};
    if (identity(source.c_str()) != original)
      throw std::runtime_error("ISO image changed");
    return std::make_unique<File>(*this, it->second);
  }
  Json metadata() const { return {{"format", "ISO 9660"}, {"inode_count", nodes.size()}}; }
  UsageNode usage(Json *sample, const std::string &path = "/", size_t depth = 0) const {
    auto &n = nodes.at(path);
    UsageAccumulator total(depth);
    for (auto &child : n.children) {
      if (sample && sample->size() < 201)
        sample->push_back(entry(child));
      total.add(usage(sample, child, depth + 1));
    }
    return std::move(total).finish(path.substr(path.rfind('/') + 1), path, S_ISDIR(n.mode),
                                   S_ISREG(n.mode), n.size);
  }
  void extract(char const *dest, std::span<char *> paths) const {
    extraction::extract(
        *this, dest, paths,
        [&](const std::string &p) -> std::optional<extraction::Entry> {
          auto it = nodes.find(p);
          if (it == nodes.end())
            return {};
          auto &n = it->second;
          extraction::Entry result{n.mode, {0, UTIME_OMIT}, {}, {}};
          result.target = n.target;
          if (shared.contains(n.ordinal))
            result.hardLink = n.ordinal;
          return result;
        },
        [&](const std::string &p, auto &enqueue) {
          // Extraction uses a LIFO stack. Process siblings in archive order.
          std::vector<std::pair<uint64_t, const std::string *>> order;
          for (auto &child : nodes.at(p).children)
            order.emplace_back(nodes.at(child).ordinal, &child);
          std::sort(order.begin(), order.end(), [](auto a, auto b) { return a.first > b.first; });
          for (auto item : order)
            enqueue(*item.second);
        });
  }
};
} // namespace

int isoCommand(char **argv, int argc) {
  // The engine is a dedicated process. Decode Joliet names independently of the desktop locale.
  if (!std::setlocale(LC_CTYPE, "C.UTF-8"))
    throw std::runtime_error("UTF-8 locale unavailable");
  const std::string_view op(argv[1]);
  auto path = argv[2];
  auto original = identity(path);
  if (argc == 3 && (op == "iso-status" || op == "iso-usage" || op == "iso-peek")) {
    reportImage<IsoReader>(path, op == "iso-usage"  ? ImageReport::Usage
                                 : op == "iso-peek" ? ImageReport::Peek
                                                    : ImageReport::Status);
  } else if ((op == "cat" && (argc == 4 || argc == 5)) || (op == "ls" && argc == 5)) {
    listOrCopy<IsoReader>(argv, argc);
  } else if (argc == 3 && (op == "preview-session-v1" || op == "browse-session-v1")) {
    IsoReader reader(path);
    if (op == "preview-session-v1")
      return servePreview(reader, path, original);
    return serveMetadata(reader, [&] { return identity(path) == original; });
  } else if ((op == "extract" && argc == 4) || (op == "extract-selected" && argc >= 5)) {
    IsoReader(path).extract(argv[3], std::span(argv + 4, argc - 4));
  } else
    throw std::invalid_argument("Unsupported ISO 9660 operation");
  if (identity(path) != original)
    throw std::runtime_error("ISO 9660 image changed");
  return 0;
}
} // namespace image
