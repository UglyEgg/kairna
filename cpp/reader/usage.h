// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
#pragma once
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace image {
// Logical sizes count regular paths, including each hard-linked name.
// Only the largest branches of the first two levels need to survive a walk.
struct UsageNode {
  static constexpr size_t maxDepth = 2, maxChildren = 18;
  uint64_t bytes = 0, files = 0, directories = 0;
  nlohmann::json json;

  nlohmann::json result() && {
    return {{"schema", "kairna.usage.v1"}, {"total_size", bytes}, {"files", files},
            {"directories", directories}, {"max_depth", maxDepth},
            {"max_children", maxChildren}, {"root", std::move(json)}};
  }
};

class UsageAccumulator {
  UsageNode total, other;
  std::vector<UsageNode> children;
  size_t grouped = 0;
  size_t depth;

  static void count(UsageNode &to, UsageNode const &from) {
    if (from.bytes > INT64_MAX - to.bytes)
      throw std::overflow_error("Image size exceeds reporting limit");
    to.bytes += from.bytes;
    to.files += from.files;
    to.directories += from.directories;
  }
  static bool before(UsageNode const &a, UsageNode const &b) {
    if (a.bytes != b.bytes) return a.bytes > b.bytes;
    return a.json.at("name") < b.json.at("name");
  }
public:
  explicit UsageAccumulator(size_t depth) : depth(depth) {}

  void add(UsageNode child) {
    count(total, child);
    if (depth >= UsageNode::maxDepth) return;
    auto position = std::lower_bound(children.begin(), children.end(), child, before);
    children.insert(position, std::move(child));
    if (children.size() > UsageNode::maxChildren) {
      count(other, children.back());
      ++grouped;
      children.pop_back();
    }
  }

  UsageNode finish(std::string const &name, std::string const &path,
                   bool directory, bool regular, uint64_t length) && {
    if (directory && depth) ++total.directories;
    if (regular) {
      if (length > INT64_MAX) throw std::overflow_error("Image size exceeds reporting limit");
      total.bytes = length;
      total.files = 1;
    }
    if (depth > UsageNode::maxDepth) return std::move(total);
    total.json = {{"name", name}, {"path", path}, {"type", directory ? "directory" : "file"},
                  {"size", total.bytes}, {"files", total.files}, {"directories", total.directories}};
    if (directory && depth < UsageNode::maxDepth) {
      auto &visible = total.json["children"] = nlohmann::json::array();
      if (grouped) {
        count(other, children.back());
        ++grouped;
        children.pop_back();
      }
      for (auto &child : children) visible.push_back(std::move(child.json));
      if (grouped)
        visible.push_back({{"name", "Other"}, {"path", nullptr}, {"type", "group"},
                           {"size", other.bytes}, {"files", other.files},
                           {"directories", other.directories}, {"grouped_entries", grouped}});
    }
    return std::move(total);
  }
};
} // namespace image
