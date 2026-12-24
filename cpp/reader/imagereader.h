// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
#pragma once

#include <nlohmann/json.hpp>
#include <cstdint>
#include <memory>
#include <functional>
#include <span>
#include <string>

// Capabilities are queried on an already opened image. Optional interfaces
// are borrowed and never outlive the image. No mount or write operations.
namespace image {
struct Member {
  virtual ~Member() = default;
  virtual uint64_t size() const = 0;
  // Return the bytes copied into caller storage. Zero means EOF.
  virtual size_t read(uint64_t offset, std::span<char> output) const = 0;
};

struct Search {
  virtual ~Search() = default;
  virtual nlohmann::json find(std::string const &term, size_t skip,
                              std::string const &filter) const = 0;
};

struct Reader {
  virtual ~Reader() = default;
  virtual nlohmann::json children(std::string const &path, size_t budget) const = 0;
  // Null for missing, non-regular or oversized members. The handle borrows
  // the reader. Operational errors propagate separately.
  virtual std::unique_ptr<Member> open(std::string const &path, uint64_t limit) const = 0;
  virtual Search const *search() const { return nullptr; }
};

// Stored metadata, before any mount or extraction permission policy.
struct Entry {
  uint32_t mode{}, uid{}, gid{};
  int64_t seconds{};
  uint32_t nanos{};
  uint64_t size{}, device{};
  std::string target;
};

struct IndexedReader : Reader {
  using Visitor = std::function<void(std::string, Entry)>;
  virtual void walk(Visitor const &visit, bool dataOrder) const = 0;
};
} // namespace image
