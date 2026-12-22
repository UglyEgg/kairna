// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QDir>
#include <QFileInfo>
#include <QSettings>
#include <QStandardPaths>

namespace dwarfsctl_kde {
// Shared by native Utility and Dolphin. Store only the chosen parent, never
// an automatically generated output name or a portal document grant.
class ExtractionDestination {
    QSettings settings{QDir(QStandardPaths::writableLocation(QStandardPaths::ConfigLocation))
                           .filePath(QStringLiteral("dwarfsctl/extraction.ini")), QSettings::IniFormat};
public:
    bool enabled() const { return settings.value(QStringLiteral("remember"), false).toBool(); }
    bool setEnabled(bool on)
    {
        settings.setValue(QStringLiteral("remember"), on);
        if (!on) settings.remove(QStringLiteral("folder"));
        settings.sync();
        return settings.status() == QSettings::NoError;
    }
    QString initial(const QString &fallback) const
    {
        if (!enabled()) return fallback;
        const QFileInfo dir(settings.value(QStringLiteral("folder")).toString());
        return dir.isAbsolute() && dir.isDir() && dir.isWritable() ? dir.absoluteFilePath() : fallback;
    }
    void remember(const QString &parent)
    {
        if (enabled() && QDir::isAbsolutePath(parent)) settings.setValue(QStringLiteral("folder"), parent);
    }
};
}
