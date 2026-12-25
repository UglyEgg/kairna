// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
#pragma once
#include <span>
namespace image {
void extractErofs(char const *path, char const *destination, std::span<char *> paths);
int erofsSession(char const *path, bool preview);
enum class ErofsReport { Header, Status, Usage, Peek };
void erofsStatus(char const *path, ErofsReport report);
}
