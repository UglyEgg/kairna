// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
#pragma once
#include "imagereader.h"
#include <yaml.h>
#include <set>
#include <stdexcept>

namespace image::snap {
using Json = nlohmann::json;
[[noreturn]] inline void invalid() {
  throw std::runtime_error("Invalid or unsupported Snap manifest (meta/snap.yaml)");
}

// Read data only. Bound the tree, reject aliases and duplicate mapping keys,
// and retain scalar spelling (a version such as 2.10 is not a number).
class Parser {
  yaml_parser_t parser{};
  yaml_event_t event{};
  size_t remaining = 65536;

  void next() {
    yaml_event_delete(&event);
    if (!remaining-- || !yaml_parser_parse(&parser, &event)) invalid();
  }
  std::string scalar() const {
    if (event.type != YAML_SCALAR_EVENT) invalid();
    const auto &s = event.data.scalar;
    return {reinterpret_cast<const char *>(s.value), s.length};
  }
  Json value(unsigned depth) {
    if (depth > 32) invalid();
    if (event.type == YAML_SCALAR_EVENT) return scalar();
    if (event.type == YAML_SEQUENCE_START_EVENT) {
      Json seq = Json::array();
      for (next(); event.type != YAML_SEQUENCE_END_EVENT; next())
        seq.push_back(value(depth + 1));
      return seq;
    }
    if (event.type != YAML_MAPPING_START_EVENT) invalid();
    Json map = Json::object();
    for (next(); event.type != YAML_MAPPING_END_EVENT; next()) {
      auto key = scalar();
      if (map.contains(key)) invalid();
      next();
      map[key] = value(depth + 1);
    }
    return map;
  }
public:
  Parser() {
    if (!yaml_parser_initialize(&parser)) throw std::bad_alloc();
  }
  Parser(const Parser &) = delete;
  Parser &operator=(const Parser &) = delete;
  ~Parser() {
    yaml_event_delete(&event);
    yaml_parser_delete(&parser);
  }
  Json parse(const std::string &input) {
    yaml_parser_set_input_string(&parser, reinterpret_cast<const unsigned char *>(input.data()), input.size());
    for (auto type : {YAML_STREAM_START_EVENT, YAML_DOCUMENT_START_EVENT, YAML_MAPPING_START_EVENT}) {
      next();
      if (event.type != type) invalid();
    }
    auto result = value(0);
    next();
    if (event.type != YAML_DOCUMENT_END_EVENT) invalid();
    next();
    if (event.type != YAML_STREAM_END_EVENT) invalid();
    return result;
  }
};

inline std::string label(const Json &value) {
  if (!value.is_string()) invalid();
  const auto &text = value.get_ref<const std::string &>();
  if (text.empty() || text.size() > 256 || text.find_first_of("\r\n\t\0", 0, 4) != text.npos) invalid();
  return text;
}

inline Json metadata(const Reader &reader) {
  auto member = reader.open("/meta/snap.yaml", 1U << 20);
  if (!member || !member->size()) throw std::runtime_error("Expected a Snap package with meta/snap.yaml");
  std::string input(member->size(), '\0');
  for (size_t offset = 0; offset < input.size();) {
    auto count = member->read(offset, std::span(input).subspan(offset));
    if (!count) invalid();
    offset += count;
  }
  const auto root = Parser().parse(input);
  if (!root.contains("name") || !root.contains("version")) invalid();
  Json result = {{"name", label(root.at("name"))}, {"version", label(root.at("version"))}};
  if (root.contains("confinement")) result["confinement"] = label(root.at("confinement"));
  if (root.contains("architectures")) {
    const auto &arch = root.at("architectures");
    if (!arch.is_array() || arch.size() > 64) invalid();
    for (auto &item : arch) result["architectures"].push_back(label(item));
  }
  // An endpoint name can differ from its interface. Resolve references from
  // applications and hooks against the package-level declarations.
  for (auto key : {"plugs", "slots"}) {
    std::set<std::string> names;
    auto add = [&](const std::string &name) {
      if (root.contains(key) && root.at(key).contains(name) && root.at(key).at(name).contains("interface"))
        names.insert(label(root.at(key).at(name).at("interface")));
      else names.insert(name);
      if (names.size() > 256) invalid();
    };
    auto collect = [&](const Json &section) {
      if (!section.contains(key)) return;
      auto &items = section.at(key);
      if (items.is_array()) {
        for (auto &item : items) add(label(item));
      } else if (items.is_object()) {
        for (auto &item : items.items()) add(label(item.key()));
      } else if (items != "") invalid();
    };
    collect(root);
    for (auto group : {"apps", "hooks"})
      if (root.contains(group))
        for (auto &entry : root.at(group)) collect(entry);
    if (!names.empty()) result[key] = names;
  }
  return result;
}
} // namespace image::snap
