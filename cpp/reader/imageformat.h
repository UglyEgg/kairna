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
    return {true, true, true, algorithms};
}

inline QStringList squashCompressionMethods()
{
    return {QStringLiteral("zstd"), QStringLiteral("gzip"), QStringLiteral("xz"), QStringLiteral("lz4"), QStringLiteral("lzma")};
}

struct SquashSettings {
    QString codec;
    int level;
    int blockKiB;

    bool valid() const {
        if (blockKiB != 64 && blockKiB != 128 && blockKiB != 256 &&
            blockKiB != 512 && blockKiB != 1024) return false;
        if (codec == QLatin1String("lz4")) return level == 0 || level == 1;
        if (codec == QLatin1String("zstd")) return level >= 1 && level <= 22;
        if (codec == QLatin1String("gzip")) return level >= 1 && level <= 9;
        return (codec == QLatin1String("xz") || codec == QLatin1String("lzma"))
            && level >= 0 && level <= 9;
    }
};

inline SquashSettings parseSquashProfile(const QString &value)
{
    const auto fields = value.split(QLatin1Char(':'));
    if (fields.size() != 3) return {};
    bool levelOk, blockOk;
    SquashSettings result{fields[0], fields[1].toInt(&levelOk), fields[2].toInt(&blockOk)};
    return levelOk && blockOk && result.valid() ? result : SquashSettings{};
}

inline int squashDefaultLevel(const QString &codec)
{
    if (codec == QLatin1String("zstd")) return 15;
    if (codec == QLatin1String("gzip")) return 9;
    if (codec == QLatin1String("xz")) return 6;
    if (codec == QLatin1String("lzma")) return 5;
    return 0;
}

inline SquashSettings squashPreset(const QString &name)
{
    if (name == QLatin1String("balanced")) return {QStringLiteral("zstd"), 15, 128};
    if (name == QLatin1String("fast")) return {QStringLiteral("lz4"), 0, 64};
    if (name == QLatin1String("small")) return {QStringLiteral("xz"), 7, 1024};
    return {};
}
