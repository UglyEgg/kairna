// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>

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
