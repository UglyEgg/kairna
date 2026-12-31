// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "fileassociations.h"

#include <KApplicationTrader>
#include <KConfig>
#include <KConfigGroup>
#include <KLocalizedString>
#include <QComboBox>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QLabel>
#include <QHBoxLayout>
#include <QMimeDatabase>
#include <QPushButton>
#include <QStandardPaths>
#include <QtConcurrentRun>

namespace {
const QString opener = QStringLiteral("kairna-open.desktop");
const QString defaults = QStringLiteral("Default Applications");

QString preferenceFile()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
        + QStringLiteral("/kde-mimeapps.list");
}

struct Handler {
    QString id, name, icon;
};
struct Association {
    QString label, mime;
    QStringList original;
    QList<Handler> handlers;
    QString current;
    bool inherited = false;
};

QList<Association> discover()
{
    KConfig config(preferenceFile(), KConfig::SimpleConfig);
    const auto group = config.group(defaults);
    KConfig shared(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
                       + QStringLiteral("/mimeapps.list"), KConfig::SimpleConfig);
    const QMimeDatabase db;
    QList<Association> result;
    auto add = [&](const QString &label, const QString &type) {
        const auto mime = db.mimeTypeForName(type);
        if (!mime.isValid() || mime.isDefault()) return;
        Association row;
        row.label = label;
        row.mime = mime.name();
        row.original = group.readXdgListEntry(row.mime);
        const auto preferred = KApplicationTrader::preferredService(row.mime);
        if (preferred) row.current = preferred->storageId();
        // Snap may inherit the SquashFS opener even with no Snap registration.
        row.inherited = row.mime == QLatin1String("application/vnd.snap")
            && row.current == opener && row.original.isEmpty()
            && !shared.group(defaults).hasKey(row.mime)
            && mime.inherits(QStringLiteral("application/vnd.squashfs"));
        auto append = [&](const KService::Ptr &service) {
            if (!service || service->storageId().isEmpty() || service->storageId() == opener) return;
            for (const auto &item : row.handlers)
                if (item.id == service->storageId()) return;
            row.handlers.append(Handler{service->storageId(), service->name(), service->icon()});
        };
        append(preferred);
        for (const auto &service : KApplicationTrader::queryByMimeType(row.mime))
            if (!service->noDisplay()) append(service);
        result.append(row);
    };
    add(QStringLiteral("DwarFS"), QStringLiteral("application/x-dwarfs"));
    add(QStringLiteral("SquashFS"), QStringLiteral("application/vnd.squashfs"));
    add(QStringLiteral("EROFS"), QStringLiteral("application/x-erofs"));
    add(QStringLiteral("CramFS"), QStringLiteral("application/x-cramfs"));
    add(QStringLiteral("ISO 9660"), db.mimeTypeForName(QStringLiteral("application/vnd.efi.iso")).isValid()
        ? QStringLiteral("application/vnd.efi.iso") : QStringLiteral("application/x-cd-image"));
    add(QStringLiteral("UDF"), QStringLiteral("application/x-udf"));
    add(QStringLiteral("AppImage"), QStringLiteral("application/vnd.appimage"));
    add(QStringLiteral("Snap"), QStringLiteral("application/vnd.snap"));
    return result;
}
}

FileAssociations::FileAssociations(QWidget *parent)
    : QWidget(parent), m_form(new QFormLayout(this))
{
    m_form->setContentsMargins(0, 0, 0, 0);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
    m_form->setVerticalSpacing(qMax(m_form->verticalSpacing(), fontMetrics().height() / 2));
    m_form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    m_form->addRow(new QLabel(i18n("Reading file associations…"), this));
}

void FileAssociations::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    if (!m_started) reload();
}

void FileAssociations::reload()
{
    m_started = true;
    setEnabled(false);
    auto *watch = new QFutureWatcher<QList<Association>>(this);
    connect(watch, &QFutureWatcherBase::finished, this, [this, watch] {
        const auto rows = watch->result();
        watch->deleteLater();
        while (m_form->rowCount()) m_form->removeRow(0);
        for (const auto &row : rows) {
            auto *box = new QComboBox(this);
            box->setObjectName(row.mime);
            box->setProperty("original", row.original);
            box->setToolTip(row.mime);
            box->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
            box->setMinimumContentsLength(16);
            box->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            if (row.current.isEmpty()) box->addItem(i18n("No default application"), QString());
            for (const auto &handler : row.handlers)
                box->addItem(QIcon::fromTheme(handler.icon), handler.name, handler.id);
            box->addItem(QIcon::fromTheme(QStringLiteral("kairna")),
                         row.inherited ? i18n("Kairna (inherited)") : QStringLiteral("Kairna"), opener);
            box->setCurrentIndex(box->findData(row.current));
            box->setProperty("initial", box->currentIndex());
            if (row.original.value(0) == opener)
                box->addItem(i18n("Remove Kairna preference"), QString());
            m_form->addRow(row.label, box);
        }
        auto *reset = new QPushButton(i18n("Restore Defaults"), this);
        reset->setToolTip(i18n("Remove Kairna’s KDE overrides and discard unsaved association changes. Other preferences stay in place."));
        reset->setAutoDefault(false);
        connect(reset, &QPushButton::clicked, this, [this] {
            for (auto *box : findChildren<QComboBox *>()) {
                const bool ours = box->property("original").toStringList().value(0) == opener;
                box->setCurrentIndex(ours ? box->count() - 1 : box->property("initial").toInt());
            }
        });
        auto *actions = new QHBoxLayout;
        actions->addStretch();
        actions->addWidget(reset);
        m_form->addRow(actions);
        const auto refreshReset = [this, reset] {
            for (auto *box : findChildren<QComboBox *>()) {
                if (box->property("original").toStringList().value(0) == opener
                    || box->currentIndex() != box->property("initial").toInt()) {
                    reset->setEnabled(true);
                    return;
                }
            }
            reset->setEnabled(false);
        };
        for (auto *box : findChildren<QComboBox *>())
            connect(box, &QComboBox::currentIndexChanged, reset, refreshReset);
        refreshReset();
        setEnabled(true);
    });
    watch->setFuture(QtConcurrent::run(discover));
}

QList<FileAssociations::Change> FileAssociations::changes() const
{
    QList<Change> result;
    for (auto *box : findChildren<QComboBox *>()) {
        if (box->currentIndex() == box->property("initial").toInt()) continue;
        const auto before = box->property("original").toStringList();
        auto after = before;
        const auto id = box->currentData().toString();
        if (after.value(0) == opener) after.removeFirst();
        if (!id.isEmpty()) {
            after.removeAll(id);
            after.prepend(id);
        }
        if (before != after) result.append(Change{box->objectName(), before, after});
    }
    return result;
}

bool FileAssociations::save(const QList<Change> &changes)
{
    // KDE-specific defaults take precedence without rewriting mimeapps.list,
    // desktop registrations, removed associations or other desktops' choices.
    KConfig config(preferenceFile(), KConfig::SimpleConfig);
    auto group = config.group(defaults);
    for (const auto &change : changes)
        if (group.isEntryImmutable(change.mime) || group.readXdgListEntry(change.mime) != change.original)
            return false;
    for (const auto &change : changes) {
        if (change.replacement.isEmpty()) group.deleteEntry(change.mime);
        else group.writeXdgListEntry(change.mime, change.replacement);
    }
    return config.sync();
}
