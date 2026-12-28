// SPDX-License-Identifier: GPL-3.0-or-later
#include "core.h"
#include "compressionsample.h"
#include <algorithm>
#include <QScopeGuard>
#include <QUuid>
#include <set>
namespace ctl {
static uint64_t number(J const &p, char const *key) {
  return p[key].get<uint64_t>();
}
static J inspectSource(fs::path const &root, CompressionSample *sample = nullptr) {
  std::error_code root_error;
  auto st = fs::symlink_status(root, root_error);
  if (root_error || !fs::is_directory(st) || fs::is_symlink(st))
    throw Error(4, "source must be a directory, not a symlink");
  J p = {{"files", 0u},
         {"directories", 0u},
         {"total_bytes", 0u},
         {"sampled_files", 0u},
         {"sampled_bytes", 0u},
         {"precompressed_sample_bytes", 0u},
         {"skipped_symlinks", 0u},
         {"skipped_special", 0u},
         {"unreadable", 0u},
         {"truncated", false}};
  auto add = [&](char const *key, uint64_t n = 1) {
    auto old = number(p, key);
    p[key] = UINT64_MAX - old < n ? UINT64_MAX : old + n;
  };
  const std::set<std::string> compressed{
      "zip",    "gz",   "xz",   "zst", "7z",   "rar",  "bz2",
      "dwarfs", "jpg",  "jpeg", "png", "webp", "avif", "mp3",
      "ogg",    "flac", "mp4",  "mkv", "webm", "pdf"};
  size_t budget = 20000;
  std::function<void(fs::path const &, size_t)> walk = [&](auto const &dir,
                                                           size_t depth) {
    if (depth > 32) {
      p["truncated"] = true;
      return;
    }
    std::error_code ec;
    fs::directory_iterator it(dir, ec), end;
    if (ec) {
      if (!depth)
        throw Error(4, "cannot read source directory");
      add("unreadable");
      return;
    }
    std::vector<fs::path> paths;
    for (; it != end; it.increment(ec)) {
      cancellation_point();
      if (!budget) {
        p["truncated"] = true;
        return;
      }
      --budget;
      paths.push_back(it->path());
    }
    if (ec) {
      add("unreadable");
      return;
    }
    std::sort(paths.begin(), paths.end());
    for (auto const &path : paths) {
      cancellation_point();
      auto type = fs::symlink_status(path, ec);
      if (ec) {
        add("unreadable");
        continue;
      }
      if (fs::is_symlink(type))
        add("skipped_symlinks");
      else if (fs::is_directory(type)) {
        add("directories");
        walk(path, depth + 1);
      } else if (fs::is_regular_file(type)) {
        auto size = fs::file_size(path, ec);
        if (ec) {
          add("unreadable");
          continue;
        }
        if (sample && size)
          sample->include(path.lexically_relative(root), size);
        add("files");
        add("total_bytes", size);
        if (number(p, "sampled_files") < 512) {
          add("sampled_files");
          add("sampled_bytes", size);
          auto ext = path.extension().string();
          if (!ext.empty())
            ext.erase(0, 1);
          std::transform(ext.begin(), ext.end(), ext.begin(),
                         [](unsigned char c) { return std::tolower(c); });
          if (compressed.contains(ext))
            add("precompressed_sample_bytes", size);
        }
      } else
        add("skipped_special");
    }
  };
  walk(root, 0);
  return p;
}

J compressionRecommendation(fs::path const &root) {
  auto p = inspectSource(root);
  const auto bytes = number(p, "sampled_bytes");
  const bool partial = p.at("truncated").get<bool>() || number(p, "unreadable");
  const bool compressed = !partial && bytes &&
      number(p, "precompressed_sample_bytes") >= 0.7L * bytes;
  return {{"profile", compressed ? "fast" : "balanced"}, {"partial", partial},
          {"sampled_files", number(p, "sampled_files")}};
}

J estimate(Input const &in) {
  fs::path root = in.positions[0];
  while (root.has_relative_path() && root.filename().empty())
    root = root.parent_path();
  CompressionSample sample(root);
  auto profile = inspectSource(root, &sample);
  auto result = sample.measure(in.command == "squashfs estimate");
  result["schema"] = "kairna.sample.v1";
  result["partial"] = profile.at("truncated").get<bool>() ||
                      number(profile, "unreadable") || number(profile, "skipped_special") ||
                      number(profile, "skipped_symlinks") || sample.limited();
  return result;
}

// A hit means the freshly computed result is identical. Never deserialize
// cache data or trust a separate path-based size check.
static bool cache_matches(int dir, const std::string &name, const std::string &expected) {
  const int fd = ::openat(dir, name.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW);
  if (fd < 0) {
    if (errno == ENOENT) return false;
    throw Error(9, "cannot open recommendation cache");
  }
  const auto closeFile = qScopeGuard([fd] { ::close(fd); });
  struct stat info {};
  if (::fstat(fd, &info) || !S_ISREG(info.st_mode) || info.st_uid != ::geteuid() ||
      info.st_nlink != 1 || (info.st_mode & 0022))
    throw Error(9, "invalid recommendation cache file");
  if (info.st_size != static_cast<off_t>(expected.size())) return false;
  std::string bytes(expected.size() + 1, 0);
  const auto count = ::read(fd, bytes.data(), bytes.size());
  return count == info.st_size && bytes.compare(0, expected.size(), expected) == 0;
}

static bool update_cache(const fs::path &root, const J &result) {
  const auto bytes = result.dump();
  if (bytes.size() >= 65536) return false;
  UserDirectory dir(user_directory(QStandardPaths::GenericCacheLocation));
  dir.enter("kairna");
  dir.enter("recommend");
  const auto name = hash(resolved_path(root)) + ".json";
  if (cache_matches(dir.fd(), name, bytes)) return true;

  const auto temp = "." + QUuid::createUuid().toString(QUuid::Id128).toStdString();
  const int fd = ::openat(dir.fd(), temp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
  if (fd < 0) throw Error(9, "cannot create recommendation cache");
  const auto written = ::write(fd, bytes.data(), bytes.size());
  if (::close(fd) || written != static_cast<ssize_t>(bytes.size()) ||
      ::renameat(dir.fd(), temp.c_str(), dir.fd(), name.c_str())) {
    ::unlinkat(dir.fd(), temp.c_str(), 0);
    throw Error(9, "cannot replace recommendation cache");
  }
  return false;
}

J recommend(Input const &in) {
  auto goal = in.get("goal", "balanced"), cache = in.get("cache", "on");
  if (goal != "smallest" && goal != "balanced" && goal != "fastest-browse" &&
      goal != "fast-build")
    throw Error(2, "unknown recommendation goal");
  if (cache != "on" && cache != "off")
    throw Error(2, "cache must be on or off");
  fs::path root = in.positions[0];
  J p = inspectSource(root);
  int level, bits;
  std::string compression, reason;
  if (goal == "smallest") {
    level = 9;
    bits = 24;
    compression = "zstd:level=19";
    reason = "Prioritize compression ratio; building and random reads may cost "
             "more.";
  } else if (goal == "fastest-browse") {
    level = 3;
    bits = 18;
    compression = "lz4";
    reason = "Use fast decompression and smaller blocks for random reads; "
             "images may be larger.";
  } else if (goal == "fast-build") {
    level = 1;
    bits = 20;
    compression = "zstd:level=1";
    reason = "Use a low-cost preset and compressor to reduce build work.";
  } else {
    level = 7;
    bits = 22;
    compression = "zstd:level=6";
    reason = "Balance image size, build cost and browsing latency.";
  }
  J reasons = J::array({reason});
  if (goal == "balanced" && number(p, "files") &&
      number(p, "total_bytes") / number(p, "files") < 16384) {
    bits = 20;
    reasons.push_back("Observed files average less than 16 KiB; use smaller "
                      "blocks for browsing.");
  }
  if (goal == "balanced" && number(p, "sampled_bytes") &&
      static_cast<long double>(number(p, "precompressed_sample_bytes")) /
              number(p, "sampled_bytes") >=
          0.7L) {
    compression = "zstd:level=1";
    reasons.push_back("At least 70% of sampled bytes have commonly compressed "
                      "extensions; avoid expensive recompression.");
  }
  J notes = J::array({"Recommendations use file metadata and extensions; no "
                      "compression benchmark was run."});
  J warnings = J::array();
  if (p["truncated"] == true)
    warnings.push_back("Scan limit reached; counts and recommendations cover "
                       "only the inspected portion.");
  if (number(p, "unreadable"))
    warnings.push_back("Some entries could not be inspected.");
  if (number(p, "skipped_symlinks"))
    notes.push_back(
        "Symbolic links were skipped; their targets were not inspected.");
  if (number(p, "skipped_special"))
    notes.push_back("Special files were skipped.");
  if (!number(p, "files"))
    notes.push_back(
        "No regular files were observed; using the selected goal's defaults.");
  if (number(p, "files") > number(p, "sampled_files"))
    notes.push_back("Extension sampling used the first 512 regular files in "
                       "sorted depth-first order.");
  auto confidence = p["truncated"] == true || number(p, "unreadable") ||
                            number(p, "files") < 10 ||
                            number(p, "files") > number(p, "sampled_files")
                        ? "low"
                        : "medium";
  std::vector<std::string> flags{"--compress-level=" + std::to_string(level),
                                 "--compression=" + compression,
                                 "--block-size-bits=" + std::to_string(bits)};
  validate_profile(flags);
  J rec = {{"flags_only", flags},
           {"reasons", reasons},
           {"notes", notes},
           {"warnings", warnings},
           {"confidence", confidence}};
  J result = {{"schema", "kairna.recommend.v1"},
              {"goal", goal},
              {"profile", p},
              {"recommendation", rec},
              {"cache_hit", false}};
  if (cache == "off")
    return result;
  try {
    const bool hit = update_cache(root, result);
    result["cache_hit"] = hit;
  } catch (std::exception const &) {
    result["recommendation"]["notes"].push_back(
        "Recommendation cache is unavailable; result is still usable.");
  }
  return result;
}
} // namespace ctl
