// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

class QWidget;
class QMenu;

namespace KairnaHelp {
void registerApplication(bool standalone);
QMenu *menu(QWidget *owner, bool standalone);
void showAbout(QWidget *owner);
}
