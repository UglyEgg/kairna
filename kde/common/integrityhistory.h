// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "fileidentity.h"
#include "imagehistory.h"
#include <utility>
#include <QEventLoopLocker>
#include <QDateTime>
#include <QJsonArray>

namespace dwarfsctl_kde {
struct IntegrityHistory {
    QString path, identity, generation;
    bool enabled = false;
    QJsonArray records;
};

inline QString integrityIdentity(const QString &path)
{
    const auto f = fileIdentity(path);
    if (!f) return {};
    return QStringLiteral("%1:%2:%3:%4:%5:%6:%7").arg(f->device).arg(f->inode).arg(f->size)
        .arg(f->mtimeSeconds).arg(f->mtimeNanoseconds).arg(f->ctimeSeconds).arg(f->ctimeNanoseconds);
}

inline IntegrityHistory readIntegrityHistory(const QString &path)
{
    using namespace image_history_detail;
    IntegrityHistory h;
    h.path = canonicalImagePath(path);
    h.identity = integrityIdentity(h.path);
    FreshSettings fresh(imageHistoryPath());
    if (!fresh.get() || !limit(*fresh.get())) return h;
    h.enabled = true;
    h.generation = fresh.get()->value(QLatin1String(generationKey)).toString();
    const auto data = fresh.get()->value(QLatin1String(checksKey)).toByteArray();
    h.records = QJsonDocument::fromJson(data).object().value(h.path).toArray();
    return h;
}

inline bool recordIntegrityCheck(const IntegrityHistory &start, const QString &outcome, const QDateTime &finished)
{
    using namespace image_history_detail;
    if (!start.enabled || start.identity.isEmpty()) return false;
    bool saved = false;
    const bool ok = edit([&](SettingsValues &settings) {
        if (!limit(settings) || settings.value(QLatin1String(generationKey)).toString() != start.generation) return;
        auto images = settings.value(QLatin1String(imagesKey)).toStringList();
        images.prepend(start.path);
        writeImages(settings, normalized(images, limit(settings)));
        auto checks = QJsonDocument::fromJson(settings.value(QLatin1String(checksKey)).toByteArray()).object();
        QJsonArray records;
        records.append(QJsonObject{{QStringLiteral("identity"), start.identity},
                                   {QStringLiteral("result"), outcome},
                                   {QStringLiteral("time"), finished.toUTC().toString(Qt::ISODateWithMs)}});
        // Keep five completed checks and at most one interrupted attempt.
        int completed = 0;
        bool interrupted = false;
        const auto previous = checks.value(start.path).toArray();
        for (const auto &old : previous) records.append(old);
        QJsonArray kept;
        for (const auto &entry : std::as_const(records)) {
            const auto result = entry.toObject().value(QStringLiteral("result")).toString();
            if (result == QLatin1String("passed") || result == QLatin1String("failed")) {
                if (++completed > 5) continue;
            } else if (std::exchange(interrupted, true)) continue;
            kept.append(entry);
        }
        checks.insert(start.path, kept);
        settings.setValue(QLatin1String(checksKey), QJsonDocument(checks).toJson(QJsonDocument::Compact));
        saved = true;
    });
    return ok && saved;
}

template<class Work, class Done>
void historyTask(QObject *owner, Work work, Done done, bool writing = false)
{
    auto value = std::make_shared<decltype(work())>();
    auto guard = writing ? std::make_shared<QEventLoopLocker>() : nullptr;
    auto *thread = QThread::create([value, work, guard] { *value = work(); });
    QObject::connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    QObject::connect(thread, &QThread::finished, owner, [value, done] { done(*value); });
    thread->start();
}
}
