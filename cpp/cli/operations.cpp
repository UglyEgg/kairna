// SPDX-License-Identifier: GPL-3.0-or-later
#include "core.h"
#include "../reader/imageformat.h"
#include "../reader/usage.h"
#include "../common/preview_marker.h"
#include <QCryptographicHash>
#include <QFile>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <charconv>
#include <cctype>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <iostream>
#include <linux/fs.h>
#include <map>
#include <set>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <unistd.h>
namespace ctl {
namespace {

bool storage_full(fs::path const &directory) {
  struct statvfs space {};
  return ::statvfs(directory.c_str(), &space) == 0 &&
         (space.f_bavail == 0 || (space.f_files != 0 && space.f_favail == 0));
}

fs::path checked_preview_stage(fs::path const &raw, fs::path const &dest)
{
  const auto stage = fs::absolute(raw).lexically_normal();
  struct stat info {};
  if (!stage.filename().string().starts_with(".kairna-preview-") ||
      ::lstat(stage.c_str(), &info) != 0 || !S_ISDIR(info.st_mode) ||
      info.st_uid != ::geteuid() || (info.st_mode & 077) != 0)
    throw Error(4, "preview staging directory must be private and owned by the caller");
  std::error_code ec;
  const auto canonical = fs::canonical(stage, ec);
  if (ec || canonical.parent_path() != dest.parent_path())
    throw Error(4, "preview staging directory must be beside the output image");
  return canonical;
}

constexpr auto preview_candidate = "candidate.dwarfs";

class PreviewLease {
public:
  PreviewLease(fs::path const &path, int mode)
      : fd(::open(path.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)) {
    struct stat info {};
    if (fd >= 0 && (::fstat(fd, &info) != 0 || info.st_uid != ::geteuid() ||
        (info.st_mode & 0777) != 0700 ||
        (kairna::hasPreviewMarker(fd) ? !kairna::validPreviewMarker(fd)
                                         : !(info.st_mode & S_ISVTX)) ||
        ::flock(fd, mode | LOCK_NB) != 0)) {
      ::close(fd);
      fd = -1;
    }
  }
  ~PreviewLease() { if (fd >= 0) ::close(fd); }
  PreviewLease(PreviewLease const &) = delete;
  PreviewLease &operator=(PreviewLease const &) = delete;
  int descriptor() const { return fd; }
private:
  int fd;
};

void reclaim_abandoned_previews(fs::path const &parent, fs::path const &current)
{
  std::error_code ec;
  for (fs::directory_iterator it(parent, ec), end; !ec && it != end; it.increment(ec)) {
    cancellation_point();
    const auto path = it->path();
    if (path == current || !path.filename().string().starts_with(".kairna-preview-") ||
        path.filename().string().size() != sizeof(".kairna-preview-") - 1 + 6)
      continue;
    PreviewLease lease(path, LOCK_EX);
    const int fd = lease.descriptor();
    if (fd < 0) continue;

    // Walk the pinned directory and unlink only files created by the preview flow.
    const auto pinned = fs::path("/proc/self/fd") / std::to_string(fd);
    const bool marker = kairna::validPreviewMarker(fd);
    std::error_code scanError;
    bool unexpected = false;
    for (fs::directory_iterator items(pinned, scanError), done;
         !scanError && items != done; items.increment(scanError)) {
      const auto name = items->path().filename().string();
      if (marker && name == kairna::previewMarkerName) continue;
      const bool temporary = name.starts_with(".kairna-") && name.size() == sizeof(".kairna-XXXXXX") - 1;
      struct stat file {};
      if ((!temporary && name != preview_candidate) ||
          ::fstatat(fd, name.c_str(), &file, AT_SYMLINK_NOFOLLOW) != 0 ||
          !S_ISREG(file.st_mode) || file.st_uid != ::geteuid() ||
          ::unlinkat(fd, name.c_str(), 0) != 0)
        unexpected = true;
    }
    if (scanError || unexpected) continue;
    if (marker && ::unlinkat(fd, kairna::previewMarkerName, 0) != 0) continue;
    struct stat held {}, named {};
    if (::fstat(fd, &held) == 0 && ::lstat(path.c_str(), &named) == 0 &&
        held.st_dev == named.st_dev && held.st_ino == named.st_ino)
      ::rmdir(path.c_str());
  }
}

// The copy client owns this private sibling directory so a forced CLI stop
// cannot orphan data outside its cleanup scope. Pin it until publication ends.
class CopyStaging {
public:
  explicit CopyStaging(fs::path const &parent) : directory(parent) {
    const char *value = std::getenv("KAIRNA_COPY_STAGING_DIR");
    if (!value) return;
    const fs::path rawPath(value);
    const auto name = rawPath.filename();
    const auto invalid = [] {
      return Error(2, "copy staging must be a private, owned sibling directory");
    };
    if (!rawPath.is_absolute() || name.empty() || name == "." || name == "..")
      throw invalid();
    std::error_code parentError, stagingError;
    const auto canonicalParent = fs::canonical(parent, parentError);
    const auto stagingParent = fs::canonical(rawPath.parent_path(), stagingError);
    if (parentError || stagingError || stagingParent != canonicalParent)
      throw invalid();

    // The final component must be a directory entry in the destination
    // parent itself. Resolve aliases to the parent, but never follow a
    // symlink in the staging entry.
    const int parentFd = ::open(canonicalParent.c_str(),
                                O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (parentFd < 0)
      throw invalid();
    struct stat parentInfo {};
    if (::fstat(parentFd, &parentInfo) == 0)
      fd = ::openat(parentFd, name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    ::close(parentFd);
    struct stat info {};
    if (fd < 0 || ::fstat(fd, &info) != 0 || info.st_uid != ::geteuid() ||
        (info.st_mode & 077) != 0 || info.st_dev != parentInfo.st_dev) {
      if (fd >= 0) ::close(fd);
      throw invalid();
    }
    directory = fs::path("/proc/self/fd") / std::to_string(fd);
  }
  CopyStaging(const CopyStaging &) = delete;
  CopyStaging &operator=(const CopyStaging &) = delete;
  ~CopyStaging() { if (fd >= 0) ::close(fd); }
  fs::path directory;
private:
  int fd = -1;
};

std::vector<std::string> extractionArguments(std::vector<std::string> const &raw) {
  const std::set<std::string> values{"--pattern", "--image-offset", "--num-workers", "--num-disk-writers", "--cache-size", "--log-level"};
  const std::set<std::string> switches{"--skip-devices", "--skip-specials", "--stdout-progress", "--log-with-context"};
  std::vector<std::string> result;
  bool patterns = false;
  for (size_t i = 0; i < raw.size(); ++i) {
    auto token = raw[i];
    if (!patterns && token == "--") { patterns = true; continue; }
    if (patterns || token.empty() || token[0] != '-') {
      result.push_back("--pattern=" + token);
      continue;
    }
    if (token.size() > 2 && token[2] != '=' && token[0] == '-' && token[1] != '-' &&
        (token[1] == 'O' || token[1] == 'n' || token[1] == 's'))
      token.insert(2, "=");
    const auto equal = token.find('=');
    auto option = token.substr(0, equal);
    std::string value = equal == std::string::npos ? "" : token.substr(equal + 1);
    if (option == "-O") option = "--image-offset";
    if (option == "-n") option = "--num-workers";
    if (option == "-s") option = "--cache-size";
    if (switches.contains(option) && equal == std::string::npos) {
      result.push_back(option);
    } else if (values.contains(option)) {
      if (equal == std::string::npos) {
        if (++i == raw.size()) throw Error(2, "missing extraction option value: " + option);
        value = raw[i];
      }
      if (option == "--num-disk-writers" && value != "0")
        throw Error(2, "extraction uses one secure filesystem writer (--num-disk-writers=0)");
      result.push_back(option + "=" + value);
    } else {
      throw Error(2, "unsupported extraction option: " + option + "; input, output, integrity and operation mode are owned by kairna");
    }
  }
  return result;
}

image::UsageNode summarize_usage(J const &node, std::string const &parent, size_t depth) {
  const bool directory = node.value("type", "") == "directory";
  std::string name, path;
  if (depth <= image::UsageNode::maxDepth) {
    name = node.value("name", "");
    path = parent.empty() ? "/" : parent + (parent == "/" ? "" : "/") + name;
  }
  image::UsageAccumulator summary(depth);
  if (directory && node.contains("inodes") && node["inodes"].is_array())
    for (const auto &child : node["inodes"])
      summary.add(summarize_usage(child, path, depth + 1));
  return std::move(summary).finish(name, path, directory,
      !directory && node.value("type", "") != "other",
      node.contains("size") && node["size"].is_number_unsigned() ? node["size"].get<uint64_t>() : 0);
}

J usage_summary(J const &tree) {
  if (!tree.contains("root")) throw Error(9, "image metadata has no root");
  return summarize_usage(tree["root"], "", 0).result();
}

} // namespace

J inspect(fs::path const &image) {
  if (!fs::is_regular_file(image))
    throw Error(4, "image does not exist or is not a regular file: " +
                       image.string());
  auto r = engine("inspect", {image.string()});
  try {
    require_success(r);
  } catch (Error const &e) {
    throw Error(e.code, image.string() + ": " + e.what(), e.details);
  }
  return J::parse(r.out.toStdString());
}
J listing(J const &tree) {
  if (!tree.contains("root"))
    throw Error(9, "image metadata has no root");
  J out = J::array();
  std::function<void(J const &, std::string const &)> walk =
      [&](J const &node, std::string const &parent) {
        auto name = node.value("name", "");
        bool dir = node.value("type", "") == "directory";
        auto path =
            parent.empty() ? "/" : parent + (parent == "/" ? "" : "/") + name;
        out.push_back(
            {{"name", name},
             {"path", path},
             {"is_dir", dir},
             {"size", dir ? J(nullptr) : node.value("size", J(nullptr))},
             {"mode", node.value("mode", J(nullptr))}});
        if (dir && node.contains("inodes"))
          for (auto const &child : node["inodes"])
            walk(child, path);
      };
  walk(tree["root"], "");
  std::sort(out.begin(), out.end(),
            [](auto const &a, auto const &b) { return a["path"] < b["path"]; });
  return out;
}
J read_command(Input const &in, Config const &) {
  fs::path image = in.positions[0];
  std::error_code source_status;
  if (!fs::is_regular_file(image, source_status))
    throw Error(4, "image is not an accessible regular file: " + image.string(),
                {{"reason", "image_unavailable"}});
  const auto addCapabilities = [&](J &tree) {
    const auto caps = imageCapabilities(qs(image.string()));
    J algorithms = J::array();
    for (auto const &name : caps.checksumAlgorithms) algorithms.push_back(str(name));
    tree["capabilities"] = {{"integrity_check", caps.integrityCheck()}, {"comparison", caps.comparison},
                            {"compression_profiles", caps.compressionProfiles}, {"checksum_algorithms", algorithms}};
  };
  const bool iso = imageBackend(qs(image.string())) == ImageBackend::Optical;
  const bool cram = imageBackend(qs(image.string())) == ImageBackend::CramFS;
  if ((in.command == "usage" || in.command == "peek") &&
      (iso || cram || imageCapabilities(qs(image.string())).format == ImageFormat::Erofs)) {
    auto result = engine(iso ? (in.command == "peek" ? "iso-peek" : "iso-usage") :
                         cram ? (in.command == "peek" ? "cram-peek" : "cram-usage") :
                         (in.command == "peek" ? "erofs-peek" : "erofs-usage"), {image.string()});
    require_success(result);
    auto details = J::parse(result.out.toStdString());
    if (in.command == "peek") addCapabilities(details["format"]);
    return details;
  }
  const auto backend = imageBackend(qs(image.string()));
  if (backend == ImageBackend::Unavailable) throw Error(2, "Unsupported image format");
  if ((cram || iso) && in.command != "extract" && in.command != "cat" && in.command != "ls")
    throw Error(2, "Unsupported disc image operation");
  if (backend == ImageBackend::Erofs && in.command != "extract" && in.command != "cat" &&
      in.command != "ls" && in.command != "fsck")
    throw Error(2, "Unsupported EROFS operation");
  if (in.command == "cat") {
    auto inner = in.positions[1];
    fs::path dest = output_path(in.positions[2]);
    if (path_exists(dest) && !in.has("force"))
      throw Error(4, "destination exists; pass --force to overwrite", {{"reason", "destination_exists"}});
    const auto first = inner.find_first_not_of('/');
    if (first == std::string::npos)
      throw Error(4, "expected a file path inside the image");
    for (auto const &p : fs::path(inner))
      if (p == "." || p == "..")
        throw Error(4, "dot path components are not allowed");
    std::optional<unsigned> outputMode;
    if (in.has("output-mode")) {
      const auto raw = in.get("output-mode");
      unsigned mode = 0;
      const auto [end, error] = std::from_chars(raw.data(), raw.data() + raw.size(), mode, 8);
      if (error != std::errc() || end != raw.data() + raw.size() || mode > 07777)
        throw Error(2, "invalid octal output mode");
      outputMode = mode;
    }
    CopyStaging ownedStaging(dest.parent_path());
    Temp tmp(ownedStaging.directory, dest);
    std::vector<std::string> readerArgs{image.string(), inner};
    if (in.has("max-bytes")) {
      const auto raw = in.get("max-bytes");
      uint64_t limit = 0;
      const auto [end, error] = std::from_chars(raw.data(), raw.data() + raw.size(), limit);
      if (error != std::errc() || end != raw.data() + raw.size() || limit == 0)
        throw Error(2, "invalid file size limit");
      readerArgs.push_back(raw);
    }
    auto r = engine("cat", readerArgs, tmp.path);
    require_success(r);
    auto bytes = fs::file_size(tmp.path);
    if (outputMode) {
      const int fd = ::open(tmp.path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
      int failure = fd < 0 ? errno : 0;
      if (fd >= 0) {
        if (::fchmod(fd, static_cast<mode_t>(*outputMode)) != 0)
          failure = errno;
        ::close(fd);
      }
      if (failure)
        throw Error(9, "cannot set output permissions for " + dest.string() + ": " +
                           std::strerror(failure),
                    {{"reason", "destination_permissions"}, {"errno", failure},
                     {"destination", dest.string()}});
    }
    publish(tmp.path, dest, in.has("force"));
    return {{"inner_path", inner},
            {"dest", in.positions[2]},
            {"bytes", bytes},
            {"pattern_used", inner.substr(first)},
            {"tool", {{"tool", r.payload}}}};
  }
  if (in.command == "extract") {
    fs::path dest = output_path(in.positions[1]);
    // Extraction can write many paths. Never merge into an existing directory:
    // a same-named entry in the image could otherwise replace a user's file.
    // Build the complete tree beside the requested path and publish it with a
    // no-replace rename only after the engine succeeds.
    if (path_exists(dest))
      throw Error(4, "extraction destination already exists: " + dest.string(), {{"reason", "destination_exists"}});
    auto staging = std::make_unique<QTemporaryDir>(
        qs((dest.parent_path() / ".kairna-extract-XXXXXX").string()));
    if (!staging->isValid()) {
      const char *reason = storage_full(dest.parent_path()) ? "destination_full" : "destination_unavailable";
      throw Error(9, "cannot create extraction staging directory beside " +
                         dest.string() + ": " + str(staging->errorString()), {{"reason", reason}});
    }
    fs::path extract_dest = staging->path().toStdString();
    auto args = extractionArguments(in.many("arg"));
    if (!args.empty() && backend != ImageBackend::DwarFS)
      throw Error(2, "DwarFS extraction options require a DwarFS image");
    Run r;
    auto paths = in.many("path");
    if (!paths.empty()) {
      std::sort(paths.begin(), paths.end());
      std::vector<std::string> selected;
      std::vector<std::string> requested;
      for (auto path : paths) {
        if (path.empty() || path.front() != '/' ||
            path.find('\0') != std::string::npos)
          throw Error(4, "selection must be an absolute image path");
        if (path.find("//") != std::string::npos)
          throw Error(4, "empty path components are not allowed");
        while (path.size() > 1 && path.back() == '/')
          path.pop_back();
        for (auto const &part : fs::path(path))
          if (part == "." || part == "..")
            throw Error(4, "dot path components are not allowed");
        requested.push_back(path);
        if (std::none_of(selected.begin(), selected.end(),
                         [&](auto const &root) {
                           return root == "/" || root == path ||
                                  path.starts_with(root + '/');
                         }))
          selected.push_back(std::move(path));
      }
      paths = std::move(selected);
      auto selected_args = requested;
      selected_args.insert(selected_args.begin(),
                           {image.string(), extract_dest.string()});
      r = engine("extract-selected", selected_args);
    } else if (args.empty())
      r = engine("extract", {image.string(), extract_dest.string()});
    else {
      args.insert(args.begin(),
                  {"-i", resolved_path(image), "-o", extract_dest.string()});
      r = engine("dwarfsextract", args);
    }
    try {
      require_success(r);
    } catch (Error &error) {
      if (!fs::is_regular_file(image, source_status))
        error.details["reason"] = "image_unavailable";
      else if (storage_full(dest.parent_path()))
        error.details["reason"] = "destination_full";
      throw;
    }
    cancellation_point();
    if (::syscall(SYS_renameat2, AT_FDCWD, extract_dest.c_str(), AT_FDCWD,
                  dest.c_str(), RENAME_NOREPLACE) != 0) {
      const int failure = errno;
      J details = J::object();
      if (failure == EEXIST) details["reason"] = "destination_exists";
      if (failure == ENOSPC || failure == EDQUOT) details["reason"] = "destination_full";
      throw Error(failure == EEXIST ? 4 : 9,
                  "cannot publish extraction directory " + dest.string() +
                      ": " + std::strerror(failure), details);
    }
    J details = {{"dest", in.positions[1]}, {"tool", r.payload}};
    if (!paths.empty())
      details["selected_paths"] = paths;
    return details;
  }
  if (in.command == "fsck") {
    std::vector<std::string> args{"--json", "--detail=7", "-i", image.string()};
    for (const auto &option : in.many("arg")) {
      if (option != "--check-integrity")
        throw Error(2, "unsupported fsck option: " + option);
      if (args.back() == option)
        throw Error(2, "duplicate fsck option: " + option);
      args.push_back(option);
    }
    auto r = backend != ImageBackend::DwarFS
        ? engine(backend == ImageBackend::Erofs ? "erofs-check" : "squash-check",
                 {image.string(), in.has("arg") ? "full" : "structure"})
        : engine("dwarfsck", args);
    require_success(r);
    if (!r.out.isEmpty())
      r.payload["json"] = J::parse(r.out.toStdString());
    return {{"tool", r.payload}};
  }
  if (in.command == "find") {
    std::vector<std::string> args{image.string(), in.get("name")};
    if (in.has("offset") || in.has("type")) {
      args.push_back(in.get("offset", "0"));
      args.push_back(in.get("type", "all"));
    }
    auto result = engine("find", args);
    require_success(result);
    auto matches = J::parse(result.out.toStdString());
    if (!matches.is_object() || !matches.contains("entries") || !matches["entries"].is_array() ||
        !matches.contains("truncated") || !matches["truncated"].is_boolean())
      throw Error(9, "invalid image search response");
    return matches;
  }
  if (in.command == "ls" && (in.has("path") || cram || iso || backend == ImageBackend::Erofs)) {
    const auto mode = in.has("entry-only") ? "entry" : in.has("children-only") ? "children" : "subtree";
    auto result = engine("ls", {image.string(), in.get("path", "/"), mode});
    require_success(result);
    auto entries = J::parse(result.out.toStdString());
    if (!entries.is_object() || !entries.contains("entries") || !entries["entries"].is_array())
      throw Error(9, "invalid image listing response");
    return entries;
  }
  auto tree = inspect(image);
  if (in.command == "usage")
    return usage_summary(tree);
  auto entries = listing(tree);
  if (in.command == "peek") {
    uint64_t files = 0, dirs = 0, bytes = 0;
    J sample = J::array();
    size_t count = 0;
    for (auto const &e : entries) {
      if (e["is_dir"] == true) {
        if (e["path"] != "/")
          ++dirs;
      } else {
        if (backend != ImageBackend::SquashFS || !e["size"].is_null()) ++files;
        if (e["size"].is_number_unsigned())
          bytes += e["size"].get<uint64_t>();
      }
      if (e["path"] != "/") {
        ++count;
        if (sample.size() < 200) {
          J v = e;
          v.erase("mode");
          if (v["size"].is_null())
            v.erase("size");
          sample.push_back(v);
        }
      }
    }
    tree.erase("root");
    addCapabilities(tree);
    return {{"format", tree},
            {"counts",
             {{"files", files}, {"directories", dirs}, {"total_size", bytes}}},
            {"sample", sample},
            {"sample_limit", 200},
            {"sample_truncated", count > 200}};
  }
  return {{"entries", entries}};
}
J build_command(Input const &in, Config const &cfg) {
  cancellation_point();
  fs::path source = in.positions[0];
  fs::path dest = output_path(in.get("output"));
  const auto mountRoot = runtime_mount_root();
  Lock lock(mountRoot.parent_path(), mountRoot.filename() / "locks" / (hash(dest.string()) + ".lock"));
  const bool preview = in.has("preview");
  bool overwrite =
      in.has("force") || in.has("overwrite-output") || in.has("yes");
  if (!preview && path_exists(dest) && !overwrite)
    throw Error(2, "output exists; pass --force or --overwrite-output");
  if (imageCapabilities(qs(dest.string())).format == ImageFormat::Optical)
    throw Error(2, "Disc image creation is not supported");
  if (imageCapabilities(qs(dest.string())).format == ImageFormat::CramFS)
    throw Error(2, "CramFS creation is not supported");
  const auto outputBackend = imageBackend(qs(dest.string()));
  if (outputBackend == ImageBackend::Unavailable) throw Error(2, "Unsupported output image format");
  const auto format = in.get("format", outputBackend == ImageBackend::Erofs ? "erofs" :
                                       outputBackend == ImageBackend::SquashFS ? "squashfs" : "dwarfs");
  const bool erofs = format == "erofs";
  const bool erofsManual = in.has("erofs-level") || in.has("erofs-cluster-kib");
  if (((!erofs || in.has("publish-preview")) && (erofsManual || in.has("erofs-profile"))) ||
      (in.has("erofs-profile") && (erofsManual || in.has("compression"))))
    throw Error(2, "Use either a profile or manual settings when creating EROFS images");
  if (erofs && (in.has("mkdwarfs-arg") || (in.has("publish-preview") && in.has("compression"))))
    throw Error(2, "Invalid EROFS creation options");
  const bool squash = format == "squashfs";
  if (in.has("squash-codec") && (!squash || in.has("compression")))
    throw Error(2, "Use --squash-codec only for SquashFS and without --compression");
  const bool manual = in.has("squash-codec") || in.has("squash-level") || in.has("squash-block-kib");
  if ((!squash && (manual || in.has("squash-profile"))) ||
      (in.has("squash-profile") && (manual || in.has("compression"))) ||
      (squash && in.has("publish-preview") && (manual || in.has("squash-profile") || in.has("compression"))))
    throw Error(2, "Use a SquashFS profile or manual settings only when creating a SquashFS image");
  if (!erofs && !squash && format != "dwarfs")
    throw Error(2, "expected --format dwarfs, squashfs or erofs");
  if (isBrowsableImage(qs(dest.string())) &&
      (squash != (outputBackend == ImageBackend::SquashFS) || erofs != (outputBackend == ImageBackend::Erofs)))
    throw Error(2, "Image format must match the output extension");
  auto verify = [&](fs::path const &path) {
    if (!squash && !erofs) return inspect(path);
    auto result = engine(erofs ? "erofs-status" : "squash-build-summary", {path.string()});
    require_success(result);
    return J::parse(result.out.toStdString());
  };
  if (in.has("publish-preview")) {
    const auto candidate = fs::absolute(in.get("publish-preview")).lexically_normal();
    const auto stage = checked_preview_stage(candidate.parent_path(), dest);
    PreviewLease lease(stage, LOCK_SH);
    if (lease.descriptor() < 0 || candidate != stage / preview_candidate)
      throw Error(4, "invalid preview candidate path");
    struct stat info {};
    if (::lstat(candidate.c_str(), &info) != 0 || !S_ISREG(info.st_mode) || info.st_uid != ::geteuid())
      throw Error(4, "preview candidate is missing or changed");
    const auto raw = in.get("expected-size");
    uint64_t expected = 0;
    const auto [end, error] = std::from_chars(raw.data(), raw.data() + raw.size(), expected);
    if (error != std::errc() || end != raw.data() + raw.size() || expected == 0)
      throw Error(2, "invalid expected preview size");
    if (fs::file_size(candidate) != expected)
      throw Error(4, "preview candidate size changed");
    std::cerr << J({{"event", "build_progress"}, {"phase", "verifying"}}).dump() << std::endl;
    const auto metadata = verify(candidate);
    if (!metadata.contains(erofs ? "file_count" : squash ? "types" : "root")) throw Error(9, "preview candidate could not be verified");
    cancellation_point();
    publish(candidate, dest, overwrite);
    return {{"output_image", dest.string()}, {"published_preview", true},
            {"image_bytes", expected}, {"output_verified", true}};
  }
  if (!fs::is_directory(source))
    throw Error(4, "source must be an existing directory");
  const std::string writer = engine_path();
  const std::string tool = erofs ? "build-erofs" : squash ? "build-squashfs" : "mkdwarfs";
  std::vector<std::string> args, actual;
  J argv = {writer, tool};
  if (erofs) {
    ErofsSettings settings;
    if (in.has("compression") || erofsManual) {
      if (!in.has("compression")) throw Error(2, "Specify --compression for manual EROFS settings");
      const QString method = qs(in.get("compression"));
      const auto level = in.get("erofs-level", std::to_string(ErofsSettings::defaultLevel(method)));
      settings = parseErofsProfile(method + ":" + qs(level) + ":" + qs(in.get("erofs-cluster-kib", "4")));
    } else {
      auto key = in.get("erofs-profile", cfg.value.at("erofs").value("default_profile", "fast"));
      if (key == "auto") key = compressionRecommendation(resolved_path(source)).at("profile").get<std::string>();
      settings = erofsPreset(qs(key));
      if (key.starts_with("saved:"))
        settings = parseErofsProfile(qs(cfg.value.value("erofs_profiles", J::object()).value(key.substr(6), "")));
    }
    if (!settings.valid()) throw Error(2, "Invalid EROFS profile or compression settings");
    const auto root = resolved_path(source);
    const auto relative = dest.lexically_relative(root);
    if (relative.empty() || *relative.begin() != "..")
      throw Error(2, "Save the EROFS image outside its source folder");
    actual = {root, dest.string(), str(settings.encode())};
  } else if (squash) {
    if (in.has("mkdwarfs-arg"))
      throw Error(2, "DwarFS profiles do not apply to SquashFS");
    const auto root = resolved_path(source);
    const auto relative = dest.lexically_relative(root);
    if (!relative.empty() && *relative.begin() != "..")
      throw Error(2, "save the SquashFS image outside its source folder");
    auto profile = in.get("squash-profile", manual || in.has("compression")
        ? std::string("balanced") : cfg.value.at("squashfs").value("default_profile", "balanced"));
    if (profile == "auto") profile = compressionRecommendation(root).at("profile").get<std::string>();
    auto settings = squashPreset(qs(profile));
    if (profile.starts_with("saved:"))
      settings = parseSquashProfile(qs(cfg.value.value("squash_profiles", J::object()).value(profile.substr(6), "")));
    if (!settings.valid()) throw Error(2, "Unknown SquashFS compression profile");
    if (manual || in.has("compression")) {
      settings.codec = qs(in.get("squash-codec", in.get("compression", "zstd")));
      settings.level = squashDefaultLevel(settings.codec);
      auto readNumber = [&](const char *key, int &value) {
        if (!in.has(key)) return;
        const auto raw = in.get(key);
        const auto end = raw.data() + raw.size();
        const auto parsed = std::from_chars(raw.data(), end, value);
        if (parsed.ec != std::errc() || parsed.ptr != end)
          throw Error(2, "Invalid number for --" + std::string(key));
      };
      readNumber("squash-level", settings.level);
      readNumber("squash-block-kib", settings.blockKiB);
      if (!settings.valid()) throw Error(2, "Unsupported SquashFS codec, level or block size");
    }
    actual = {root, dest.string(), str(settings.codec), std::to_string(settings.level),
              std::to_string(settings.blockKiB)};
  } else {
    args = cfg.value["mkdwarfs"]["args"].get<std::vector<std::string>>();
    auto extra = in.many("mkdwarfs-arg");
    if (in.has("compression"))
      extra.push_back("--compression=" + in.get("compression"));
    validate_profile(args, true);
    validate_profile(extra, true);
    args.insert(args.end(), extra.begin(), extra.end());
    actual = {"-i", resolved_path(source), "-o", dest.string()};
    actual.insert(actual.end(), args.begin(), args.end());
    if (overwrite)
      actual.push_back("--force");
  }
  for (auto const &a : actual)
    argv.push_back(a);
  J details = {
      {"tool",
       {{"name", tool}, {"found", true}, {"path", writer}}},
      {"source_dir", source.string()},
      {"output_image", dest.string()},
      {"argv", argv},
      {"working_dir", nullptr},
      {"stdout", ""},
      {"stderr", ""},
      {"status_code", 0},
      {"dry_run", in.has("dry-run")},
      {"output_verified", false}};
  if (in.has("dry-run"))
    return details;
  // Build beside the destination and publish only a verified, readable image.
  // A failed writer cannot destroy an earlier image, even with --force.
  const auto started = std::chrono::steady_clock::now();
  std::cerr << J({{"event", "build_progress"}, {"phase", "preparing"}}).dump()
            << std::endl;
  fs::path stage;
  std::optional<PreviewLease> previewLease;
  if (in.has("preview-stage")) {
    stage = checked_preview_stage(in.get("preview-stage"), dest);
    previewLease.emplace(stage, LOCK_SH);
    if (previewLease->descriptor() < 0)
      throw Error(4, "preview staging directory has no active lease");
    reclaim_abandoned_previews(dest.parent_path(), stage);
  }
  Temp temp(stage.empty() ? dest.parent_path() : stage, dest);
  if (squash || erofs) {
    actual[1] = temp.path.string();
  } else {
    actual[3] = temp.path.string();

    // List mode only visits explicitly selected entries. It cannot be combined
    // with filters, even when the output and preview staging are below the source.
    const bool explicit_inputs = std::any_of(args.begin(), args.end(), [](auto const &arg) {
      return arg == "--input-list" || arg.starts_with("--input-list=");
    });
    if (!explicit_inputs) {
      const fs::path input_root(actual[1]);
      auto exclude = [&](fs::path const &path, bool directory) {
        const auto relative = path.lexically_relative(input_root);
        if (relative.empty() || relative == "." || *relative.begin() == "..")
          return;
        // Anchor the literal path and put it before any profile filters. DwarFS
        // uses the first matching rule and appends '/' to directory names.
        std::string rule = "--filter=- /";
        for (char c : relative.generic_string()) {
          if (std::string_view(R"(*?[]{}\)").contains(c))
            rule += '\\';
          rule += c;
        }
        if (directory)
          rule += '/';
        actual.insert(actual.begin() + 4, std::move(rule));
      };
      exclude(dest, false);
      if (stage.empty())
        exclude(temp.path, false);
      else
        exclude(stage, true);
    }
    std::erase(actual, "--force");
    std::erase(actual, "-f");
    actual.push_back("--force");
  }
  auto r = engine(tool, actual);
  details["argv"] = r.payload["argv"];
  details["stdout"] = r.payload.value("stdout", "");
  details["stderr"] = r.payload.value("stderr", "");
  details["status_code"] = r.code;
  if (r.code || !fs::is_regular_file(temp.path) ||
      fs::file_size(temp.path) == 0) {
    details["output_verified"] = false;
    throw Error(9, "image build failed", details);
  }
  std::cerr << J({{"event", "build_progress"}, {"phase", "verifying"}}).dump()
            << std::endl;
  cancellation_point();
  const auto metadata = verify(temp.path);
  uint64_t files = 0, original = 0;
  std::map<std::string, std::pair<uint64_t, uint64_t>> byType;
  std::function<void(J const &)> count = [&](J const &entry) {
    if (entry.value("type", "") == "file") {
      ++files;
      const auto bytes = entry.value("size", uint64_t(0));
      original += bytes;
      auto extension = fs::path(entry.value("name", "")).extension().string();
      if (extension.empty() || extension.size() > 16) extension = "(no extension)";
      else for (auto &character : extension)
        character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
      auto &type = byType[extension];
      ++type.first;
      type.second += bytes;
    }
    if (entry.contains("inodes"))
      for (auto const &child : entry["inodes"])
        count(child);
  };
  if (erofs) {
    files = metadata.at("file_count");
    original = metadata.at("original_filesystem_size");
  } else if (squash) {
    metadata.at("types").get_to(byType);
    for (const auto &[name, totals] : byType) {
      files += totals.first;
      original += totals.second;
    }
  } else {
    count(metadata.at("root"));
  }
  std::vector<std::pair<std::string, std::pair<uint64_t, uint64_t>>> types(byType.begin(), byType.end());
  std::sort(types.begin(), types.end(), [](auto const &left, auto const &right) {
    return left.second.second > right.second.second;
  });
  J breakdown = J::array();
  uint64_t remainingFiles = 0, remainingBytes = 0;
  for (size_t index = 0; index < types.size(); ++index) {
    auto const &[name, totals] = types[index];
    if (index < 5) breakdown.push_back({{"type", name}, {"files", totals.first}, {"original_bytes", totals.second}});
    else { remainingFiles += totals.first; remainingBytes += totals.second; }
  }
  if (remainingFiles) breakdown.push_back({{"type", "Other types"}, {"files", remainingFiles}, {"original_bytes", remainingBytes}});
  details["summary"] = {
      {"files", files},
      {"original_bytes", original},
      {"image_bytes", fs::file_size(temp.path)},
      {"preview", preview},
      {"source_types", breakdown},
      {"elapsed_ms", std::chrono::duration_cast<std::chrono::milliseconds>(
                         std::chrono::steady_clock::now() - started)
                         .count()}};
  if (!preview) {
    publish(temp.path, dest, overwrite);
    details["output_verified"] = true;
  }
  else {
    details["output_verified"] = false;
    details["preview_verified"] = true;
    if (!stage.empty()) {
      const auto candidate = stage / preview_candidate;
      if (::rename(temp.path.c_str(), candidate.c_str()) != 0)
        throw Error(9, "could not retain measured preview: " + std::string(std::strerror(errno)));
      details["preview_candidate"] = candidate.string();
    }
  }
  return details;
}
J checksum_command(Input const &in, Config const &) {
  auto image = in.positions[0], algo = in.get("algo");
  if (in.command == "checksum export") {
    std::vector<std::string> args{"-i", image, "--checksum=" + algo};
    std::optional<Temp> tmp;
    std::optional<fs::path> output;
    if (in.has("output")) {
      fs::path dest = output_path(in.get("output"));
      std::error_code ec;
      if (dest == fs::path(resolved_path(image)) ||
          fs::equivalent(dest, image, ec))
        throw Error(2, "checksum output must not replace the image");
      tmp.emplace(dest.parent_path());
      output = tmp->path;
    }
    const auto backend = imageBackend(qs(image));
    if (backend == ImageBackend::Unavailable) throw Error(2, "Unsupported image format");
    if (backend != ImageBackend::DwarFS && !imageCapabilities(qs(image)).checksumAlgorithms.contains(qs(algo)))
      throw Error(2, "This format supports sha256, sha512 and sha512-256 checksum export");
    auto r = backend == ImageBackend::DwarFS
        ? engine("dwarfsck", args, output)
        : engine(backend == ImageBackend::Erofs ? "erofs-checksums" : "squash-checksums", {image, algo}, output);
    require_success(r);
    if (!output && r.payload.value("stdout_truncated", false))
      throw Error(2, "Checksum list too large for inline output. Use --output.");
    J result = {{"tool", r.payload}};
    if (tmp) {
      publish(tmp->path, output_path(in.get("output")), true);
      result["output"] = in.get("output");
    }
    return result;
  }
  static const std::map<std::string, std::string> verifiers{
      {"md5", "md5sum"},       {"sha1", "sha1sum"},     {"sha224", "sha224sum"},
      {"sha256", "sha256sum"}, {"sha384", "sha384sum"}, {"sha512", "sha512sum"},
      {"blake2b", "b2sum"}};
  if (!verifiers.contains(algo))
    throw Error(2, "unsupported checksum verification algorithm: " + algo);
  // Ubuntu 26.04's default uutils verifier rejects GNU escaped filenames.
  // Prefer its packaged GNU companion when installed alongside the default.
  auto tool = "gnu" + verifiers.at(algo);
  auto program = str(QStandardPaths::findExecutable(qs(tool), {QStringLiteral("/usr/bin")}));
  if (program.empty()) {
    tool = verifiers.at(algo);
    program = str(QStandardPaths::findExecutable(qs(tool)));
  }
  if (program.empty())
    throw Error(3, "checksum verifier unavailable: " + verifiers.at(algo));
  fs::path input = resolved_path(in.get("input"));
  if (!fs::is_regular_file(input))
    throw Error(4, "checksum input does not exist");
  auto cwd = in.has("dir") ? fs::path(resolved_path(in.get("dir")))
                           : input.parent_path();
  auto r = execute(program, {"--check", "--strict", input.string()}, {}, cwd);
  r.payload["tool"] = tool;
  J details = {{"tool", r.payload}, {"verified", r.code == 0}};
  if (r.code)
    throw Error(9, "checksum verification failed", details);
  return details;
}
} // namespace ctl
