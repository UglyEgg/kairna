// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QStringList>
#include <QWidget>

class QFormLayout;

class FileAssociations final : public QWidget
{
public:
    explicit FileAssociations(QWidget *parent);
    struct Change {
        QString mime;
        QStringList original;
        QStringList replacement;
    };
    QList<Change> changes() const;
    static bool save(const QList<Change> &changes);
    void reload();

protected:
    void showEvent(QShowEvent *event) override;

private:
    QFormLayout *m_form;
    bool m_started = false;
};
