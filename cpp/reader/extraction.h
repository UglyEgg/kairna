// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "imagereader.h"
#include <array>
#include <algorithm>
#include <filesystem>
#include <map>
#include <set>
#include <optional>
#include <utility>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace image::extraction {
struct Entry {
  uint32_t mode;
  timespec modified;
  std::optional<uint64_t> hardLink;
  std::string target;
};

[[noreturn]] inline void failWrite(char const *what) {
  throw std::system_error(errno, std::generic_category(), what);
}

struct Descriptor {
  int fd;
  explicit Descriptor(int value) : fd(value) {
    if (fd < 0) failWrite("Cannot open extraction destination");
  }
  Descriptor(Descriptor const &) = delete;
  Descriptor &operator=(Descriptor const &) = delete;
  ~Descriptor() { if (fd >= 0) ::close(fd); }
};

inline bool localLink(std::string const &target) {
  const std::filesystem::path link(target);
  return !target.empty() && !link.is_absolute() && !target.contains('\0') &&
         std::find(link.begin(), link.end(), "..") == link.end();
}

enum class LinkPolicy { Local, Package };

// Application packages can link across sibling directories. Only leading
// parent steps can be checked against the known, no-follow output directory.
// Reject parent steps after any named component (it could itself be a link).
inline bool allowedLink(std::string const &target, std::filesystem::path parent, LinkPolicy policy) {
  if (localLink(target)) return true;
  if (policy != LinkPolicy::Package || target.empty() || target.front() == '/' ||
      target.contains('\0')) return false;
  bool descended = false;
  for (auto const &part : std::filesystem::path(target)) {
    if (part == "..") {
      if (descended || parent.empty()) return false;
      parent = parent.parent_path();
    } else if (part != ".") {
      descended = true;
    }
  }
  return descended;
}

// The CLI owns an empty, private staging directory. Walk every output
// component relative to its descriptor, never through an extracted link.
template<class Lookup, class Children>
void extract(Reader const &reader, char const *destination, std::span<char *> requested,
             Lookup lookup, Children children, LinkPolicy linkPolicy = LinkPolicy::Local) {
  constexpr int flags = O_DIRECTORY | O_RDONLY | O_NOFOLLOW | O_CLOEXEC;
  Descriptor root(::open(destination, flags));
  if (!std::filesystem::is_empty(destination))
    throw std::invalid_argument("Expected an empty extraction directory");

  std::set<std::string> selected;
  if (requested.empty()) selected.insert("/");
  for (auto arg : requested) {
    std::string path(arg);
    if (!lookup(path)) throw std::invalid_argument("Selected item not found: " + path);
    selected.insert(path);
  }
  // Apply directory times after their children have been created. Only
  // keep link targets from this extraction, never from the source tree.
  struct Task { std::string path; bool finish; };
  std::vector<Task> pending;
  std::map<uint64_t, std::string> links;
  size_t linkBytes = 0;
  size_t queued = 0;
  auto enqueue = [&](std::string path, bool finish = false) {
    queued += path.size();
    if (queued > (16U << 20) || pending.size() >= 131072)
      throw std::length_error("image extraction queue too large");
    pending.push_back({std::move(path), finish});
  };
  for (auto const &path : selected) {
    auto parent = std::filesystem::path(path).parent_path();
    while (parent != "/" && !selected.contains(parent.string()))
      parent = parent.parent_path();
    if (path == "/" || !selected.contains(parent.string())) enqueue(path);
  }

  std::array<char, 128 * 1024> buffer;
  while (!pending.empty()) {
    auto [path, finish] = std::move(pending.back());
    pending.pop_back();
    queued -= path.size();
    auto inode = lookup(path);
    if (!inode) throw std::runtime_error("image entry disappeared");
    const auto mode = inode->mode;
    const auto relative = std::filesystem::path(path).relative_path();
    Descriptor parent(::dup(root.fd));
    for (auto const &part : relative.parent_path()) {
      if (::mkdirat(parent.fd, part.c_str(), 0700) && errno != EEXIST)
        failWrite("Cannot create output directory");
      Descriptor next(::openat(parent.fd, part.c_str(), flags));
      std::swap(parent.fd, next.fd);
    }
    auto name = relative.filename().string();
    const timespec times[] = {{0, UTIME_OMIT}, inode->modified};
    if (finish) {
      Descriptor dir(path == "/" ? ::dup(root.fd) : ::openat(parent.fd, name.c_str(), flags));
      if (::futimens(dir.fd, times)) failWrite("Cannot restore directory time");
      continue;
    }
    if (S_ISDIR(mode)) {
      enqueue(path, true);
      if (path != "/" && ::mkdirat(parent.fd, name.c_str(), 0700))
        failWrite("Cannot create output directory");
      children(path, enqueue);
    } else if (S_ISREG(mode)) {
      if (inode->hardLink) {
        auto [it, first] = links.try_emplace(*inode->hardLink, path);
        if (!first) {
          const auto previous = std::filesystem::path(it->second).relative_path();
          Descriptor source(::dup(root.fd));
          for (const auto &part : previous.parent_path()) {
            Descriptor next(::openat(source.fd, part.c_str(), flags));
            std::swap(source.fd, next.fd);
          }
          if (::linkat(source.fd, previous.filename().c_str(), parent.fd, name.c_str(), 0))
            failWrite("Cannot restore hard link");
          continue;
        }
        linkBytes += path.size();
        if (links.size() > 131072 || linkBytes > (16U << 20))
          throw std::length_error("image hard-link table too large");
      }
      auto input = reader.open(path, UINT64_MAX);
      if (!input) throw std::runtime_error("Cannot open image member");
      Descriptor out(::openat(parent.fd, name.c_str(),
          O_CREAT | O_EXCL | O_WRONLY | O_NOFOLLOW | O_CLOEXEC, 0600));
      for (uint64_t offset = 0; offset < input->size();) {
        const size_t count = input->read(offset, buffer);
        if (!count) throw std::runtime_error("Unexpected end of image file");
        size_t done = 0;
        while (done < count) {
          auto n = ::write(out.fd, buffer.data() + done, count - done);
          if (n < 0 && errno == EINTR) continue;
          if (n < 0) failWrite("Cannot write image file");
          if (!n) throw std::runtime_error("Short output write");
          done += static_cast<size_t>(n);
        }
        offset += count;
      }
      if (::futimens(out.fd, times)) failWrite("Cannot restore file time");
      if (::fchmod(out.fd, 0600 | (mode & 0100))) failWrite("Cannot apply file mode");
      if (::close(std::exchange(out.fd, -1))) failWrite("Cannot finish output file");
    } else if (S_ISLNK(mode)) {
      const auto &target = inode->target;
      if (!allowedLink(target, relative.parent_path(), linkPolicy))
        throw std::runtime_error("Cannot extract an unsafe symbolic link: " + path);
      if (::symlinkat(target.c_str(), parent.fd, name.c_str())) failWrite("Cannot create link");
      if (::utimensat(parent.fd, name.c_str(), times, AT_SYMLINK_NOFOLLOW))
        failWrite("Cannot restore symbolic link time");
    } else {
      throw std::runtime_error("Cannot extract special file: " + path);
    }
  }
}

} // namespace image::extraction
