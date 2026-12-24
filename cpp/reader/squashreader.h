// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "imagereader.h"
#include <span>

namespace image {
int mountSquash(char const *path, char const *mountpoint);
void extractSquash(char const *path, char const *destination, std::span<char *> paths);
void squashCommand(char **argv, int argc);
int squashSession(char const *path, bool preview);
std::unique_ptr<IndexedReader> openSquash(char const *path);
}
