// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "thumbnailrender.h"
#include <QPainter>
#include <QSvgRenderer>

QImage renderImageThumbnail(int sizePx, bool squash)
{
    const auto icon = squash
        ? (sizePx <= 16 ? QStringLiteral(":/kairna/mime/application-vnd.squashfs-16.svg")
          : sizePx <= 24 ? QStringLiteral(":/kairna/mime/application-vnd.squashfs-22.svg")
                         : QStringLiteral(":/kairna/mime/application-vnd.squashfs.svg"))
        : sizePx <= 16 ? QStringLiteral(":/kairna/mime/application-x-dwarfs-16.svg")
                    : sizePx <= 24 ? QStringLiteral(":/kairna/mime/application-x-dwarfs-22.svg")
                                   : QStringLiteral(":/kairna/mime/application-x-dwarfs.svg");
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
