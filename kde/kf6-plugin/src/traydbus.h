// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QString>

namespace dwarfsplugin {

// Keep the D-Bus name aligned with the canonical domain (entropy.quest).
static constexpr const char* kTrayDbusService = "quest.entropy.kairna.Tray";
static constexpr const char* kTrayDbusPath = "/quest/entropy/kairna/Tray";
static constexpr const char* kTrayDbusInterface = "quest.entropy.kairna.Tray";

// Mount-agent interface (tray-owned API).
static constexpr const char* kMountsDbusPath = "/quest/entropy/kairna/Mounts";
static constexpr const char* kMountsDbusInterface = "quest.entropy.kairna.Mounts1";

inline void showTrayAbout()
{
    const auto message = QDBusMessage::createMethodCall(
        QString::fromLatin1(kTrayDbusService), QString::fromLatin1(kTrayDbusPath),
        QString::fromLatin1(kTrayDbusInterface), QStringLiteral("ShowAbout"));
    QDBusConnection::sessionBus().asyncCall(message);
}

} // namespace dwarfsplugin
