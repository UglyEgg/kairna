// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
#pragma once
#include "imagereader.h"
#include <QByteArray>
#include <openssl/evp.h>
#include <array>
#include <iostream>
#include <set>
#include <sys/stat.h>

namespace image {
inline void verifyContents(const IndexedReader &reader, bool checksum, const std::string &mode) {
  const EVP_MD *method = nullptr;
  if (checksum) {
    if (mode == "sha256") method = EVP_sha256();
    else if (mode == "sha512") method = EVP_sha512();
    else if (mode == "sha512-256") method = EVP_sha512_256();
    else throw std::invalid_argument("Unsupported checksum algorithm");
  } else if (mode != "full" && mode != "structure") {
    throw std::invalid_argument("Invalid verification mode");
  }
  std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> hash(
      checksum ? EVP_MD_CTX_new() : nullptr, EVP_MD_CTX_free);
  if (checksum && (!method || !hash)) throw std::runtime_error("Checksum algorithm unavailable");
  uint64_t files = 0, bytes = 0;
  std::set<std::string> seen;
  size_t pathBytes = 0;
  std::array<char, 128 * 1024> buffer;
  reader.walk([&](std::string name, Entry item) {
    pathBytes += name.size();
    if (pathBytes > (128U << 20) || seen.size() >= 1000000)
      throw std::length_error("Image check exceeds the entry limit");
    if (!seen.insert(name).second) throw std::runtime_error("Duplicate image path");
    if (!S_ISREG(item.mode)) return;
    ++files;
    if (mode == "structure") return;
    if (checksum && EVP_DigestInit_ex(hash.get(), method, nullptr) != 1)
      throw std::runtime_error("Checksum algorithm unavailable");
    auto member = reader.open(name, item.size);
    if (!member || member->size() != item.size) throw std::runtime_error("Invalid image file");
    for (uint64_t pos = 0; pos < item.size;) {
      auto n = member->read(pos, buffer);
      if (!n || n > item.size - pos || n > UINT64_MAX - bytes)
        throw std::runtime_error("Incomplete image file read");
      if (checksum && EVP_DigestUpdate(hash.get(), buffer.data(), n) != 1)
        throw std::runtime_error("Checksum update failed");
      bytes += n;
      pos += n;
    }
    if (!checksum) return;
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int size = 0;
    if (EVP_DigestFinal_ex(hash.get(), digest, &size) != 1)
      throw std::runtime_error("Checksum failed");
    // GNU checksum lists escape unusual filenames and prefix the digest.
    std::string escaped;
    for (auto ch : name.substr(1)) {
      if (ch == '\\') escaped += "\\\\";
      else if (ch == '\n') escaped += "\\n";
      else if (ch == '\r') escaped += "\\r";
      else escaped += ch;
    }
    if (escaped.size() != name.size() - 1) std::cout << '\\';
    std::cout << QByteArray(reinterpret_cast<const char *>(digest), size).toHex().toStdString() << "  " << escaped << '\n';
    if (!std::cout) throw std::runtime_error("Cannot write checksum list");
  }, false);
  if (!checksum)
    std::cout << nlohmann::json{{"mode", mode}, {"files", files}, {"bytes_read", bytes}}.dump() << '\n';
}
} // namespace image
