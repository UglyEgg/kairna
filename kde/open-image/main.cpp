// SPDX-License-Identifier: GPL-3.0-or-later
#include <KLocalizedString>
#include <QApplication>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMessageBox>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include "kairna_exec.h"
#include "../../cpp/reader/imageformat.h"

class OpenImageWindow : public QDialog {
public:
    explicit OpenImageWindow(const QString &image, const QString &backend = kairna_kde::kairnaExe()) {
        setWindowTitle(i18n("Open filesystem image"));
        setMinimumWidth(440);
        auto *layout = new QVBoxLayout(this);
        status = new QLabel(i18n("Mounting %1…", QFileInfo(image).fileName()), this);
        status->setObjectName(QStringLiteral("mountStatus"));
        status->setTextFormat(Qt::PlainText);
        status->setWordWrap(true);
        layout->addWidget(status);
        progress = new QProgressBar(this);
        progress->setRange(0, 0);
        layout->addWidget(progress);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
        closeButton = buttons->button(QDialogButtonBox::Close);
        closeButton->setEnabled(false);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::close);
        layout->addWidget(buttons);
        timer.setSingleShot(true);
        connect(&timer, &QTimer::timeout, this, [this] {
            process.kill();
            fail(i18n("Mounting did not finish in time. Check the tray for the image's current state."));
        });
        connect(&process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) fail(i18n("Cannot start the Kairna backend: %1", process.errorString()));
        });
        connect(&process, &QProcess::finished, this, [this](int code, QProcess::ExitStatus exitStatus) {
            if (!busy) return;
            timer.stop();
            const auto raw = process.readAllStandardOutput();
            QJsonParseError parseError;
            const auto envelope = QJsonDocument::fromJson(raw, &parseError).object();
            if (exitStatus != QProcess::NormalExit || code != 0 || parseError.error != QJsonParseError::NoError || !envelope.value(QStringLiteral("ok")).toBool()) {
                auto message = envelope.value(QStringLiteral("error")).toObject().value(QStringLiteral("message")).toString();
                if (message.isEmpty()) message = i18n("The image could not be mounted.");
                fail(message, QString::fromUtf8(raw.left(32768)) + QString::fromUtf8(process.readAllStandardError().left(32768)));
                return;
            }
            mountpoint = envelope.value(QStringLiteral("details")).toObject().value(QStringLiteral("mountpoint")).toString();
            if (mountpoint.isEmpty() || !QFileInfo(mountpoint).isDir()) {
                fail(i18n("The backend did not return an accessible mount folder."));
                return;
            }
            progress->setRange(0, 100);
            progress->setValue(100);
            status->setText(i18n("Opening mounted volume…"));
            openFolder();
        });
        show();
        timer.start(300000);
        process.start(backend, {QStringLiteral("mount"), QFileInfo(image).absoluteFilePath()});
    }
protected:
    void reject() override { if (!busy) QDialog::reject(); }
    void closeEvent(QCloseEvent *event) override { if (busy) event->ignore(); else QDialog::closeEvent(event); }
private:
    void openFolder() {
        // Ask the file manager to show the directory. On some Plasma sessions
        // Qt's generic URL launcher accepts the request without opening it.
        const auto url = QUrl::fromLocalFile(mountpoint);
        auto message = QDBusMessage::createMethodCall(
            QStringLiteral("org.freedesktop.FileManager1"), QStringLiteral("/org/freedesktop/FileManager1"),
            QStringLiteral("org.freedesktop.FileManager1"), QStringLiteral("ShowFolders"));
        message.setArguments({QStringList{url.toString(QUrl::FullyEncoded)}, QString{}});
        auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(message, 3000), this);
        const auto finish = [this, watcher, url] {
            const bool opened = !watcher->isError();
            watcher->deleteLater();
            busy = false;
            if (opened || QDesktopServices::openUrl(url)) {
                accept();
                return;
            }
            QMessageBox::critical(this, i18n("Open mounted image"), i18n("The image is mounted at %1, but the file manager could not be opened.", mountpoint));
            reject();
        };
        if (watcher->isFinished()) finish();
        else connect(watcher, &QDBusPendingCallWatcher::finished, this, finish);
    }
    void fail(const QString &message, const QString &details = {}) {
        if (!busy) return;
        busy = false;
        timer.stop();
        progress->hide();
        status->setText(i18n("Mount failed"));
        closeButton->setEnabled(true);
        QMessageBox box(QMessageBox::Critical, i18n("Cannot mount image"), message, QMessageBox::Ok, this);
        box.setTextFormat(Qt::PlainText);
        box.setDetailedText(details);
        box.exec();
        reject();
    }
    bool busy = true;
    QString mountpoint;
    QLabel *status;
    QProgressBar *progress;
    QPushButton *closeButton;
    QProcess process;
    QTimer timer;
};
#ifndef KAIRNA_OPEN_TEST
int main(int argc, char **argv) {
    QApplication app(argc, argv);
    KLocalizedString::setApplicationDomain("kairna");
    if (app.arguments().size() != 2 || !isBrowsableImage(app.arguments().at(1))) {
        QMessageBox::critical(nullptr, i18n("Open filesystem image"), i18n("Select one local DwarFS, SquashFS, EROFS, CramFS, ISO 9660 or UDF image to open."));
        return 2;
    }
    const auto image = QFileInfo(app.arguments().at(1)).absoluteFilePath();
    QProcess query;
    QTimer deadline;
    deadline.setSingleShot(true);
    QObject::connect(&deadline, &QTimer::timeout, &query, &QProcess::kill);
    auto launch = [&](const QString &mode) {
        if (imageCapabilities(image).canMount() && (mode == QStringLiteral("mount") ||
            (mode == QStringLiteral("default") && imageCapabilities(image).defaultOpen == OpenBehavior::Mount))) {
            auto *window = new OpenImageWindow(image);
            window->setAttribute(Qt::WA_DeleteOnClose);
            return;
        }
        // A failed preference read must never implicitly mount an image.
        const auto manager = QCoreApplication::applicationDirPath() + QStringLiteral("/kairna-manager");
        if (!QProcess::startDetached(manager, {image})) {
            QMessageBox::critical(nullptr, i18n("Open filesystem image"), i18n("Could not start Kairna."));
            app.exit(1);
        } else {
            app.quit();
        }
    };
    QObject::connect(&query, &QProcess::finished, &app, [&](int code, QProcess::ExitStatus status) {
        deadline.stop();
        const auto result = QJsonDocument::fromJson(query.readAllStandardOutput()).object();
        const bool ok = status == QProcess::NormalExit && code == 0 && result.value(QStringLiteral("ok")).toBool();
        launch(ok ? result.value(QStringLiteral("details")).toObject().value(QStringLiteral("image_open")).toString(QStringLiteral("default"))
                  : QStringLiteral("utility"));
    });
    QObject::connect(&query, &QProcess::errorOccurred, &app, [&](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            deadline.stop();
            launch(QStringLiteral("utility"));
        }
    });
    QTimer::singleShot(0, &app, [&] {
        deadline.start(5000);
        query.start(kairna_kde::kairnaExe(), {QStringLiteral("config"), QStringLiteral("show"),
                                             QStringLiteral("--section"), QStringLiteral("ui")});
    });
    return app.exec();
}
#endif
