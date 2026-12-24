// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
#pragma once
#include "imageidentity.h"
#include "imagereader.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <dwarfs/reader/filesystem_v2.h>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <sys/stat.h>

namespace comparison {
using Filesystem = dwarfs::reader::filesystem_v2;
using Inode = dwarfs::reader::inode_view;
using Json = nlohmann::json;

using image::identity;
using image::Identity;

inline bool sameBytes(image::IndexedReader const &left, image::IndexedReader const &right,
                      std::string const &path, uint64_t size) {
  auto a = left.open(path, size);
  auto b = right.open(path, size);
  if (!a || !b || a->size() != size || b->size() != size)
    throw std::runtime_error("invalid comparison member");
  std::array<char, 128 * 1024> x, y;
  for (uint64_t offset = 0; offset < size;) {
    auto count = std::min<uint64_t>(size - offset, x.size());
    auto fill = [&](image::Member const &file, char *buffer) {
      for (size_t done = 0; done < count;) {
        auto n = file.read(offset + done, std::span(buffer + done, count - done));
        if (!n || n > count - done) throw std::runtime_error("incomplete comparison read");
        done += n;
      }
    };
    fill(*a, x.data());
    fill(*b, y.data());
    if (!std::equal(x.begin(), x.begin() + count, y.begin())) return false;
    offset += count;
  }
  return true;
}

// Keep only stored metadata and comparison outcomes across page requests.
class Index {
  bool verify;
  struct Match {
    std::array<std::optional<image::Entry>, 2> sides;
    std::optional<bool> equal;
  };
  std::map<std::string, Match> paths;

public:
  Index(image::IndexedReader const &left, image::IndexedReader const &right, bool content)
      : verify(content) {
    size_t pathBytes = 0;
    auto index = [&](image::IndexedReader const &fs, size_t side) {
      fs.walk([&](std::string path, image::Entry item) {
        if (path.empty() || path == "/")
          return;
        if (path.front() != '/')
          path.insert(0, 1, '/');
        if (path.size() > 65536 || path.find('\0') != std::string::npos)
          throw std::runtime_error("unsupported comparison path");
        (void)Json(path).dump(); // Reject non-UTF-8 even outside the result page.
        auto [it, inserted] = paths.try_emplace(path);
        if (inserted)
          pathBytes += path.size();
        pathBytes += item.target.size();
        if (paths.size() > 1000000 || pathBytes > 128 * 1024 * 1024)
          throw std::runtime_error("comparison index limit exceeded");
        auto &slot = it->second.sides[side];
        if (slot)
          throw std::runtime_error("duplicate image path");
        slot = std::move(item);
        auto const &a = it->second.sides[0];
        if (verify && side == 1 && a && S_ISREG(a->mode) && S_ISREG(slot->mode) && a->size == slot->size)
          it->second.equal = sameBytes(left, right, path, a->size);
      }, verify && side == 1);
    };
    index(left, 0);
    index(right, 1);
  }

  Json page(size_t skip, std::string_view filter) const {
    size_t added = 0, removed = 0, changed = 0, unverified = 0, verified = 0,
           bytes = 0;
    Json rows = Json::array();
    bool truncated = false;
    for (auto const &[path, pair] : paths) {
      auto const &[a, b] = pair.sides;
      Json reasons = Json::array();
      if (!a)
        ++added;
      else if (!b)
        ++removed;
      else {
        if ((a->mode & S_IFMT) != (b->mode & S_IFMT))
          reasons.push_back("type");
        else if (S_ISREG(a->mode)) {
          if (a->size != b->size)
            reasons.push_back("size");
          else if (!verify)
            ++unverified;
          else if (!pair.equal.value())
            reasons.push_back("content");
          else
            ++verified;
        } else if (S_ISLNK(a->mode) && a->target != b->target)
          reasons.push_back("target");
        else if ((S_ISBLK(a->mode) || S_ISCHR(a->mode)) &&
                 a->device != b->device)
          reasons.push_back("device");
        if ((a->mode & 07777) != (b->mode & 07777))
          reasons.push_back("permissions");
        if (a->uid != b->uid || a->gid != b->gid)
          reasons.push_back("ownership");
        if (a->seconds != b->seconds || a->nanos != b->nanos)
          reasons.push_back("mtime");
        if (reasons.empty())
          continue;
        ++changed;
      }
      const char *change = !a ? "added" : !b ? "removed" : "changed";
      if (filter != "all" && filter != change)
        continue;
      if (skip) {
        --skip;
        continue;
      }
      if (truncated)
        continue;
      auto kind = [](auto const &inode) {
        if (!inode)
          return "missing";
        if (S_ISREG(inode->mode))
          return "file";
        if (S_ISDIR(inode->mode))
          return "directory";
        if (S_ISLNK(inode->mode))
          return "link";
        return "special";
      };
      Json row = {{"path", path},
                  {"left", kind(a)},
                  {"right", kind(b)},
                  {"change", change},
                  {"reasons", reasons}};
      bytes += row.dump().size() + 1;
      if (rows.size() >= 500 || bytes > 2 * 1024 * 1024)
        truncated = true;
      else
        rows.push_back(std::move(row));
    }
    return {{"mode", verify ? "content" : "quick"},
            {"added", added},
            {"removed", removed},
            {"changed", changed},
            {"matching_entries", paths.size() - added - removed - changed},
            {"unverified_files", unverified},
            {"equal_content_files", verified},
            {"entries", std::move(rows)},
            {"truncated", truncated}};
  }
};

} // namespace comparison
