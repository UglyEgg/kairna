// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>
#include <QStringList>

// Extensions select a backend, never validate image contents. The reader
// validates the file. Keep unregistered suffixes distinct from known formats.
enum class ImageFormat { Unknown, DwarFS, SquashFS, Erofs, Optical, CramFS, Snap, AppImage };
enum class ImageBackend { Unavailable, DwarFS, SquashFS, Erofs, Optical, CramFS };
enum class IntegrityMode { None, Embedded, ReadThrough };
enum class OpenBehavior { Browse, Mount };

// A package may share a reader with a filesystem without sharing its operations.
enum class ImageAccess { Unsupported, Inspect, MountReadOnly, CreateAndMount };

struct ImageCapabilities {
    ImageFormat format;
    ImageBackend backend;
    QStringList extensions;
    QString icon;
    ImageAccess access;
    OpenBehavior defaultOpen = OpenBehavior::Browse;
    IntegrityMode integrity = IntegrityMode::None;
    QStringList checksumAlgorithms{};

    bool available() const { return access != ImageAccess::Unsupported; }
    bool canExtract() const { return available(); }
    bool canMount() const { return access == ImageAccess::MountReadOnly || canCreate(); }
    bool canCreate() const { return access == ImageAccess::CreateAndMount; }
    bool canCompare() const { return canCreate(); }
    bool requiresReaderSession() const { return available() && backend != ImageBackend::DwarFS; }
    bool hasCreatorMetadata() const { return format == ImageFormat::DwarFS; }
    bool integrityCheck() const { return integrity != IntegrityMode::None; }
};

inline const auto &imageFormats()
{
    static const QStringList hashes{QStringLiteral("sha256"), QStringLiteral("sha512"), QStringLiteral("sha512-256")};
    static const ImageCapabilities formats[] = {
        {ImageFormat::DwarFS, ImageBackend::DwarFS, {QStringLiteral(".dwarfs")},
         QStringLiteral("application-x-dwarfs"), ImageAccess::CreateAndMount, OpenBehavior::Mount,
         IntegrityMode::Embedded, hashes},
        {ImageFormat::SquashFS, ImageBackend::SquashFS,
         {QStringLiteral(".sqsh"), QStringLiteral(".squashfs"), QStringLiteral(".sqfs"), QStringLiteral(".sfs")},
         QStringLiteral("application-vnd.squashfs"), ImageAccess::CreateAndMount, OpenBehavior::Browse,
         IntegrityMode::ReadThrough, hashes},
        {ImageFormat::Erofs, ImageBackend::Erofs, {QStringLiteral(".erofs")},
         QStringLiteral("application-x-erofs"), ImageAccess::CreateAndMount, OpenBehavior::Browse,
         IntegrityMode::ReadThrough, hashes},
        {ImageFormat::Optical, ImageBackend::Optical, {QStringLiteral(".iso"), QStringLiteral(".udf")},
         QStringLiteral("drive-harddisk"), ImageAccess::MountReadOnly},
        {ImageFormat::CramFS, ImageBackend::CramFS, {QStringLiteral(".cramfs")},
         QStringLiteral("drive-harddisk"), ImageAccess::MountReadOnly},
        {ImageFormat::AppImage, ImageBackend::SquashFS, {QStringLiteral(".AppImage"), QStringLiteral(".appimage")},
         QStringLiteral("application-vnd.appimage"), ImageAccess::Inspect},
        {ImageFormat::Snap, ImageBackend::SquashFS, {QStringLiteral(".snap")},
         QStringLiteral("application-vnd.snap"), ImageAccess::Inspect},
    };
    return formats;
}

inline QString imagePatterns()
{
    QStringList patterns;
    for (const auto &format : imageFormats())
        for (const auto &suffix : format.extensions)
            patterns.append(QLatin1Char('*') + suffix);
    return patterns.join(QLatin1Char(' '));
}

inline const ImageCapabilities &imageCapabilities(const QString &path)
{
    for (const auto &format : imageFormats())
        for (const auto &suffix : format.extensions)
            if (path.endsWith(suffix, Qt::CaseInsensitive)) return format;
    static const ImageCapabilities unknown{ImageFormat::Unknown, ImageBackend::Unavailable, {},
        QStringLiteral("application-octet-stream"), ImageAccess::Unsupported};
    return unknown;
}

// Unknown output names retain the CLI's historical explicit-format behavior.
inline bool isNonCreatableImage(const QString &path)
{
    const auto &caps = imageCapabilities(path);
    return caps.available() && !caps.canCreate();
}

// Historically the CLI accepts extensionless DwarFS files, including
// temporary outputs. This compatibility rule never enables desktop discovery.
inline const ImageCapabilities &cliImageCapabilities(const QString &path)
{
    const auto &caps = imageCapabilities(path);
    return caps.format == ImageFormat::Unknown ? imageCapabilities(QStringLiteral(".dwarfs")) : caps;
}

inline ImageBackend imageBackend(const QString &path)
{
    return cliImageCapabilities(path).backend;
}

inline bool isBrowsableImage(const QString &path)
{
    return imageCapabilities(path).available();
}

inline bool canBrowseNested(const QString &outer, const QString &member)
{
    return imageBackend(outer) == ImageBackend::Optical && imageCapabilities(member).canCreate();
}

inline bool isUtilityImage(const QString &path)
{
    return isBrowsableImage(path);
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
