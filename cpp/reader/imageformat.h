// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>
#include <QStringList>

// Only a routing hint. The isolated reader validates the filesystem itself.
inline bool isSquashImage(const QString &path)
{
    return path.endsWith(QLatin1String(".sqsh"), Qt::CaseInsensitive)
        || path.endsWith(QLatin1String(".squashfs"), Qt::CaseInsensitive)
        || path.endsWith(QLatin1String(".sqfs"), Qt::CaseInsensitive)
        || path.endsWith(QLatin1String(".sfs"), Qt::CaseInsensitive);
}

inline bool isBrowsableImage(const QString &path)
{
    return isSquashImage(path) || path.endsWith(QLatin1String(".dwarfs"), Qt::CaseInsensitive);
}

inline QString documentIcon(const QString &path)
{
    return isSquashImage(path) ? QStringLiteral("application-vnd.squashfs") : QStringLiteral("application-x-dwarfs");
}

struct ImageCapabilities {
    bool integrityCheck;
    bool comparison;
    bool compressionProfiles;
    QStringList checksumAlgorithms;
};

inline ImageCapabilities imageCapabilities(const QString &path)
{
    const bool dwarfs = !isSquashImage(path);
    QStringList algorithms{QStringLiteral("sha256"), QStringLiteral("sha512")};
    if (dwarfs) algorithms.append(QStringLiteral("sha512-256"));
    return {dwarfs, dwarfs, dwarfs, algorithms};
}

inline QStringList squashCompressionMethods()
{
    return {QStringLiteral("zstd"), QStringLiteral("gzip"), QStringLiteral("xz"), QStringLiteral("lz4")};
}
