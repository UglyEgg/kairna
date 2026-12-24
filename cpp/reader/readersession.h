// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
#pragma once
#include "imagereader.h"
#include "imageidentity.h"
#include <array>
#include <filesystem>
#include <functional>
#include <iostream>

namespace image {
inline int servePreview(Reader const &reader, char const *pathname, Identity original) {
  std::array<char, 65537> frame;
  uint64_t previous = 0;
  while (std::cin.getline(frame.data(), frame.size())) {
    auto request = nlohmann::json::parse(frame.data(), frame.data() + std::cin.gcount() - 1);
    if (!request.is_array() || request.size() != 3 ||
        !request[0].is_number_unsigned() || !request[1].is_number_unsigned() ||
        !request[2].is_string())
      return 4;
    auto id = request[0].get<uint64_t>();
    auto limit = request[1].get<uint64_t>();
    auto path = request[2].get<std::string>();
    if (id <= previous || limit == 0 || limit > (32U << 20) ||
        !path.starts_with('/') || path.find('\0') != std::string::npos ||
        path.find("//") != std::string::npos)
      return 4;
    previous = id;
    for (auto const &part : std::filesystem::path(path))
      if (part == "." || part == "..") return 4;
    if (original != identity(pathname)) return 9;
    auto member = reader.open(path, limit);
    if (!member) {
      std::cout << id << " -1" << std::endl;
      continue;
    }
    auto size = member->size();
    if (size > limit) return 9;
    std::cout << id << ' ' << size << '\n';
    std::array<char, 128 * 1024> buffer;
    for (uint64_t pos = 0; pos < size;) {
      auto n = member->read(pos, buffer);
      if (!n || n > buffer.size() || n > size - pos) return 9;
      std::cout.write(buffer.data(), n);
      if (!std::cout) return 9;
      pos += n;
    }
    if (original != identity(pathname)) return 9;
    std::cout.flush();
    if (!std::cout) return 9;
  }
  return std::cin.eof() && !std::cin.gcount() ? 0 : 4;
}

using Page = std::function<nlohmann::json(size_t, std::string const &)>;
inline int serveMetadata(Reader const &reader, std::function<bool()> unchanged, Page page = {}) {
  std::array<char, 65537> frame;
  uint64_t previous = 0;
  while (std::cin.getline(frame.data(), frame.size())) {
    auto r = nlohmann::json::parse(frame.data(), frame.data() + std::cin.gcount() - 1);
    if (!r.is_array() || r.size() != 6 || !r[0].is_number_unsigned() ||
        !r[1].is_number_unsigned() || !r[4].is_number_unsigned())
      return 4;
    auto id = r[0].get<uint64_t>();
    auto limit = r[1].get<uint64_t>();
    auto op = r[2].get<std::string>();
    auto value = r[3].get<std::string>();
    auto skip = r[4].get<size_t>();
    auto filter = r[5].get<std::string>();
    if (id <= previous || !limit || limit > (8U << 20) ||
        value.find('\0') != std::string::npos)
      return 4;
    previous = id;
    if (!unchanged()) return 9;
    nlohmann::json result;
    if (page && op == "page") {
      if (filter != "all" && filter != "added" && filter != "removed" &&
          filter != "changed") return 4;
      result = page(skip, filter);
    } else if (!page && op == "ls") {
      result = reader.children(value, limit);
    } else if (!page && op == "find") {
      if (filter != "all" && filter != "file" && filter != "folder") return 4;
      auto search = reader.search();
      if (!search) return 4;
      result = search->find(value, skip, filter);
    } else {
      return 4;
    }
    auto bytes = result.dump();
    if (bytes.size() > limit || !unchanged()) return 9;
    std::cout << id << ' ' << bytes.size() << '\n' << bytes << std::flush;
    if (!std::cout) return 9;
  }
  return std::cin.eof() && !std::cin.gcount() ? 0 : 4;
}
} // namespace image
