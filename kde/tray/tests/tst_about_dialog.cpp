// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "applicationhelp.h"

#include <KAboutApplicationDialog>
#include <KAboutData>
#include <KLocalizedString>
#include <QComboBox>
#include <QLabel>
#include <QMenu>
#include <QTextBrowser>
#include <QtTest>

class AboutDialogTest final : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase()
    {
        KLocalizedString::setApplicationDomain("kairna");
        QCoreApplication::setApplicationName(QStringLiteral("kairna-tray"));
        QCoreApplication::setApplicationVersion(QStringLiteral(KAIRNA_TRAY_VERSION));
        QGuiApplication::setDesktopFileName(QStringLiteral("kairna-tray"));
        KairnaHelp::registerApplication(false);
        QCOMPARE(QGuiApplication::desktopFileName(), QStringLiteral("kairna-tray"));
        QCOMPARE(KAboutData::applicationData().components().size(), 3);
    }

    void localHelp_data()
    {
        QTest::addColumn<bool>("standalone");
        QTest::newRow("native") << false;
        QTest::newRow("standalone") << true;
    }

    void localHelp()
    {
        QFETCH(bool, standalone);
        QWidget owner;
        auto *menu = KairnaHelp::menu(&owner, standalone);
        auto *handbook = owner.findChild<QAction *>(QStringLiteral("handbookAction"));
        auto *changes = owner.findChild<QAction *>(QStringLiteral("whatsNewAction"));
        auto *about = owner.findChild<QAction *>(QStringLiteral("aboutAction"));
        QVERIFY(handbook && changes && about);
        QVERIFY(menu->actions().contains(changes));
        QVERIFY(handbook->shortcuts().contains(QKeySequence(Qt::Key_F1)));
        handbook->trigger();
        auto *book = owner.findChild<QTextBrowser *>(QStringLiteral("handbookBrowser"));
        QVERIFY(book && book->isVisible());
        QVERIFY(book->toPlainText().contains(QStringLiteral("EROFS")));
        QCOMPARE(book->toPlainText().contains(i18n("Open in Dolphin")), !standalone);
        auto *topics = owner.findChild<QComboBox *>();
        QVERIFY(topics && topics->count() >= 6);
        QVERIFY(owner.findChild<QLabel *>(QStringLiteral("backendVersion"))->isHidden());
        handbook->trigger();
        QCOMPARE(owner.findChildren<QTextBrowser *>().size(), 1);

        changes->trigger();
        QFile canonical(QStringLiteral(KAIRNA_TEST_CHANGELOG));
        QVERIFY(canonical.open(QIODevice::ReadOnly));
        QFile embedded(QStringLiteral(":/kairna/CHANGELOG.md"));
        QVERIFY(embedded.open(QIODevice::ReadOnly));
        const auto markdown = canonical.readAll();
        QCOMPARE(embedded.readAll(), markdown);
        QTextBrowser expected;
        expected.setMarkdown(QString::fromUtf8(markdown));
        auto *browser = owner.findChild<QTextBrowser *>(QStringLiteral("changeLogBrowser"));
        QVERIFY(browser && browser->isVisible() && browser->isReadOnly());
        QCOMPARE(browser->toPlainText(), expected.toPlainText());
        about->trigger();
        QTRY_VERIFY(owner.findChild<KAboutApplicationDialog *>() != nullptr);
    }
};

QTEST_MAIN(AboutDialogTest)
#include "tst_about_dialog.moc"
