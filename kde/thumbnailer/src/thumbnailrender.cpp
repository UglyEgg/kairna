// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "thumbnailrender.h"
#include <QPainter>
#include <QSvgRenderer>

QImage renderImageThumbnail(int sizePx, const QString &iconName)
{
    const auto sizeSuffix = sizePx <= 16 ? QStringLiteral("-16")
        : sizePx <= 24 ? QStringLiteral("-22") : QString();
    const auto icon = QStringLiteral(":/kairna/mime/") + iconName + sizeSuffix + QStringLiteral(".svg");
    QSvgRenderer renderer(icon);
    if (!renderer.isValid()) {
        return {};
    }
    QImage image(sizePx, sizePx, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    renderer.render(&painter);
    painter.end();
    return image;
}
