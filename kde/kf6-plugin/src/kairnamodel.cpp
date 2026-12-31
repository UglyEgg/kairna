// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "kairnamodel.h"

#include <QJsonValue>
#include <QJsonArray>

#include <functional>

namespace dwarfsplugin {

static DecodeResult ok() {
    DecodeResult r;
    r.ok = true;
    return r;
}

static DecodeResult err(const QString &msg) {
    DecodeResult r;
    r.ok = false;
    r.error_message = msg;
    return r;
}

DecodeResult decodeStatus(const Envelope &env, StatusDetails *out)
{
    if (!out) {
        return err(QStringLiteral("StatusDetails output pointer was null"));
    }
    if (env.details.isEmpty()) {
        return err(QStringLiteral("Envelope missing 'details'"));
    }

    // mounted is optional in the public schema; only present when an image was provided.
    out->mounted_present = false;
    out->mounted = false;
    const bool mountKnown = !env.details.contains(QStringLiteral("mount_state_known"))
        || env.details.value(QStringLiteral("mount_state_known")).toBool();
    const QJsonValue mv = env.details.value(QStringLiteral("mounted"));
    if (mountKnown && mv.isBool()) {
        out->mounted_present = true;
        out->mounted = mv.toBool();
    }

    out->mountpoint = env.details.value(QStringLiteral("mountpoint")).toString();
    out->mount_health = env.details.value(QStringLiteral("mount_health")).toString();
    out->mount_fs_type = env.details.value(QStringLiteral("mount_fs_type")).toString();
    out->mount_source = env.details.value(QStringLiteral("mount_source")).toString();
    if (!out->mounted_present || !out->mounted) {
        // `status` also reports the path it would use under image.paths. A
        // non-mounted image must not present that derived path as an active
        // mountpoint.
        out->mountpoint.clear();
        out->mount_health.clear();
        out->mount_fs_type.clear();
        out->mount_source.clear();
    }

    // deps (dynamic)
    out->deps.clear();
    const QJsonValue depsv = env.details.value(QStringLiteral("deps"));
    if (depsv.isObject()) {
        const QJsonObject deps = depsv.toObject();
        for (auto it = deps.begin(); it != deps.end(); ++it) {
            if (!it.value().isObject()) {
                continue;
            }
            const QJsonObject d = it.value().toObject();
            DepInfo info;
            info.found = d.value(QStringLiteral("found")).toBool(false);
            info.path = d.value(QStringLiteral("path")).toString();
            info.installed_version = d.value(QStringLiteral("installed_version")).toString();
            out->deps.insert(it.key(), info);
        }
    }

    // image.paths
    const QJsonValue imagev = env.details.value(QStringLiteral("image"));
    if (imagev.isObject()) {
        const QJsonObject image = imagev.toObject();
        const QJsonValue pathsv = image.value(QStringLiteral("paths"));
        if (pathsv.isObject()) {
            const QJsonObject paths = pathsv.toObject();
            out->canonical_image = paths.value(QStringLiteral("canonical")).toString();
            out->image_hash = paths.value(QStringLiteral("hash")).toString();
            out->derived_mountpoint = paths.value(QStringLiteral("mountpoint")).toString();
            out->lock_path = paths.value(QStringLiteral("lock_path")).toString();
        }
    }

    // Rich image metadata lives in the backend-owned dwarfsck payload. The
    // tray intentionally returns only mount state, so absence here is valid.
    QJsonObject toolPayload;
    const QJsonValue toolsValue = env.details.value(QStringLiteral("tools"));
    if (toolsValue.isObject()) {
        const QJsonValue dwarfsck = toolsValue.toObject().value(QStringLiteral("dwarfsck"));
        if (dwarfsck.isObject()) {
            toolPayload = dwarfsck.toObject();
        }
    }
    if (toolPayload.isEmpty()) {
        const QJsonValue legacy = env.details.value(QStringLiteral("dwarfsck"));
        if (legacy.isObject()) {
            toolPayload = legacy.toObject();
        }
    }

    const QJsonValue metadataValue = env.details.contains(QStringLiteral("metadata"))
        ? env.details.value(QStringLiteral("metadata")) : toolPayload.value(QStringLiteral("json"));
    if (metadataValue.isObject()) {
        const QJsonObject metadata = metadataValue.toObject();
        out->image_metadata_present = true;
        out->file_count = metadata.value(QStringLiteral("file_count")).toInteger(-1);
        out->directory_count = metadata.value(QStringLiteral("directory_count")).toInteger(-1);
        out->created_by = metadata.value(QStringLiteral("created_by")).toString();
        out->created_on = metadata.value(QStringLiteral("created_on")).toString();
        out->inode_count = static_cast<qint64>(metadata.value(QStringLiteral("inode_count")).toDouble(-1));
        out->original_size = static_cast<qint64>(metadata.value(QStringLiteral("original_filesystem_size")).toDouble(-1));
        out->block_count = static_cast<qint64>(metadata.value(QStringLiteral("block_count")).toDouble(-1));
        out->block_size = static_cast<qint64>(metadata.value(QStringLiteral("block_size")).toDouble(-1));

        if (metadata.value(QStringLiteral("format")).toString() == QLatin1String("UDF"))
            out->format_version = QStringLiteral("UDF");
        if (metadata.value(QStringLiteral("format")).toString() == QLatin1String("ISO 9660"))
            out->format_version = metadata.value(QStringLiteral("zisofs_files")).toInteger() > 0
                ? QStringLiteral("ISO 9660 · zisofs") : QStringLiteral("ISO 9660");
        if (metadata.value(QStringLiteral("format")).toString() == QLatin1String("CramFS"))
            out->format_version = QStringLiteral("CramFS");
        if (metadata.value(QStringLiteral("format")).toString() == QLatin1String("EROFS"))
            out->format_version = QStringLiteral("EROFS");
        const QJsonValue versionValue = metadata.value(QStringLiteral("version"));
        if (versionValue.isObject()) {
            const QJsonObject version = versionValue.toObject();
            const int major = version.value(QStringLiteral("major")).toInt(-1);
            const int minor = version.value(QStringLiteral("minor")).toInt(-1);
            const int header = version.value(QStringLiteral("header")).toInt(-1);
            if (major >= 0 && minor >= 0) {
                out->format_version = QStringLiteral("%1.%2").arg(major).arg(minor);
                if (metadata.value(QStringLiteral("format")).toString() == QLatin1String("SquashFS"))
                    out->format_version.prepend(QStringLiteral("SquashFS "));
                else if (metadata.value(QStringLiteral("format")).toString() == QLatin1String("AppImage (SquashFS)"))
                    out->format_version.prepend(QStringLiteral("AppImage Type 2 · SquashFS "));
                else if (metadata.value(QStringLiteral("format")).toString() == QLatin1String("Snap (SquashFS)"))
                    out->format_version.prepend(QStringLiteral("Snap · SquashFS "));
                if (header >= 0) {
                    out->format_version += QStringLiteral(" (header %1)").arg(header);
                }
            }
        }

        const QJsonValue featuresValue = metadata.value(QStringLiteral("features"));
        if (featuresValue.isArray()) {
            for (const QJsonValue &feature : featuresValue.toArray()) {
                if (feature.isString()) {
                    out->features.append(feature.toString());
                }
            }
        }

        qint64 files = 0;
        qint64 directories = 0;
        const QJsonValue rootValue = metadata.value(QStringLiteral("root"));
        if (rootValue.isObject()) {
            std::function<void(const QJsonObject &, bool)> countEntry;
            countEntry = [&](const QJsonObject &entry, bool isRoot) {
                const QString type = entry.value(QStringLiteral("type")).toString();
                if (type == QStringLiteral("directory")) {
                    if (!isRoot) {
                        ++directories;
                    }
                } else if (type == QStringLiteral("file")) {
                    ++files;
                }
                const QJsonValue children = entry.value(QStringLiteral("inodes"));
                if (children.isArray()) {
                    for (const QJsonValue &child : children.toArray()) {
                        if (child.isObject()) {
                            countEntry(child.toObject(), false);
                        }
                    }
                }
            };
            countEntry(rootValue.toObject(), true);
            out->file_count = files;
            out->directory_count = directories;
        }
    }

    return ok();
}


} // namespace dwarfsplugin
