// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "imageformat.h"

namespace image {
void buildSquash(char const *source, char const *stagingFile, const SquashSettings &settings);
}
