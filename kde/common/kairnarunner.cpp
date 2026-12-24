// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "kairnarunner.h"
#include "kairna_exec.h"

QString KairnaRunner::kairnaProgram()
{
    return kairna_kde::kairnaExe();
}
