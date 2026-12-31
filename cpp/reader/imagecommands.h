// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
#pragma once
#include "memberoutput.h"
#include "imageidentity.h"
#include <nlohmann/json.hpp>
#include <array>
#include <charconv>
#include <cstring>
#include <iostream>

namespace image {
enum class ImageReport { Header, Status, Usage, Peek };
using Json = nlohmann::json;
template<class ReaderType>
void reportImage(char const *path, ImageReport report) {
  const auto original = identity(path);
  ReaderType reader(path);
  auto result = reader.metadata();
  if (report != ImageReport::Header) {
    Json sample = Json::array();
    auto totals = reader.usage(report == ImageReport::Peek ? &sample : nullptr);
    if (report == ImageReport::Peek) {
      const bool truncated = sample.size() > 200;
      if (truncated) sample.erase(200);
      result = {{"format", result}, {"sample", std::move(sample)}, {"sample_limit", 200},
                {"sample_truncated", truncated}, {"counts", {{"files", totals.files},
                 {"directories", totals.directories}, {"total_size", totals.bytes}}}};
    } else if (report == ImageReport::Usage) result = std::move(totals).result();
    else {
      result["original_filesystem_size"] = totals.bytes;
      result["file_count"] = totals.files;
      result["directory_count"] = totals.directories;
    }
  }
  if (original != identity(path)) throw std::runtime_error("Image changed");
  std::cout << result.dump() << std::endl;
}

template<class ReaderType>
void readEntries(char **argv, int argc) {
  const auto original = identity(argv[2]);
  ReaderType reader(argv[2]);
  const std::string_view op(argv[1]);
  if (op == "find" && (argc == 4 || argc == 6)) {
    size_t offset = 0;
    std::string filter = "all";
    if (argc == 6) {
      auto end = argv[4] + std::strlen(argv[4]);
      auto [ptr, ec] = std::from_chars(argv[4], end, offset);
      filter = argv[5];
      if (ec != std::errc{} || ptr != end || (filter != "all" && filter != "file" && filter != "folder"))
        throw std::invalid_argument("Invalid search options");
    }
    std::cout << reader.find(argv[3], offset, filter).dump() << std::endl;
  } else if (op == "cat") {
    std::string path(argv[3]);
    uint64_t limit = UINT64_MAX;
    if (argc == 5) {
      const auto end = argv[4] + std::strlen(argv[4]);
      auto [ptr, ec] = std::from_chars(argv[4], end, limit);
      if (ptr != end || ec != std::errc{} || !limit) throw std::invalid_argument("Invalid byte limit");
    }
    auto member = reader.open(path.starts_with('/') ? path : "/" + path, limit);
    if (!member) throw std::invalid_argument("Missing, non-regular or oversized image member");
    std::array<char, 128 * 1024> buffer;
    for (uint64_t pos = 0; pos < member->size();) {
      auto n = member->read(pos, buffer);
      if (!n || !std::cout.write(buffer.data(), n)) throw std::runtime_error("Cannot copy image member");
      pos += n;
    }
    finishMemberOutput(member->size());
  } else if (op == "ls") {
    std::string path(argv[3]);
    if (!path.starts_with('/')) path.insert(0, "/");
    while (path.size() > 1 && path.back() == '/') path.pop_back();
    const std::string_view mode(argv[4]);
    if (mode != "entry" && mode != "children" && mode != "subtree")
      throw std::invalid_argument("Invalid listing mode");
    Json rows = Json::array();
    size_t budget = 64U << 20;
    auto visit = [&](auto &self, Json &row, unsigned depth) -> void {
      if (depth > 128) throw std::length_error("image directory too deep");
      const auto cost = row.dump().size() + 1;
      if (cost > budget) throw std::length_error("image listing too large");
      budget -= cost;
      if (depth || mode != "children") rows.push_back(row);
      if (!row.at("is_dir").template get<bool>() || mode == "entry" || (depth && mode == "children")) return;
      auto page = reader.children(row.at("path").template get<std::string>(), budget);
      for (auto &child : page.at("entries")) self(self, child, depth + 1);
    };
    auto root = reader.entry(path);
    if (mode == "children" && !root.at("is_dir").template get<bool>())
      throw std::invalid_argument("Expected a directory");
    visit(visit, root, 0);
    std::cout << Json{{"entries", std::move(rows)}}.dump() << '\n';
  } else throw std::invalid_argument("Unsupported image operation");
  if (original != identity(argv[2])) throw std::runtime_error("Image changed");
}

} // namespace image
