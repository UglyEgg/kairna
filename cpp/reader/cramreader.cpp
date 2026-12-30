// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
#define FUSE_USE_VERSION 31
#include "indexedmount.h"
#include "cramreader.h"
#include "extraction.h"
#include "imagecommands.h"
#include "readersession.h"
#include "usage.h"
#include <QFile>
#include <QString>
#include <QtEndian>
#include <zlib.h>

namespace image {
namespace {
constexpr uint32_t page = 4096;
struct Node {
  uint32_t mode, size, offset;
  std::vector<std::string> children;
  uint64_t ordinal = 1;
  uint32_t links = 1;
};

// Classic CramFS uses absolute end pointers and independently deflated pages.
// Never interpret a shared data offset as a hard-link identity.
class CramReader final : public Reader, public Search, public mounting::IndexedMount<Node> {
  mutable QFile file;
  uint64_t limit = 0, pathBytes = 0;
  uint32_t start = 0, flags = 0;
  bool big = false;
  std::set<uint32_t> directories;

  QByteArray bytes(uint64_t offset, uint32_t length) const {
    if (offset > limit || length > limit - offset || !file.seek(offset))
      throw std::runtime_error("Invalid CramFS extent");
    auto data = file.read(length);
    if (data.size() != length)
      throw std::runtime_error("Short CramFS read");
    return data;
  }
  uint32_t word(const char *p) const {
    return big ? qFromBigEndian<quint32>(p) : qFromLittleEndian<quint32>(p);
  }
  Node inode(const char *p) const {
    auto a = word(p), b = word(p + 4), c = word(p + 8);
    return {
        big ? a >> 16 : a & 65535, big ? b >> 8 : b & 0xffffff, (big ? c & 0x3ffffff : c >> 6) * 4, {}};
  }
  void index(std::string const &path, Node &dir, unsigned depth) {
    if (!dir.size)
      return;
    if (depth > 128 || dir.offset < start || !directories.insert(dir.offset).second)
      throw std::runtime_error("Invalid CramFS directory tree");
    uint64_t end = uint64_t(dir.offset) + dir.size;
    if (end > limit)
      throw std::runtime_error("Truncated CramFS directory");
    for (uint64_t pos = dir.offset; pos < end;) {
      auto raw = bytes(pos, 12);
      Node child = inode(raw.constData());
      auto third = word(raw.constData() + 8);
      auto len = (big ? third >> 26 : third & 63) * 4;
      pos += 12;
      if (!len || pos + len > end)
        throw std::runtime_error("Invalid CramFS directory entry");
      auto name = bytes(pos, len);
      pos += len;
      while (name.endsWith('\0'))
        name.chop(1);
      if (name.isEmpty() || len - name.size() > 3 || name == "." || name == ".." || name.contains('/') ||
          name.contains('\0') || !QByteArrayView(name).isValidUtf8())
        throw std::runtime_error("Unsupported CramFS filename");
      auto full = (path == "/" ? path : path + "/") + name.toStdString();
      pathBytes += full.size();
      if (full.size() > 65535 || nodes.size() >= 500000 || pathBytes > (32U << 20))
        throw std::length_error("CramFS index exceeds limits");
      if ((S_ISREG(child.mode) || S_ISLNK(child.mode)) && child.size &&
          (child.offset < start || child.offset + 4 * ((child.size + page - 1) / page) > limit))
        throw std::runtime_error("Invalid CramFS block table");
      auto [it, ok] = nodes.emplace(full, std::move(child));
      if (!ok)
        throw std::runtime_error("Duplicate CramFS entry");
      it->second.ordinal = nodes.size();
      dir.children.push_back(full);
      if (S_ISDIR(it->second.mode))
        index(full, it->second, depth + 1);
    }
  }

  size_t read(const Node &n, uint64_t off, std::span<char> out) const {
    if (off >= n.size)
      return 0;
    const auto count = std::min<uint64_t>(out.size(), n.size - off);
    const auto base = n.offset + 4 * ((n.size + page - 1) / page);
    for (size_t done = 0; done < count;) {
      uint32_t block = (off + done) / page, within = (off + done) % page;
      auto ptr = n.offset + 4 * block;
      auto bounds = bytes(block ? ptr - 4 : ptr, block ? 8 : 4);
      auto begin = block ? word(bounds.constData()) : base;
      auto end = word(bounds.constData() + (block ? 4 : 0));
      if (begin < base || end < begin || end > limit || end - begin > 2 * page)
        throw std::runtime_error("Invalid CramFS block pointer");
      std::array<char, page> buf{};
      auto expected = std::min(page, n.size - block * page);
      if (begin != end) {
        auto data = bytes(begin, end - begin);
        uLongf size = page;
        uLong used = data.size();
        if (uncompress2(reinterpret_cast<Bytef *>(buf.data()), &size,
                        reinterpret_cast<const Bytef *>(data.constData()), &used) != Z_OK ||
            size != expected || used != end - begin)
          throw std::runtime_error("Invalid CramFS data or unsupported page size");
      } else if (!(flags & 0x100))
        throw std::runtime_error("Unexpected CramFS hole");
      auto take = std::min<size_t>(count - done, expected - within);
      std::copy_n(buf.data() + within, take, out.data() + done);
      done += take;
    }
    return count;
  }
  std::string linkText(const Node &n) const override {
    if (!n.size || n.size >= 4096)
      throw std::runtime_error("Invalid CramFS link length");
    std::string target(n.size, '\0');
    if (read(n, 0, target) != n.size || target.find('\0') != std::string::npos)
      throw std::runtime_error("Invalid CramFS link");
    return target;
  }

  struct File final : Member {
    const CramReader &reader;
    const Node &node;
    File(const CramReader &r, const Node &n) : reader(r), node(n) {}
    uint64_t size() const override { return node.size; }
    size_t read(uint64_t off, std::span<char> out) const override { return reader.read(node, off, out); }
  };

public:
  explicit CramReader(const char *path) : file(QFile::decodeName(path)) {
    if (!file.open(QIODevice::ReadOnly))
      throw std::runtime_error("Cannot open CramFS image");
    limit = file.size();
    for (uint32_t pos : {0U, 512U}) {
      auto header = bytes(pos, 76);
      auto p = header.constData();
      big = qFromBigEndian<quint32>(p) == 0x28cd3d45;
      if (word(p) != 0x28cd3d45)
        continue;
      flags = word(p + 8);
      if ((flags & ~0x503U) || !(flags & 1) || header.mid(16, 16) != "Compressed ROMFS")
        throw std::runtime_error("Expected a standard CramFS v2 image without extended block pointers");
      start = pos + 76;
      auto size = word(p + 4);
      auto root = inode(p + 64);
      if (size > limit || size < start || !S_ISDIR(root.mode))
        throw std::runtime_error("Invalid CramFS superblock");
      imageBytes = limit = size;
      index("/", nodes.emplace("/", std::move(root)).first->second, 0);
      return;
    }
    throw std::runtime_error("Missing CramFS signature");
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
      throw std::invalid_argument("Expected a CramFS directory");
    Json rows = Json::array();
    for (auto &p : dir.children) {
      auto row = entry(p);
      auto cost = row.dump().size() + 1;
      if (cost > budget)
        throw std::length_error("CramFS listing exceeds budget");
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
    return std::make_unique<File>(*this, it->second);
  }
  Json metadata() const {
    return {{"format", "CramFS"}, {"block_size", page}, {"inode_count", nodes.size()}};
  }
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
          if (S_ISLNK(n.mode)) result.target = linkText(n);
          return result;
        },
        [&](const std::string &p, auto &enqueue) {
          for (auto &child : nodes.at(p).children)
            enqueue(child);
        });
  }
};
} // namespace

int cramCommand(char **argv, int argc) {
  const std::string_view op(argv[1]);
  auto path = argv[2];
  if (op == "mount-cramfs" && argc == 4)
    return mounting::mount<CramReader>(path, argv[3], "cramfs");
  auto original = identity(path);
  if (argc == 3 && (op == "cram-status" || op == "cram-usage" || op == "cram-peek")) {
    reportImage<CramReader>(path, op == "cram-usage"  ? ImageReport::Usage
                                  : op == "cram-peek" ? ImageReport::Peek
                                                      : ImageReport::Status);
  } else if ((op == "cat" && (argc == 4 || argc == 5)) || (op == "ls" && argc == 5)) {
    listOrCopy<CramReader>(argv, argc);
  } else if (argc == 3 && (op == "preview-session-v1" || op == "browse-session-v1")) {
    CramReader reader(path);
    if (op == "preview-session-v1")
      return servePreview(reader, path, original);
    return serveMetadata(reader, [&] { return identity(path) == original; });
  } else if ((op == "extract" && argc == 4) || (op == "extract-selected" && argc >= 5)) {
    CramReader(path).extract(argv[3], std::span(argv + 4, argc - 4));
  } else
    throw std::invalid_argument("Unsupported CramFS operation");
  if (identity(path) != original)
    throw std::runtime_error("CramFS image changed");
  return 0;
}
} // namespace image
