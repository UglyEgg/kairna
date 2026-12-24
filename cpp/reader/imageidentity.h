// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
#pragma once
#include <sys/stat.h>
#include <stdexcept>

namespace image {
struct Identity {
  dev_t device;
  ino_t inode;
  off_t size;
  time_t seconds;
  long nanos;
  bool operator==(Identity const &) const = default;
};

inline Identity identity(char const *path) {
  struct stat st{};
  if (::stat(path, &st) || !S_ISREG(st.st_mode))
    throw std::invalid_argument("expected a regular image file");
  return {st.st_dev, st.st_ino, st.st_size, st.st_ctim.tv_sec,
          st.st_ctim.tv_nsec};
}

} // namespace image
