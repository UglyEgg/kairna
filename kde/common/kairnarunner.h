// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QString>

class KairnaRunner {
public:
    // Uses the shared sibling/PATH resolver and explicit KAIRNA_BIN override.
    static QString kairnaProgram();
};
