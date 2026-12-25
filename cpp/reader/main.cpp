// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
#include <dwarfs/block_compressor.h>
#include <dwarfs/glob_matcher.h>
#include <dwarfs/logger.h>
#include <dwarfs/os_access_generic.h>
#include <dwarfs/reader/filesystem_v2.h>
#include <dwarfs/reader/filesystem_options.h>
#include <dwarfs/reader/fsinfo_options.h>
#include <dwarfs/tool/main_adapter.h>
#include <dwarfs/utility/filesystem_extractor.h>
#include <dwarfs/version.h>
#include <dwarfs_tool_main.h>
#include <QString>
#include <QStringDecoder>

#include "compare.h"
#include "readersession.h"
#include "squashreader.h"
#include "squashwriter.h"
#include <filesystem>
#include <map>
#include <cctype>
#include "imageformat.h"
#include "erofsreader.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <iostream>
#include <functional>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
nlohmann::json imageEntry(dwarfs::reader::filesystem_v2 const &fs,
                          dwarfs::reader::dir_entry_view const &entry,
                          std::string const &path) {
  auto inode = entry.inode();
  return {{"name", path == "/" ? "" : entry.name()},
          {"path", path},
          {"is_dir", inode.is_directory()},
          {"mode", inode.mode()},
          {"size", inode.is_regular_file() ? nlohmann::json(fs.getattr(inode).size())
                                           : nlohmann::json(nullptr)}};
}

QString fold(QString const &name) {
  return name.normalized(QString::NormalizationForm_C).toCaseFolded();
}

nlohmann::json findInImage(dwarfs::reader::filesystem_v2 const &fs,
                           std::string_view query, size_t skip, std::string_view type) {
  const auto needle = fold(QString::fromUtf8(query));
  if (needle.trimmed().isEmpty() || query.size() > 4096 ||
      needle.contains(QLatin1Char('/')))
    throw std::invalid_argument("expected a filename search term");

  constexpr size_t maxResults = 500;
  constexpr size_t maxResultBytes = 2 * 1024 * 1024;
  struct ResultLimitReached {};
  nlohmann::json entries = nlohmann::json::array();
  size_t resultBytes = 0;
  bool truncated = false;
  try {
    fs.walk([&](auto entry) {
      QStringDecoder utf8(QStringDecoder::Utf8, QStringDecoder::Flag::Stateless);
      const auto name = entry.name();
      const QString decoded = utf8(QByteArrayView(name));
      if (utf8.hasError() || !fold(decoded).contains(needle)) return;
      auto path = entry.unix_path();
      if (path.empty() || path == "/") return;
      if (path.front() != '/') path.insert(0, 1, '/');
      const QString decodedPath = utf8(QByteArrayView(path));
      // The GUI can only address paths that round-trip through UTF-8.
      if (utf8.hasError() || decodedPath.contains(QChar::Null)) return;
      if ((type == "file" && !entry.inode().is_regular_file()) ||
          (type == "folder" && !entry.inode().is_directory())) return;
      if (skip) {
        --skip;
        return;
      }
      if (entries.size() == maxResults) throw ResultLimitReached{};
      auto row = imageEntry(fs, entry, path);
      resultBytes += row.dump().size() + 1;
      if (resultBytes > maxResultBytes) throw ResultLimitReached{};
      entries.push_back(std::move(row));
    });
  } catch (ResultLimitReached const &) {
    truncated = true;
  }
  return {{"entries", std::move(entries)}, {"truncated", truncated}};
}

nlohmann::json listImage(comparison::Filesystem const &fs, std::string path,
                         std::string_view mode, size_t *budget = nullptr) {
  // Select before serializing metadata: a narrow query must not expand all
  // unrelated directories. Lookup is literal and never traverses symlinks.
  if (path.empty() || path.front() != '/' ||
      path.find("//") != std::string::npos ||
      (mode != "entry" && mode != "children" && mode != "subtree"))
    throw std::invalid_argument("invalid image listing query");
  while (path.size() > 1 && path.back() == '/') path.pop_back();
  for (auto const &component : std::filesystem::path(path))
    if (component == "." || component == "..")
      throw std::invalid_argument("dot components are not allowed");
  auto found = fs.find(path);
  if (!found)
    throw std::invalid_argument("no such path in image: " + path);
  auto stored = found->unix_path();
  if (stored.empty()) stored = "/";
  else if (stored.front() != '/') stored = "/" + stored;
  if (stored != path)
    throw std::invalid_argument("no such literal path in image: " + path);
  if (mode == "children" && !found->inode().is_directory())
    throw std::invalid_argument("not a directory in image: " + path);
  nlohmann::json entries = nlohmann::json::array();
  auto append = [&](auto const &entry, std::string const &entryPath) {
    auto row = imageEntry(fs, entry, entryPath);
    if (budget) {
      const auto bytes = row.dump().size() + 1;
      if (bytes > *budget) throw std::length_error("listing exceeds session limit");
      *budget -= bytes;
    }
    entries.push_back(std::move(row));
  };
  std::function<void(dwarfs::reader::dir_entry_view const &,
                     std::string const &, bool)> children;
  children = [&](auto const &entry, std::string const &parent, bool recursive) {
    auto directory = fs.opendir(entry.inode());
    if (!directory) return;
    // Offsets zero and one are synthetic dot entries, not stored children.
    for (size_t offset = 2; auto child = fs.readdir(*directory, offset); ++offset) {
      auto name = child->name();
      if (name.empty() || name == "." || name == ".." ||
          name.find('/') != std::string::npos || name.find('\0') != std::string::npos)
        throw std::invalid_argument("unsafe entry name in image");
      auto childPath = parent + (parent == "/" ? "" : "/") + name;
      append(*child, childPath);
      if (recursive && child->inode().is_directory()) children(*child, childPath, true);
    }
  };
  if (mode != "children") append(*found, path);
  if (mode != "entry") children(*found, path, mode == "subtree");
  std::sort(entries.begin(), entries.end(), [](auto const &a, auto const &b) {
    return a["path"] < b["path"];
  });
  return {{"entries", std::move(entries)}};
}

class DwarfsMember final : public image::Member {
  comparison::Filesystem const &fs;
  comparison::Inode inode;
  uint64_t length;

public:
  DwarfsMember(comparison::Filesystem const &fs, comparison::Inode inode, uint64_t length)
      : fs(fs), inode(inode), length(length) {}
  uint64_t size() const override { return length; }
  size_t read(uint64_t offset, std::span<char> output) const override {
    if (offset >= length || output.empty()) return 0;
    auto count = std::min<uint64_t>(length - offset, output.size());
    auto n = fs.read(inode.inode_num(), output.data(), count, offset);
    if (n <= 0 || static_cast<uint64_t>(n) > count)
      throw std::runtime_error("invalid member read");
    return n;
  }
};

class DwarfsReader final : public image::IndexedReader, public image::Search {
  comparison::Filesystem const &fs;

public:
  explicit DwarfsReader(comparison::Filesystem const &fs) : fs(fs) {}
  nlohmann::json children(std::string const &path, size_t budget) const override {
    return listImage(fs, path, "children", &budget);
  }
  void walk(Visitor const &visit, bool dataOrder) const override {
    auto emitEntry = [&](auto entry) {
      auto inode = entry.inode();
      auto attr = fs.getattr(inode);
      image::Entry item;
      item.mode = inode.mode();
      item.uid = attr.uid();
      item.gid = attr.gid();
      item.seconds = attr.mtimespec().sec;
      item.nanos = attr.mtimespec().nsec;
      if (inode.is_regular_file()) {
        if (attr.size() < 0) throw std::runtime_error("invalid file size");
        item.size = attr.size();
      }
      if (inode.is_symlink()) item.target = fs.readlink(inode);
      if (S_ISBLK(item.mode) || S_ISCHR(item.mode)) item.device = attr.rdev();
      visit(entry.unix_path(), std::move(item));
    };
    if (dataOrder) fs.walk_data_order(emitEntry);
    else fs.walk(emitEntry);
  }
  image::Search const *search() const override { return this; }
  nlohmann::json find(std::string const &term, size_t skip,
                      std::string const &filter) const override {
    return findInImage(fs, term, skip, filter);
  }
  std::unique_ptr<image::Member> open(std::string const &path, uint64_t limit) const override {
    auto entry = fs.find(path);
    if (!entry || !entry->inode().is_regular_file()) return {};
    auto size = fs.getattr(entry->inode()).size();
    if (size < 0 || static_cast<uint64_t>(size) > limit) return {};
    return std::make_unique<DwarfsMember>(fs, entry->inode(), size);
  }
};

// The adapter borrows the DwarFS filesystem for the lifetime of the reader.
static ImageBackend readerBackend(char const *path) {
  const auto backend = imageBackend(QString::fromLocal8Bit(path));
  if (backend == ImageBackend::Unavailable)
    throw std::invalid_argument("Unsupported image format");
  return backend;
}

struct OpenImage {
  std::optional<comparison::Filesystem> filesystem;
  std::unique_ptr<image::IndexedReader> reader;

  OpenImage(dwarfs::stream_logger &logger, dwarfs::os_access_generic &os, char const *path,
            dwarfs::reader::filesystem_options const &options) {
    if (readerBackend(path) == ImageBackend::SquashFS)
      reader = image::openSquash(path);
    else {
      filesystem.emplace(logger, os, path, options);
      reader = std::make_unique<DwarfsReader>(*filesystem);
    }
  }
};

// Internal protocol. A single image stays open for this process's lifetime.
// Each line requests one bounded member. A reply is "id length\n" followed
// by exactly length bytes, or "id -1\n" for an unavailable member.
int previewSession(char const *image) {
  auto const original = comparison::identity(image);
  dwarfs::os_access_generic os;
  dwarfs::stream_logger logger(std::cerr, os);
  dwarfs::reader::filesystem_options options;
  options.block_cache.max_bytes = 32U << 20;
  options.block_cache.num_workers = 2;
  comparison::Filesystem fs(logger, os, image, options);
  DwarfsReader backend(fs);
  image::Reader const &reader = backend;
  return image::servePreview(reader, image, original);
}

// The helper owns all filesystem state. A request is [id, limit, operation,
// value, offset, filter]. Replies use the same length framing as previews.
int metadataSession(char const *image, char const *other, bool verify) {
  using namespace comparison;
  const auto a = identity(image);
  const auto b = other ? identity(other) : a;
  auto unchanged = [&] {
    return a == identity(image) && (!other || b == identity(other));
  };
  dwarfs::os_access_generic os;
  dwarfs::stream_logger logger(std::cerr, os);
  dwarfs::reader::filesystem_options options;
  options.block_cache.max_bytes = 32U << 20;
  options.block_cache.num_workers = 2;
  OpenImage left(logger, os, image, options);
  auto const &reader = *left.reader;
  std::optional<OpenImage> right;
  std::optional<Index> index;
  image::Page page;
  if (other) {
    page = [&](size_t skip, std::string const &filter) {
      if (!index) {
        right.emplace(logger, os, other, options);
        index.emplace(reader, *right->reader, verify);
      }
      return index->page(skip, filter);
    };
  }
  return image::serveMetadata(reader, unchanged, page);
}
} // namespace

// Private, positional protocol. stdout is JSON for inspect/ls/find/compare/version and raw
// bytes for cat; all diagnostics go to stderr. The public C++ CLI owns argument
// validation, stable envelopes, locking and atomic destination publication.
// Staged images have random names. Read the selected format explicitly and
// report only totals by extension, without retaining the entire tree.
static nlohmann::json squashBuildSummary(char const *path) {
  auto reader = image::openSquash(path);
  std::vector<std::string> pending{"/"};
  size_t queued = 1;
  using Totals = std::pair<uint64_t, uint64_t>;
  std::map<std::string, Totals> types;
  while (!pending.empty()) {
    auto parent = std::move(pending.back());
    pending.pop_back();
    queued -= parent.size();
    auto children = reader->children(parent, 64U << 20);
    for (auto const &row : children.at("entries")) {
      if (row.at("is_dir").get<bool>()) {
        auto child = row.at("path").get<std::string>();
        queued += child.size();
        if (queued > (16U << 20) || pending.size() >= 131072)
          throw std::length_error("SquashFS directory queue too large");
        pending.push_back(std::move(child));
      } else if (!row.at("size").is_null()) {
        auto ext = std::filesystem::path(row.at("name").get<std::string>()).extension().string();
        if (ext.empty() || ext.size() > 16) ext = "(no extension)";
        for (auto &ch : ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (types.size() >= 4096 && !types.contains(ext)) ext = "Other";
        auto &total = types[ext];
        ++total.first;
        total.second += row.at("size").get<uint64_t>();
      }
    }
  }
  return nlohmann::json{{"types", types}};
}

extern "C" int kairna_erofs_mkfs(int, char **);

static int buildErofs(const char *source, const char *output, const char *codec) {
  if (!erofsCompressionMethods().contains(QString::fromLatin1(codec)))
    throw std::invalid_argument("Unsupported EROFS compressor");
  struct stat st{};
  if (::lstat(output, &st) || !S_ISREG(st.st_mode) || st.st_size || st.st_nlink != 1 ||
      st.st_uid != ::geteuid())
    throw std::invalid_argument("Expected an empty private EROFS staging file");
  const auto root = std::filesystem::canonical(source);
  const auto relative = std::filesystem::canonical(output).lexically_relative(root);
  if (!std::filesystem::is_directory(root) || relative.empty() || *relative.begin() != "..")
    throw std::invalid_argument("Save the EROFS image outside the source folder");
  std::cerr << "scanning" << std::endl;
  for (const auto &entry : std::filesystem::recursive_directory_iterator(root)) {
    const auto status = entry.symlink_status();
    if (!std::filesystem::is_directory(status) && !std::filesystem::is_regular_file(status) &&
        !std::filesystem::is_symlink(status))
      throw std::invalid_argument("Special files are unsupported in EROFS images");
  }
  // The embedded writer runs once in this short-lived engine process.
  // Keep operands separate from options, including names beginning with '-'.
  std::vector<std::string> args{"mkfs.erofs", "--quiet", "-b4096", "-x-1"};
  if (std::string_view(codec) != "none") args.emplace_back(std::string("-z") + codec);
  args.insert(args.end(), {"--", output, root.string()});
  std::vector<char *> raw;
  for (auto &arg : args) raw.push_back(arg.data());
  raw.push_back(nullptr);
  std::cerr << "compressing" << std::endl;
  return kairna_erofs_mkfs(static_cast<int>(args.size()), raw.data());
}

int main(int argc, char **argv) {
  try {
    if (argc == 5 && std::string_view(argv[1]) == "build-erofs")
      return buildErofs(argv[2], argv[3], argv[4]);
    if ((argc == 4 && (std::string_view(argv[1]) == "squash-checksums" || std::string_view(argv[1]) == "squash-check")) ||
        (argc == 3 && std::string_view(argv[1]) == "squash-status")) {
      image::squashCommand(argv, argc);
      return 0;
    }
    if ((argc == 4 || argc == 5 || argc == 7) && std::string_view(argv[1]) == "build-squashfs") {
      auto settings = squashPreset(QStringLiteral("balanced"));
      if (argc >= 5) {
        settings.codec = QString::fromLatin1(argv[4]);
        settings.level = squashDefaultLevel(settings.codec);
      }
      if (argc == 7) {
        bool levelOk, blockOk;
        settings.level = QString::fromLatin1(argv[5]).toInt(&levelOk);
        settings.blockKiB = QString::fromLatin1(argv[6]).toInt(&blockOk);
        if (!levelOk || !blockOk || !settings.valid())
          throw std::invalid_argument("Invalid SquashFS settings");
      }
      image::buildSquash(argv[2], argv[3], settings);
      return 0;
    }
    if (argc == 3 && std::string_view(argv[1]) == "squash-build-summary") {
      std::cout << squashBuildSummary(argv[2]).dump() << std::endl;
      return 0;
    }
    if (argc == 3 && (std::string_view(argv[1]) == "erofs-status" ||
                      std::string_view(argv[1]) == "erofs-header" ||
                      std::string_view(argv[1]) == "erofs-peek" ||
                      std::string_view(argv[1]) == "erofs-usage")) {
      using enum image::ErofsReport;
      const std::string_view op(argv[1]);
      image::erofsStatus(argv[2], op == "erofs-header" ? Header : op == "erofs-usage" ? Usage :
                                  op == "erofs-peek" ? Peek : Status);
      return 0;
    }
    if (argc == 3 &&
        (std::string_view(argv[1]) == "browse-session-v1" ||
         std::string_view(argv[1]) == "preview-session-v1") &&
        imageCapabilities(QString::fromLocal8Bit(argv[2])).format == ImageFormat::Erofs)
      return image::erofsSession(argv[2], std::string_view(argv[1]) == "preview-session-v1");
    if (argc == 3 &&
        (std::string_view(argv[1]) == "browse-session-v1" ||
         std::string_view(argv[1]) == "preview-session-v1") &&
        readerBackend(argv[2]) == ImageBackend::SquashFS)
      return image::squashSession(argv[2], std::string_view(argv[1]) == "preview-session-v1");
    if (argc == 3 && std::string_view(argv[1]) == "browse-session-v1")
      return metadataSession(argv[2], nullptr, false);
    if (argc == 5 && std::string_view(argv[1]) == "compare-session-v1") {
      std::string_view mode(argv[4]);
      if (mode != "quick" && mode != "content") return 4;
      return metadataSession(argv[2], argv[3], mode == "content");
    }
    if (argc == 3 && std::string_view(argv[1]) == "preview-session-v1")
      return previewSession(argv[2]);
    if (argc >= 2) {
      using namespace dwarfs::tool;
      std::string_view op(argv[1]);
      if (op == "validate-compression" && argc == 3) {
        dwarfs::block_compressor compressor(argv[2]);
        return 0;
      }
      if (op == "mkdwarfs")
        return main_adapter(mkdwarfs_main).safe(argc - 1, argv + 1);
      if (op == "dwarfsck")
        return main_adapter(dwarfsck_main).safe(argc - 1, argv + 1);
      if (op == "dwarfsextract")
        return main_adapter(dwarfsextract_main).safe(argc - 1, argv + 1);
      if (op == "mount-erofs" && argc == 4)
        return image::mountErofs(argv[2], argv[3]);
      if (op == "mount-squashfs" && argc == 4)
        return image::mountSquash(argv[2], argv[3]);
      if (op == "dwarfs")
        return main_adapter(dwarfs_main).safe(argc - 1, argv + 1);
    }
    if (argc == 2 && std::string_view(argv[1]) == "version") {
      std::cout << "{\"protocol\":1,\"dwarfs\":\"" << DWARFS_VERSION_MAJOR
                << '.' << DWARFS_VERSION_MINOR << '.' << DWARFS_VERSION_PATCH
                << "\"}\n";
      return 0;
    }
    if (argc >= 2 && std::string_view(argv[1]) == "compare") {
      if (argc != 6 && argc != 7)
        throw std::invalid_argument("expected two images, quick|content, offset and optional filter");
      std::string_view filter = argc == 7 ? argv[6] : "all";
      if (filter != "all" && filter != "added" && filter != "removed" && filter != "changed")
        throw std::invalid_argument("invalid comparison filter");
      std::string_view mode(argv[4]), raw(argv[5]);
      size_t offset = 0;
      auto end = raw.data() + raw.size();
      auto result = std::from_chars(raw.data(), end, offset);
      if ((mode != "quick" && mode != "content") ||
          result.ec != std::errc() || result.ptr != end)
        throw std::invalid_argument("invalid comparison mode or offset");
      auto a = comparison::identity(argv[2]), b = comparison::identity(argv[3]);
      dwarfs::os_access_generic os;
      dwarfs::stream_logger logger(std::cerr, os);
      // Two live images would otherwise each reserve a full reader cache and
      // start a machine-sized worker pool for a sequential comparison.
      dwarfs::reader::filesystem_options options;
      options.block_cache.max_bytes = 32U << 20;
      options.block_cache.num_workers = 2;
      OpenImage left(logger, os, argv[2], options);
      OpenImage right(logger, os, argv[3], options);
      auto output = comparison::Index(*left.reader, *right.reader, mode == "content").page(offset, filter).dump();
      if (a != comparison::identity(argv[2]) || b != comparison::identity(argv[3]))
        throw std::runtime_error("image changed during comparison");
      std::cout << output << std::endl;
      return std::cout ? 0 : 9;
    }
    if (argc < 3)
      throw std::invalid_argument(
          "expected an image and a reader command");
    std::string_view command(argv[1]);
    if ((command == "inspect" && argc != 3) ||
        (command == "cat" && argc != 4 && argc != 5) ||
        (command == "extract" && argc != 4) ||
        (command == "ls" && argc != 5) || (command == "find" && argc != 4 && argc != 6) ||
        (command == "extract-selected" && argc < 5) ||
        (command != "inspect" && command != "cat" && command != "extract" &&
         command != "extract-selected" && command != "ls" && command != "find"))
      throw std::invalid_argument("invalid reader protocol arguments");
    if (imageCapabilities(QString::fromLocal8Bit(argv[2])).format == ImageFormat::Erofs) {
      if (command == "extract" || command == "extract-selected")
        image::extractErofs(argv[2], argv[3], std::span(argv + 4, argc - 4));
      else
        image::erofsCommand(argv, argc);
      return 0;
    }
    if ((command == "extract" || command == "extract-selected") &&
        readerBackend(argv[2]) == ImageBackend::SquashFS) {
      image::extractSquash(argv[2], argv[3], std::span(argv + 4, argc - 4));
      return 0;
    }
    if (readerBackend(argv[2]) == ImageBackend::SquashFS) {
      image::squashCommand(argv, argc);
      return 0;
    }
    dwarfs::os_access_generic os;
    dwarfs::stream_logger logger(std::cerr, os);
    dwarfs::reader::filesystem_v2 fs(logger, os, argv[2]);
    if (command == "inspect") {
      std::cout << fs.info_as_json(
                         {.features = dwarfs::reader::fsinfo_features::parse(
                              "metadata_summary,directory_tree")})
                       .dump()
                << '\n';
    } else if (command == "ls") {
      std::cout << listImage(fs, argv[3], argv[4]).dump() << '\n';
    } else if (command == "find") {
      size_t offset{};
      std::string_view type = "all";
      if (argc == 6) {
        std::string_view text(argv[4]);
        const auto end = text.data() + text.size();
        const auto parsed = std::from_chars(text.data(), end, offset);
        type = argv[5];
        if (parsed.ec != std::errc{} || parsed.ptr != end ||
            (type != "all" && type != "file" && type != "folder"))
          throw std::invalid_argument("invalid search offset or type");
      }
      std::cout << findInImage(fs, argv[3], offset, type).dump() << '\n';
    } else if (command == "cat") {
      // Exact path lookup, never a glob; brackets and asterisks are filenames.
      std::string path(argv[3]);
      if (path.empty() || path == "/")
        throw std::invalid_argument("expected a file path");
      for (auto const &component : std::filesystem::path(path))
        if (component == "." || component == "..")
          throw std::invalid_argument("dot components are not allowed");
      auto entry = fs.find(path);
      if (!entry || !entry->inode().is_regular_file())
        throw std::invalid_argument("no regular file at requested image path");
      auto inode = entry->inode();
      auto size = fs.getattr(inode).size();
      if (size < 0) throw std::invalid_argument("invalid image member size");
      if (argc == 5) {
        const std::string_view raw(argv[4]);
        uint64_t limit = 0;
        const auto [end, error] = std::from_chars(raw.data(), raw.data() + raw.size(), limit);
        if (error != std::errc() || end != raw.data() + raw.size() || limit == 0)
          throw std::invalid_argument("invalid file size limit");
        if (static_cast<uint64_t>(size) > limit)
          throw std::invalid_argument("image member exceeds the file size limit");
      }
      std::array<char, 128 * 1024> buffer;
      dwarfs::file_off_t offset = 0;
      while (offset < size) {
        auto n =
            fs.read(inode.inode_num(), buffer.data(),
                    std::min<uint64_t>(buffer.size(), size - offset), offset);
        if (n == 0)
          throw std::runtime_error("unexpected end of image file");
        std::cout.write(buffer.data(), static_cast<std::streamsize>(n));
        if (!std::cout)
          throw std::runtime_error("could not write file data");
        offset += static_cast<dwarfs::file_off_t>(n);
      }
    } else {
      // Single writer keeps libarchive's secure-symlink checks enabled. The
      // extractor changes cwd, isolated inside this short-lived helper process.
      dwarfs::glob_matcher matcher;
      bool const selected = command == "extract-selected";
      if (selected) {
        // Resolve literal paths against stored entries, never through symlinks.
        std::map<std::string, std::pair<std::string, bool>> entries;
        fs.walk([&](auto entry) {
          auto raw = entry.unix_path();
          auto path = raw.empty() || raw == "/" ? "/"
                      : raw.front() == '/'      ? raw
                                                : "/" + raw;
          entries.emplace(path, std::pair{raw, entry.inode().is_directory()});
        });
        std::vector<std::string> roots;
        auto escape = [](std::string const &path) {
          std::string pattern;
          for (char c : path) {
            if (std::string_view(R"(\*?[]{})").find(c) !=
                std::string_view::npos)
              pattern += '\\';
            pattern += c;
          }
          return pattern;
        };
        for (int i = 4; i < argc; ++i) {
          std::string path(argv[i]);
          if (path.empty() || path.front() != '/' ||
              path.find("//") != std::string::npos)
            throw std::invalid_argument(
                "selection must be an absolute image path");
          while (path.size() > 1 && path.back() == '/')
            path.pop_back();
          for (auto const &part : std::filesystem::path(path))
            if (part == "." || part == "..")
              throw std::invalid_argument("dot components are not allowed");
          auto found = entries.find(path);
          if (found == entries.end())
            throw std::invalid_argument("no such path in image: " + path);
          roots.push_back(path);
          auto const &[raw, directory] = found->second;
          // Explicit options prevent interpretation of leading i: or :
          // prefixes.
          matcher.add_pattern(escape(raw), dwarfs::glob_matcher::options{});
          if (directory)
            matcher.add_pattern(path == "/" ? "**" : escape(raw) + "/**",
                                dwarfs::glob_matcher::options{});
        }
        auto wanted = [&](std::string const &path) {
          return std::any_of(roots.begin(), roots.end(), [&](auto const &root) {
            return root == "/" || path == root || path.starts_with(root + '/');
          });
        };
        // Upstream ** uses a regex dot, which excludes line breaks. Supplement
        // those entries with escaped exact patterns so all legal names work.
        for (auto const &[path, value] : entries)
          if (wanted(path) && !matcher.match(value.first))
            matcher.add_pattern(escape(value.first),
                                dwarfs::glob_matcher::options{});
        // Fail closed if any glob translation differs from literal selection.
        // This metadata-only pass completes before the extractor reads data.
        for (auto const &[path, value] : entries) {
          if (matcher.match(value.first) != wanted(path))
            throw std::runtime_error("literal selection matcher mismatch");
        }
      }
      dwarfs::utility::filesystem_extractor extractor(logger, os);
      extractor.open_disk(argv[3], 0);
      dwarfs::utility::filesystem_extractor_options options;
      options.include_matching_directories = selected;
      if (!extractor.extract(fs, selected ? &matcher : nullptr, options))
        throw std::runtime_error("image extraction failed");
      extractor.close();
    }
    std::cout.flush();
    if (!std::cout)
      throw std::runtime_error("could not flush output");
    return 0;
  } catch (std::invalid_argument const &e) {
    std::cerr << e.what() << '\n';
    return 4;
  } catch (std::exception const &e) {
    std::cerr << e.what() << '\n';
    return 9;
  }
}
