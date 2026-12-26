// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "imagereader.h"
#include "imageidentity.h"
#include <fuse.h>
#include <array>
#include <climits>
#include <filesystem>
#include <vector>

namespace image::mounting {
// Each mounted reader owns its single-threaded FUSE loop.
template<class ReaderType> ReaderType &mountedReader() {
  return *static_cast<ReaderType *>(fuse_get_context()->private_data);
}

template<class F> int request(F fn) noexcept {
  try { return fn(); }
  catch (std::bad_alloc const &) { return -ENOMEM; }
  catch (std::invalid_argument const &) { return -EINVAL; }
  catch (...) { return -EIO; }
}

using Names = std::vector<std::string>;

template<class ReaderType> fuse_operations mountOperations() {
  fuse_operations ops{};
  ops.init = [](fuse_conn_info *, fuse_config *config) {
    // Preserve image inode numbers across distinct paths to the same file.
    config->use_ino = 1;
    return fuse_get_context()->private_data;
  };
  ops.getattr = [](const char *path, struct stat *st, fuse_file_info *) {
    return request([&] { return mountedReader<ReaderType>().attributes(path, st); });
  };
  ops.statfs = [](const char *, struct statvfs *st) {
    return request([&] { return mountedReader<ReaderType>().statistics(st); });
  };
  ops.readlink = [](const char *path, char *buf, size_t size) {
    return request([&] { return mountedReader<ReaderType>().linkTarget(path, buf, size); });
  };
  ops.opendir = [](const char *path, fuse_file_info *fi) {
    return request([&] {
      auto names = std::make_unique<Names>();
      int rc = mountedReader<ReaderType>().directory(path, *names);
      if (!rc) fi->fh = reinterpret_cast<uintptr_t>(names.release());
      return rc;
    });
  };
  ops.readdir = [](const char *, void *buf, fuse_fill_dir_t fill, off_t offset,
                   fuse_file_info *fi, fuse_readdir_flags) {
    if (offset < 0) return -EINVAL;
    auto const &names = *reinterpret_cast<Names *>(fi->fh);
    for (size_t i = offset; i < names.size(); ++i)
      if (fill(buf, names[i].c_str(), nullptr, i + 1, fuse_fill_dir_flags{})) break;
    return 0;
  };
  ops.releasedir = [](const char *, fuse_file_info *fi) {
    delete reinterpret_cast<Names *>(fi->fh);
    return 0;
  };
  ops.open = [](const char *path, fuse_file_info *fi) {
    return request([&] {
      if ((fi->flags & O_ACCMODE) != O_RDONLY || (fi->flags & O_TRUNC)) return -EROFS;
      auto member = mountedReader<ReaderType>().open(path, INT64_MAX);
      if (!member) return -EACCES;
      fi->fh = reinterpret_cast<uintptr_t>(member.release());
      return 0;
    });
  };
  ops.read = [](const char *, char *buf, size_t size, off_t offset, fuse_file_info *fi) {
    return request([&] {
      if (offset < 0 || size > INT_MAX) return -EINVAL;
      auto const &member = *reinterpret_cast<Member *>(fi->fh);
      size_t done = 0;
      while (done < size && uint64_t(offset) + done < member.size()) {
        const auto count = member.read(uint64_t(offset) + done, {buf + done, size - done});
        if (!count) return -EIO;
        done += count;
      }
      return static_cast<int>(done);
    });
  };
  ops.release = [](const char *, fuse_file_info *fi) {
    delete reinterpret_cast<Member *>(fi->fh);
    return 0;
  };
  return ops;
}


template<class ReaderType>
int mount(char const *path, char const *mountpoint, std::string const &type) {
  const auto source = std::filesystem::canonical(path).string();
  const auto original = identity(source.c_str());
  ReaderType reader(source.c_str());
  struct stat st{};
  if (reader.attributes("/", &st) || !S_ISDIR(st.st_mode) ||
      original != identity(source.c_str()))
    throw std::runtime_error("Cannot open filesystem root directory");
  std::string options = "ro,nodev,nosuid,noexec,default_permissions,subtype=" + type + ",fsname=";
  for (char c : source) {
    if (c == ',' || c == '\\') options += '\\';
    options += c;
  }
  std::array<std::string, 5> args{"kairna-" + type, "-s", "-o", options,
                                  std::filesystem::canonical(mountpoint).string()};
  std::array<char *, 6> argv{};
  for (size_t i = 0; i < args.size(); ++i) argv[i] = args[i].data();
  const auto ops = mountOperations<ReaderType>();
  return fuse_main(static_cast<int>(args.size()), argv.data(), &ops, &reader);
}
} // namespace image::mounting
