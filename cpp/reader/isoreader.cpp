// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
#define FUSE_USE_VERSION 31
#include "indexedmount.h"
#include "isoreader.h"
#include "extraction.h"
#include "imagecommands.h"
#include "readersession.h"
#include "usage.h"
#include <QString>
#include <clocale>
#include <cstdlib>
#include <libisofs.h>
#include <udfread/udfread.h>
#include <fstream>

namespace image {
namespace {
void require(int result) {
  if (result != 1)
    throw std::runtime_error("Cannot read ISO 9660 image");
}

struct Library {
  Library() { require(iso_init_with_flag(1)); }
  ~Library() { iso_finish(); }
};

struct Node {
  uint32_t mode{}, links = 1;
  uint64_t size{}, ordinal{};
  IsoStream *stream = nullptr; // Borrowed from the image.
  std::string target, catalog;
  std::vector<std::string> children;
};

struct InodeOrder {
  bool operator()(IsoNode *a, IsoNode *b) const { return iso_node_cmp_ino(a, b, 0) < 0; }
};

class IsoReader final : public Reader, public Search, public mounting::IndexedMount<Node> {
  std::string source;
  Identity original;
  size_t remaining = 500000, pathBytes = 0;
  std::unique_ptr<IsoImage, decltype(&iso_image_unref)> image{nullptr, iso_image_unref};
  std::map<IsoNode *, uint64_t, InodeOrder> inodes;
  std::map<uint64_t, uint32_t> shared;
  uint64_t compressed = 0;
  std::string linkText(const Node &n) const override { return n.target; }

  // Limit the import itself, before constructing the searchable path index.
  static int accept(IsoImage *image, IsoFileSource *) noexcept {
    auto &budget = *static_cast<size_t *>(iso_image_get_attached_data(image));
    if (!budget)
      return -1;
    --budget;
    return 1;
  }
  Node &addNode(const std::string &path, unsigned depth, uint32_t mode) {
    pathBytes += path.size();
    if (pathBytes > (32U << 20) || nodes.size() >= 500000 || depth > 128 || path.size() > 65535)
      throw std::length_error("Disc directory index exceeds limits");
    auto [it, inserted] = nodes.try_emplace(path);
    if (!inserted)
      throw std::runtime_error("Duplicate disc path");
    Node &n = it->second;
    n.mode = mode;
    n.ordinal = nodes.size();
    return n;
  }

  // UDF and ISO 9660 may share a disc. Select one namespace for all operations.
  static bool usesUdf(const std::string &file) {
    if (QString::fromStdString(file).endsWith(".udf", Qt::CaseInsensitive))
      return true;
    std::ifstream input(file, std::ios::binary);
    input.seekg(16 * UDF_BLOCK_SIZE);
    std::array<char, UDF_BLOCK_SIZE> block;
    bool extended = false;
    for (int i = 0; i < 64 && input.read(block.data(), block.size()); ++i) {
      std::string_view id(block.data() + 1, 5);
      if (id == "BEA01")
        extended = true;
      else if (id == "TEA01")
        break;
      else if (extended && (id == "NSR02" || id == "NSR03"))
        return true;
    }
    return false;
  }

  std::unique_ptr<udfread, decltype(&udfread_close)> udf{nullptr, udfread_close};
  using UdfFile = std::unique_ptr<UDFFILE, decltype(&udfread_file_close)>;
  void indexUdf(UDFDIR *raw, const std::string &path, unsigned depth) {
    std::unique_ptr<UDFDIR, decltype(&udfread_closedir)> dir(raw, udfread_closedir);
    if (!dir)
      throw std::runtime_error("Cannot open UDF directory");
    Node &parent = addNode(path, depth, S_IFDIR | 0555);
    udfread_dirent item{};
    while (udfread_readdir(raw, &item)) {
      const char *name = item.d_name;
      if (!name || !*name || !QByteArrayView(name).isValidUtf8() || std::strpbrk(name, "/\\"))
        throw std::runtime_error("Invalid UDF filename");
      if (!std::strcmp(name, ".") || !std::strcmp(name, ".."))
        continue;
      parent.children.push_back((path == "/" ? path : path + "/") + name);
      const auto &child = parent.children.back();
      if (item.d_type == UDF_DT_DIR) {
        indexUdf(udfread_opendir_at(raw, name), child, depth + 1);
      } else if (item.d_type == UDF_DT_REG) {
        UdfFile file(udfread_file_openat(raw, name), udfread_file_close);
        if (!file || udfread_file_size(file.get()) < 0)
          throw std::runtime_error("Invalid UDF file");
        addNode(child, depth + 1, S_IFREG | 0444).size = udfread_file_size(file.get());
      } else {
        throw std::runtime_error("Unsupported UDF directory entry");
      }
    }
  }

  class UdfMember final : public Member {
    UdfFile file;
    uint64_t length;
  public:
    UdfMember(udfread *disc, const std::string &path, uint64_t size)
        : file(udfread_file_open(disc, path.c_str()), udfread_file_close), length(size) {
      if (!file || udfread_file_size(file.get()) != static_cast<int64_t>(length))
        throw std::runtime_error("Cannot open UDF member");
    }
    uint64_t size() const override { return length; }
    size_t read(uint64_t offset, std::span<char> out) const override {
      if (offset >= length || out.empty())
        return 0;
      if (udfread_file_seek(file.get(), offset, UDF_SEEK_SET) != static_cast<int64_t>(offset))
        throw std::runtime_error("Cannot seek in UDF member");
      auto count = std::min<uint64_t>({out.size(), length - offset, 1U << 20});
      auto rc = udfread_file_read(file.get(), out.data(), count);
      if (rc <= 0)
        throw std::runtime_error("Invalid or truncated UDF member");
      return rc;
    }
  };

  void index(IsoNode *node, const std::string &path, unsigned depth) {
    Node &n = addNode(path, depth, iso_node_get_mode(node));
    if (auto dir = ISO_DIR(node)) {
      IsoDirIter *raw = nullptr;
      require(iso_dir_get_children(dir, &raw));
      std::unique_ptr<IsoDirIter, decltype(&iso_dir_iter_free)> iter(raw, iso_dir_iter_free);
      IsoNode *child = nullptr;
      while (int rc = iso_dir_iter_next(raw, &child)) {
        require(rc);
        auto name = iso_node_get_name(child);
        if (!name || !*name || !QByteArrayView(name).isValidUtf8() || std::strchr(name, '/') ||
            !std::strcmp(name, ".") || !std::strcmp(name, ".."))
          throw std::runtime_error("Invalid ISO filename");
        n.children.push_back((path == "/" ? path : path + "/") + name);
        index(child, n.children.back(), depth + 1);
      }
    } else if (auto file = ISO_FILE(node)) {
      auto [id, unique] = inodes.emplace(node, n.ordinal);
      if (!unique) {
        n.ordinal = id->second;
        ++shared[n.ordinal];
      }
      n.stream = iso_file_get_stream(file);
      if (!n.stream || iso_stream_get_size(n.stream) < 0)
        throw std::runtime_error("Invalid ISO member");
      n.size = iso_stream_get_size(n.stream);
      int type = 0, shift = 0;
      uint8_t algo[2]{}, number = 0;
      int rc = iso_stream_get_zisofs_par(n.stream, &type, algo, &number, &shift, 0);
      if (rc < 0)
        throw std::runtime_error("Invalid zisofs stream");
      if (rc == 1 && type == -1)
        ++compressed;
    } else if (auto link = ISO_SYMLINK(node)) {
      auto target = iso_symlink_get_dest(link);
      if (!target || !*target || std::strlen(target) > 4095)
        throw std::runtime_error("Invalid ISO link");
      n.target = target;
      pathBytes += n.target.size();
    } else if (ISO_NODE_IS_BOOTCAT(node)) {
      IsoBoot *cat = nullptr;
      uint32_t lba = 0;
      char *data = nullptr;
      off_t length = 0;
      require(iso_image_get_bootcat(image.get(), &cat, &lba, &data, &length));
      std::unique_ptr<char, decltype(&std::free)> owner(data, std::free);
      if (!data || length <= 0 || length > (1 << 20))
        throw std::runtime_error("Invalid ISO boot catalog");
      n.catalog.assign(data, length);
      n.mode = S_IFREG | 0444;
      n.size = length;
    } else if (S_ISREG(n.mode))
      throw std::runtime_error("Unsupported ISO file");
  }

  // Reader requests are serialized. Keep the decompressor open for consecutive
  // reads of one file and reset it on a backward seek or a member change.
  struct Close {
    void operator()(IsoStream *s) const { iso_stream_close(s); }
  };
  mutable std::unique_ptr<IsoStream, Close> active;
  mutable uint64_t position = 0;
  size_t read(const Node &n, uint64_t offset, std::span<char> out) const {
    if (offset >= n.size || out.empty())
      return 0;
    auto count = std::min<uint64_t>({out.size(), n.size - offset, 1U << 20});
    if (!n.stream) {
      std::copy_n(n.catalog.data() + offset, count, out.data());
      return count;
    }
    if (active.get() != n.stream || offset < position) {
      active.reset();
      require(iso_stream_open(n.stream));
      active.reset(n.stream);
      position = 0;
    }
    auto consume = [&](char *buffer, size_t bytes) {
      int rc = iso_stream_read(active.get(), buffer, bytes);
      if (rc <= 0) {
        active.reset();
        throw std::runtime_error("Invalid or truncated ISO member");
      }
      position += rc;
      return rc;
    };
    std::array<char, 65536> skip;
    while (position < offset)
      consume(skip.data(), std::min<uint64_t>(skip.size(), offset - position));
    return consume(out.data(), count);
  }
  class File final : public Member {
    const IsoReader &reader;
    const Node &node;

  public:
    File(const IsoReader &r, const Node &n) : reader(r), node(n) {}
    uint64_t size() const override { return node.size; }
    size_t read(uint64_t offset, std::span<char> out) const override {
      return reader.read(node, offset, out);
    }
  };

public:
  explicit IsoReader(const char *file) : source(file), original(identity(file)) {
    imageBytes = original.size;
    if (usesUdf(source)) {
      udf.reset(udfread_init());
      if (!udf || udfread_open(udf.get(), file) < 0)
        throw std::runtime_error("Cannot read UDF image");
      indexUdf(udfread_opendir(udf.get(), "/"), "/", 0);
    } else {
      importIso(file);
      for (auto &[path, node] : nodes) {
        auto count = shared.find(node.ordinal);
        if (count != shared.end()) node.links += count->second;
      }
    }
    if (identity(file) != original)
      throw std::runtime_error("Disc image changed");
  }
private:
  void importIso(const char *file) {
    static Library library;
    IsoImage *raw = nullptr;
    require(iso_image_new("Kairna", &raw));
    image.reset(raw);
    require(iso_image_attach_data(raw, &remaining, nullptr));
    iso_tree_set_report_callback(raw, accept);
    IsoReadOpts *options = nullptr;
    require(iso_read_opts_new(&options, 0));
    std::unique_ptr<IsoReadOpts, decltype(&iso_read_opts_free)> opts(options, iso_read_opts_free);
    require(iso_read_opts_set_ecma119_map(options, 1));
    IsoDataSource *input = nullptr;
    require(iso_data_source_new_from_file(file, &input));
    std::unique_ptr<IsoDataSource, decltype(&iso_data_source_unref)> src(input, iso_data_source_unref);
    // Supply the feature output even when unused. Some libisofs releases
    // dereference it during import despite documenting it as optional.
    IsoReadImageFeatures *features = nullptr;
    require(iso_image_import(raw, input, options, &features));
    iso_read_image_features_destroy(features);
    index(ISO_NODE(iso_image_get_root(raw)), "/", 0);
  }
public:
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
      throw std::invalid_argument("Expected a disc directory");
    Json rows = Json::array();
    for (auto &p : dir.children) {
      auto row = entry(p);
      auto cost = row.dump().size() + 1;
      if (cost > budget)
        throw std::length_error("Disc listing exceeds budget");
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
      throw std::runtime_error("Disc image changed");
    if (udf)
      return std::make_unique<UdfMember>(udf.get(), path, it->second.size);
    return std::make_unique<File>(*this, it->second);
  }
  Json metadata() const {
    if (udf)
      return {{"format", "UDF"}, {"inode_count", nodes.size()}};
    return {{"format", "ISO 9660"}, {"inode_count", nodes.size()}, {"zisofs_files", compressed}};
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
          result.target = n.target;
          if (shared.contains(n.ordinal))
            result.hardLink = n.ordinal;
          return result;
        },
        [&](const std::string &p, auto &enqueue) {
          for (auto &child : nodes.at(p).children)
            enqueue(child);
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
  if (op == "mount-optical" && argc == 4)
    return mounting::mount<IsoReader>(path, argv[3], "optical");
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
    throw std::invalid_argument("Unsupported disc image operation");
  if (identity(path) != original)
    throw std::runtime_error("Disc image changed");
  return 0;
}
} // namespace image
