// SPDX-License-Identifier: GPL-3.0-or-later
#include "traydbus.h"
#include <KJob>
#include <QDBusVirtualObject>
#include <KAbstractFileItemActionPlugin>
#include <KFileItem>
#include <KFileItemListProperties>
#include <KPluginFactory>
#include <QApplication>
#include <QFile>
#include <QMessageBox>
#include <QMenu>
#include <QElapsedTimer>
#include <QPluginLoader>
#include <QProgressDialog>
#include <QPushButton>
#include <QPointer>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest>

class MountRecorder final : public QDBusVirtualObject {
public:
    QStringList requests;
    QString introspect(const QString &) const override { return {}; }
    bool handleMessage(const QDBusMessage &message, const QDBusConnection &bus) override
    {
        if (message.interface() != QLatin1String(dwarfsplugin::kMountsDbusInterface)) return false;
        if (message.member() == QLatin1String("Mount"))
            requests.append(message.arguments().value(0).toString());
        else if (message.member() != QLatin1String("ListMounts"))
            return false;
        return bus.send(message.createReply(QStringLiteral(R"({"ok":true,"details":{"mounts":[]}})")));
    }
};

class ActionRecoveryTest final : public QObject {
    Q_OBJECT
private Q_SLOTS:
    void actionsRecoverAfterTemporaryBackendFailure() { checkRecovery(false); }
    void actionsRecoverAfterBackendTimeout() { checkRecovery(true); }

private:
    void checkRecovery(bool stalled)
    {
        QCOMPARE(qEnvironmentVariableIntValue("KAIRNA_TEST_BUS"), 1);
        MountRecorder recorder;
        auto bus = QDBusConnection::sessionBus();
        const auto service = QString::fromLatin1(dwarfsplugin::kTrayDbusService);
        const auto path = QString::fromLatin1(dwarfsplugin::kMountsDbusPath);
        QVERIFY(bus.registerVirtualObject(path, &recorder));
        QVERIFY(bus.registerService(service));
        const auto unregister = qScopeGuard([&] {
            bus.unregisterService(service);
            bus.unregisterObject(path);
        });
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto executable = directory.filePath(QStringLiteral("backend"));
        QFile backend(executable);
        QVERIFY(backend.open(QIODevice::WriteOnly));
        backend.write(R"PY(#!/usr/bin/python3
import json, sys, time
from pathlib import Path
root=Path(sys.argv[0]).parent
if sys.argv[1:]==['tools','schema']:
    with (root/'calls').open('a') as calls: calls.write('schema\n')
    if not (root/'ready').exists():
        if (root/'stall').exists():
            (root/'started').touch()
            time.sleep(30)
        sys.exit(9)
    print(json.dumps(dict(ok=True, details=dict(tools=[]))))
elif sys.argv[1:]==['config','show','--section','ui']:
    (root/'preparing').touch()
    for _ in range(500):
        if (root/'resume').exists(): break
        time.sleep(.02)
    else: sys.exit(10)
    print(json.dumps(dict(ok=True, details=dict(command_timeout_ms=300000,build_timeout_ms=0,open_after_mount=True))))
else:
    print(json.dumps(dict(ok=True, details={})))
)PY");
        backend.close();
        QVERIFY(backend.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
        if (stalled) {
            QFile marker(directory.filePath(QStringLiteral("stall")));
            QVERIFY(marker.open(QIODevice::WriteOnly));
        }
        const auto original = qgetenv("KAIRNA_BIN");
        qputenv("KAIRNA_BIN", executable.toUtf8());
        const auto restore = qScopeGuard([original] { if (original.isNull()) qunsetenv("KAIRNA_BIN"); else qputenv("KAIRNA_BIN", original); });
        QFile image(directory.filePath(QStringLiteral("sample.dwarfs")));
        QVERIFY(image.open(QIODevice::WriteOnly));
        image.write("DWARFS");
        image.close();
        QPluginLoader loader(QStringLiteral(KAIRNA_ACTION_PLUGIN));
        auto *factory = qobject_cast<KPluginFactory *>(loader.instance());
        QVERIFY2(factory, qPrintable(loader.errorString()));
        QWidget parent;
        auto *plugin = factory->create<KAbstractFileItemActionPlugin>(&parent);
        QVERIFY(plugin);
        const KFileItemListProperties selection(KFileItemList{KFileItem(QUrl::fromLocalFile(image.fileName()))});
        int dialogs = 0;
        QTimer dismiss;
        connect(&dismiss, &QTimer::timeout, &dismiss, [&] {
            for (auto *widget : QApplication::topLevelWidgets()) {
                if (auto *message = qobject_cast<QMessageBox *>(widget); message && message->isVisible()) {
                    ++dialogs;
                    message->accept();
                }
            }
        });
        dismiss.start(10);
        QElapsedTimer elapsed; elapsed.start();
        const auto actions = plugin->actions(selection, &parent);
        QVERIFY(elapsed.elapsed() < 100);
        QCOMPARE(actions.size(), 1);
        auto *menu = actions.first()->menu();
        QVERIFY(menu);
        auto *mount = menu->findChild<QAction *>(QStringLiteral("mountImageAction"));
        QVERIFY(mount);
        auto *status = menu->actions().at(menu->actions().size() - 2);
        auto *retry = menu->actions().last();
        QVERIFY(!mount->isEnabled());
        // BackendQuery allows five seconds before reporting a timeout.
        // Keep the synchronous menu budget independent of that deadline.
        QTRY_VERIFY_WITH_TIMEOUT(retry->isVisible(), 8000);
        if (stalled) {
            QVERIFY(QFile::exists(directory.filePath(QStringLiteral("started"))));
            QVERIFY(elapsed.elapsed() >= 4500);
        }
        QVERIFY(status->isVisible());
        QCOMPARE(status->text(), QStringLiteral("Kairna actions unavailable"));
        QCOMPARE(dialogs, 0);
        QFile ready(directory.filePath(QStringLiteral("ready")));
        QVERIFY(ready.open(QIODevice::WriteOnly)); ready.close();
        retry->trigger();
        QVERIFY(!mount->isEnabled());
        QTRY_VERIFY_WITH_TIMEOUT(mount->isEnabled(), 3000);
        QVERIFY(!status->isVisible()); QVERIFY(!retry->isVisible());
        QCOMPARE(dialogs, 0);
        if (stalled) return;
        // Invoked actions show delayed, cancellable settings preparation.
        mount->trigger();
        QPointer<QProgressDialog> preparation;
        QTRY_VERIFY_WITH_TIMEOUT((preparation = parent.findChild<QProgressDialog *>()) && preparation->isVisible(), 3000);
        auto *cancel = preparation->findChild<QPushButton *>();
        QVERIFY(cancel);
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(directory.filePath(QStringLiteral("preparing"))), 1000);
        QPointer<KJob> settings = preparation->findChild<KJob *>();
        QVERIFY(settings);
        cancel->click();
        QTRY_VERIFY_WITH_TIMEOUT(preparation.isNull(), 1000);
        QFile resume(directory.filePath(QStringLiteral("resume")));
        QVERIFY(resume.open(QIODevice::WriteOnly));
        resume.close();
        QTRY_VERIFY_WITH_TIMEOUT(settings.isNull(), 3000);
        QVERIFY(recorder.requests.isEmpty());
        // A subsequent uncancelled request must reach the same observer exactly once.
        mount->trigger();
        QTRY_COMPARE_WITH_TIMEOUT(recorder.requests.size(), 1, 3000);
        QTRY_VERIFY_WITH_TIMEOUT(!parent.findChild<KJob *>(), 3000);
        QCOMPARE(recorder.requests, QStringList{image.fileName()});
        QCOMPARE(dialogs, 0); // Cancellation must not dispatch a mount or show an error.
        QVERIFY(ready.remove());
        const auto reopened = plugin->actions(selection, &parent);
        auto *newMenu = reopened.first()->menu();
        QTRY_VERIFY_WITH_TIMEOUT(newMenu->actions().last()->isVisible(), 8000);
        QVERIFY(!newMenu->findChild<QAction *>(QStringLiteral("mountImageAction"))->isEnabled());
        QFile calls(directory.filePath(QStringLiteral("calls")));
        QVERIFY(calls.open(QIODevice::ReadOnly));
        QCOMPARE(calls.readAll().count('\n'), 3);
        // Hosts may clear a still-open menu before a pending query completes.
        const auto cleared = plugin->actions(selection, &parent);
        QPointer<KJob> query = cleared.first()->menu()->findChild<KJob *>();
        QVERIFY(query);
        cleared.first()->menu()->clear();
        QTRY_VERIFY_WITH_TIMEOUT(query.isNull(), 8000);
        QCOMPARE(recorder.requests.size(), 1);
        QCOMPARE(dialogs, 0);
    }
};
QTEST_MAIN(ActionRecoveryTest)
#include "tst_actionrecovery.moc"
