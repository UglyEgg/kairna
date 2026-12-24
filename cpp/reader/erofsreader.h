// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
#pragma once
namespace image {
int erofsSession(char const *path, bool preview);
enum class ErofsReport { Header, Status, Usage, Peek };
void erofsStatus(char const *path, ErofsReport report);
}
