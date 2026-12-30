// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
#pragma once
#include "indexedmount.h"
#include "imagecommands.h"
#include "readersession.h"

namespace image {
template<class ReaderType>
int indexedCommand(char **argv, int argc, const std::string &prefix, const std::string &subtype) {
  const std::string_view op(argv[1]);
  auto path = argv[2];
  if (op == "mount-" + subtype && argc == 4)
    return mounting::mount<ReaderType>(path, argv[3], subtype);
  auto original = identity(path);
  if (argc == 3 && (op == prefix + "-status" || op == prefix + "-usage" || op == prefix + "-peek")) {
    reportImage<ReaderType>(path, op == prefix + "-usage"  ? ImageReport::Usage
                                 : op == prefix + "-peek" ? ImageReport::Peek
                                                    : ImageReport::Status);
  } else if (op == "find" && (argc == 4 || argc == 6)) {
    size_t offset = 0;
    std::string filter = "all";
    if (argc == 6) {
      auto end = argv[4] + std::strlen(argv[4]);
      auto [ptr, ec] = std::from_chars(argv[4], end, offset);
      filter = argv[5];
      if (ec != std::errc{} || ptr != end || (filter != "all" && filter != "file" && filter != "folder"))
        throw std::invalid_argument("Invalid search options");
    }
    std::cout << ReaderType(path).find(argv[3], offset, filter).dump() << std::endl;
  } else if ((op == "cat" && (argc == 4 || argc == 5)) || (op == "ls" && argc == 5)) {
    listOrCopy<ReaderType>(argv, argc);
  } else if (argc == 3 && (op == "preview-session-v1" || op == "browse-session-v1")) {
    ReaderType reader(path);
    if (op == "preview-session-v1")
      return servePreview(reader, path, original);
    return serveMetadata(reader, [&] { return identity(path) == original; });
  } else if ((op == "extract" && argc == 4) || (op == "extract-selected" && argc >= 5)) {
    ReaderType(path).extract(argv[3], std::span(argv + 4, argc - 4));
  } else
    throw std::invalid_argument("Unsupported image operation");
  if (identity(path) != original)
    throw std::runtime_error("Image changed");
  return 0;
}
} // namespace image
