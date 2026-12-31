// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
#pragma once
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

namespace image {
// The CLI redirects cat to a fresh staging file. Pipes have no useful size.
inline void finishMemberOutput(uint64_t expected) {
  if (!std::cout.flush())
    throw std::runtime_error("Cannot flush image member");
  struct stat st{};
  if (::fstat(STDOUT_FILENO, &st) != 0 ||
      (S_ISREG(st.st_mode) && static_cast<uint64_t>(st.st_size) != expected))
    throw std::runtime_error("Incomplete image member output");
  if (std::getenv("KAIRNA_REPORT_MEMBER_SIZE"))
    std::cerr << "kairna-member-size=" << std::to_string(expected) << '\n';
}
} // namespace image
