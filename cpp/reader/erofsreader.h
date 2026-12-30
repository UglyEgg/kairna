// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
#pragma once
#include "imagereader.h"
#include "imagecommands.h"
#include <span>
namespace image {
std::unique_ptr<IndexedReader> openErofs(char const *path);
int mountErofs(char const *path, char const *mountpoint);
void erofsCommand(char **argv, int argc);
void extractErofs(char const *path, char const *destination, std::span<char *> paths);
int erofsSession(char const *path, bool preview);
using ErofsReport = ImageReport;
void erofsStatus(char const *path, ErofsReport report);
}
