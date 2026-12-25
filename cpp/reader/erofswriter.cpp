// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
#include "imageformat.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <map>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace {
// The engine runs a single synchronous writer per process. No paths cross
// the C callback boundary. A hard-linked inode completes all its names.
struct Progress {
  using Clock = std::chrono::steady_clock;
  std::map<std::pair<uint64_t, uint64_t>, uint64_t> links;
  uint64_t total = 0, files = 0, bytes = 0, completed = 0, partial = 0;
  Clock::time_point next{};
  const char *output = nullptr;

  void report(bool force = false) noexcept {
    if (!output || (!force && Clock::now() < next)) return;
    next = Clock::now() + std::chrono::milliseconds(150);
    struct stat st{};
    if (::stat(output, &st) || st.st_size < 0) return;
    const auto read = completed + std::min(partial, bytes - completed);
    std::fprintf(stderr, R"({"event":"build_metrics","files_processed":%llu,"files_total":%llu,"bytes_read":%llu,"input_bytes":%llu,"bytes_written":%llu})" "\n",
                 static_cast<unsigned long long>(files), static_cast<unsigned long long>(total),
                 static_cast<unsigned long long>(read), static_cast<unsigned long long>(bytes),
                 static_cast<unsigned long long>(st.st_size));
  }
};
Progress progress;
}

extern "C" void kairna_erofs_input(unsigned long long count) noexcept {
  if (!progress.output) return;
  progress.partial += std::min<uint64_t>(count, progress.bytes - progress.partial);
  progress.report();
}

extern "C" void kairna_erofs_completed(unsigned long long device, unsigned long long ino,
                                      unsigned long long size) noexcept {
  if (!progress.output) return;
  const auto it = progress.links.find({device, ino});
  const auto names = it == progress.links.end() ? 1 : it->second;
  progress.files += std::min(names, progress.total - progress.files);
  progress.completed += std::min<uint64_t>(size, (progress.bytes - progress.completed) / names) * names;
  progress.partial = 0;
  progress.report();
}

extern "C" int kairna_erofs_mkfs(int, char **);

int buildErofs(const char *source, const char *output, const char *encoded) {
  const auto settings = parseErofsProfile(QString::fromLatin1(encoded));
  if (!settings.valid())
    throw std::invalid_argument("Unsupported EROFS compressor");
  struct stat st{};
  if (::lstat(output, &st) || !S_ISREG(st.st_mode) || st.st_size || st.st_nlink != 1 ||
      st.st_uid != ::geteuid())
    throw std::invalid_argument("Expected an empty private EROFS staging file");
  const auto root = std::filesystem::canonical(source);
  const auto relative = std::filesystem::canonical(output).lexically_relative(root);
  if (!std::filesystem::is_directory(root) || relative.empty() || *relative.begin() != "..")
    throw std::invalid_argument("Save the EROFS image outside the source folder");
  std::cerr << "scanning" << std::endl;
  if (std::getenv("KAIRNA_BUILD_TELEMETRY")) progress.output = output;
  for (const auto &entry : std::filesystem::recursive_directory_iterator(root)) {
    const auto status = entry.symlink_status();
    if (progress.output && std::filesystem::is_regular_file(status)) {
      struct stat file{};
      if (::lstat(entry.path().c_str(), &file) || !S_ISREG(file.st_mode) || file.st_size < 0 ||
          uint64_t(file.st_size) > UINT64_MAX - progress.bytes)
        throw std::runtime_error("Cannot measure EROFS source");
      ++progress.total;
      progress.bytes += file.st_size;
      if (file.st_nlink > 1) ++progress.links[{file.st_dev, file.st_ino}];
    }
    if (!std::filesystem::is_directory(status) && !std::filesystem::is_regular_file(status) &&
        !std::filesystem::is_symlink(status))
      throw std::invalid_argument("Special files are unsupported in EROFS images");
  }
  // The embedded writer runs once in this short-lived engine process.
  // Keep operands separate from options, including names beginning with '-'.
  std::vector<std::string> args{"mkfs.erofs", "--quiet", "-b4096", "-x-1"};
  if (settings.codec != QLatin1String("none")) {
    auto option = "-z" + settings.codec.toStdString();
    if (ErofsSettings::maxLevel(settings.codec)) option += ",level=" + std::to_string(settings.level);
    args.push_back(option);
    args.push_back("-C" + std::to_string(settings.clusterKiB * 1024));
  }
  args.insert(args.end(), {"--", output, root.string()});
  std::vector<char *> raw;
  for (auto &arg : args) raw.push_back(arg.data());
  raw.push_back(nullptr);
  std::cerr << "compressing" << std::endl;
  progress.report(true);
  int rc = kairna_erofs_mkfs(static_cast<int>(args.size()), raw.data());
  if (!rc) progress.report(true);
  return rc;
}
