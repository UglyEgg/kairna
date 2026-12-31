// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
#pragma once
#include "readonlymount.h"
#include "extraction.h"
#include <cstring>
#include <map>
#include <unistd.h>

namespace image::mounting {
// Adapts an immutable, path-indexed reader to the single-threaded FUSE loop.
// The reader supplies open() and resolves link text using its own storage.
template<class Node> class IndexedMount {
protected:
  std::map<std::string, Node> nodes;
  uint64_t imageBytes = 0;
  virtual std::string linkText(const Node &node) const = 0;

public:
  int attributes(const char *path, struct stat *st) const {
    auto it = nodes.find(path);
    if (it == nodes.end()) return -ENOENT;
    const auto &n = it->second;
    *st = {};
    st->st_uid = getuid();
    st->st_gid = getgid();
    st->st_ino = n.ordinal;
    st->st_nlink = n.links;
    if (S_ISDIR(n.mode)) {
      st->st_mode = S_IFDIR | 0555;
    } else if (S_ISREG(n.mode)) {
      st->st_mode = S_IFREG | 0444;
      st->st_size = n.size;
      st->st_blocks = (uint64_t(n.size) + 511) / 512;
    } else if (S_ISLNK(n.mode)) {
      st->st_mode = S_IFLNK | 0777;
      st->st_size = linkText(n).size();
    } else {
      st->st_mode = S_IFREG; // Never expose devices, sockets or FIFOs.
    }
    return 0;
  }

  int linkTarget(const char *path, char *buf, size_t size) const {
    auto it = nodes.find(path);
    if (it == nodes.end()) return -ENOENT;
    if (!S_ISLNK(it->second.mode)) return -EINVAL;
    auto target = linkText(it->second);
    if (!extraction::localLink(target)) return -EACCES;
    if (target.size() >= size) return -ENAMETOOLONG;
    std::memcpy(buf, target.c_str(), target.size() + 1);
    return 0;
  }

  int directory(const char *path, Names &names) const {
    auto it = nodes.find(path);
    if (it == nodes.end()) return -ENOENT;
    if (!S_ISDIR(it->second.mode)) return -ENOTDIR;
    names = {".", ".."};
    for (const auto &child : it->second.children)
      names.push_back(child.substr(child.rfind('/') + 1));
    return 0;
  }

  int statistics(struct statvfs *st) const {
    *st = {};
    st->f_bsize = st->f_frsize = 4096;
    st->f_blocks = (imageBytes + 4095) / 4096;
    st->f_files = nodes.size();
    st->f_namemax = 255;
    st->f_flag = ST_RDONLY | ST_NOSUID;
    return 0;
  }
};
} // namespace image::mounting
