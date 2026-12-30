// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>
#include <QStringList>

// Extensions select a backend, never validate image contents. The reader
// validates the file. Keep unregistered suffixes distinct from known formats.
enum class ImageFormat { Unknown, DwarFS, SquashFS, Erofs, Optical, CramFS };
enum class ImageBackend { Unavailable, DwarFS, SquashFS, Erofs, Optical, CramFS };
enum class IntegrityMode { None, Embedded, ReadThrough };
enum class OpenBehavior { Browse, Mount };

struct ImageCapabilities {
    ImageFormat format;
    ImageBackend backend;
    QStringList extensions;
    QString icon;
    OpenBehavior defaultOpen;
    IntegrityMode integrity;
    bool comparison;
    bool compressionProfiles;
    bool requiresReaderSession;
    bool hasCreator;
    QStringList checksumAlgorithms;

    // Utility sessions can be enabled independently of the full desktop backend.
    bool canMount() const { return available(); }
    bool canExtract() const { return available(); }
    bool available() const { return backend != ImageBackend::Unavailable; }
    bool integrityCheck() const { return integrity != IntegrityMode::None; }
};

inline const ImageCapabilities &imageCapabilities(const QString &path)
{
    static const QStringList hashes{QStringLiteral("sha256"), QStringLiteral("sha512"), QStringLiteral("sha512-256")};
    static const ImageCapabilities formats[] = {
        {ImageFormat::DwarFS, ImageBackend::DwarFS, {QStringLiteral(".dwarfs")},
         QStringLiteral("application-x-dwarfs"), OpenBehavior::Mount, IntegrityMode::Embedded,
         true, true, false, true, hashes},
        {ImageFormat::SquashFS, ImageBackend::SquashFS,
         {QStringLiteral(".sqsh"), QStringLiteral(".squashfs"), QStringLiteral(".sqfs"), QStringLiteral(".sfs")},
         QStringLiteral("application-vnd.squashfs"), OpenBehavior::Browse, IntegrityMode::ReadThrough,
         true, true, true, false, hashes},
        {ImageFormat::Optical, ImageBackend::Optical, {QStringLiteral(".iso"), QStringLiteral(".udf")},
         QStringLiteral("drive-harddisk"), OpenBehavior::Browse, IntegrityMode::None,
         false, false, true, false, {}},
        {ImageFormat::CramFS, ImageBackend::CramFS, {QStringLiteral(".cramfs")},
         QStringLiteral("drive-harddisk"), OpenBehavior::Browse, IntegrityMode::None,
         false, false, true, false, {}},
        {ImageFormat::Erofs, ImageBackend::Erofs, {QStringLiteral(".erofs")},
         QStringLiteral("application-x-erofs"), OpenBehavior::Browse, IntegrityMode::ReadThrough,
         true, true, true, false, hashes}
    };
    for (const auto &format : formats)
        for (const auto &suffix : format.extensions)
            if (path.endsWith(suffix, Qt::CaseInsensitive)) return format;
    static const ImageCapabilities unknown{ImageFormat::Unknown, ImageBackend::Unavailable, {},
        QStringLiteral("application-octet-stream"), OpenBehavior::Browse, IntegrityMode::None,
        false, false, false, false, {}};
    return unknown;
}

// Historically the CLI accepts extensionless DwarFS files, including
// temporary outputs. This compatibility rule never enables desktop discovery.
inline ImageBackend imageBackend(const QString &path)
{
    const auto &caps = imageCapabilities(path);
    return caps.format == ImageFormat::Unknown ? ImageBackend::DwarFS : caps.backend;
}

inline bool isBrowsableImage(const QString &path)
{
    return imageCapabilities(path).available();
}

inline bool canBrowseNested(const QString &outer, const QString &member)
{
    return imageBackend(outer) == ImageBackend::Optical && isBrowsableImage(member)
        && imageBackend(member) != ImageBackend::Optical;
}

inline bool isUtilityImage(const QString &path)
{
    const auto &caps = imageCapabilities(path);
    return caps.available();
}

inline QString documentIcon(const QString &path)
{
    return imageCapabilities(path).icon;
}

inline QStringList erofsCompressionMethods()
{
    return {QStringLiteral("lz4"), QStringLiteral("lz4hc"), QStringLiteral("zstd"),
            QStringLiteral("deflate"), QStringLiteral("lzma"), QStringLiteral("none")};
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

struct ErofsSettings {
    QString codec;
    int level = 0;
    int clusterKiB = 4;

    static int maxLevel(const QString &method) {
        if (method == QLatin1String("zstd")) return 22;
        if (method == QLatin1String("lz4hc")) return 12;
        if (method == QLatin1String("deflate") || method == QLatin1String("lzma")) return 9;
        return 0;
    }
    static int defaultLevel(const QString &method) {
        if (method == QLatin1String("zstd")) return 3;
        if (method == QLatin1String("lz4hc")) return 9;
        if (method == QLatin1String("lzma")) return 6;
        if (method == QLatin1String("deflate")) return 1;
        return 0;
    }
    bool valid() const {
        return erofsCompressionMethods().contains(codec) && level >= 0 && level <= maxLevel(codec)
            && clusterKiB >= 4 && clusterKiB <= 64 && !(clusterKiB & (clusterKiB - 1))
            && (codec != QLatin1String("none") || clusterKiB == 4);
    }
    QString encode() const {
        return QStringLiteral("%1:%2:%3").arg(codec).arg(level).arg(clusterKiB);
    }
};

inline ErofsSettings erofsPreset(const QString &name)
{
    if (name == QLatin1String("fast")) return {QStringLiteral("lz4"), 0, 4};
    if (name == QLatin1String("balanced")) return {QStringLiteral("zstd"), 3, 16};
    if (name == QLatin1String("small")) return {QStringLiteral("zstd"), 15, 64};
    return {};
}

inline ErofsSettings parseErofsProfile(const QString &encoded)
{
    const auto fields = encoded.split(QLatin1Char(':'));
    if (fields.size() != 3) return {};
    ErofsSettings result{fields[0], fields[1].toInt(), fields[2].toInt()};
    return result.valid() && result.encode() == encoded ? result : ErofsSettings{};
}
