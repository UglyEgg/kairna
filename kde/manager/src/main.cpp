// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "../../../cpp/reader/imageformat.h"
#include "managerwindow.h"
#include "applicationhelp.h"
#include "operation.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QFileInfo>
#include <QIcon>

#include <KLocalizedString>
#include <KIconTheme>

int main(int argc, char **argv)
{
    KIconTheme::initTheme();
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("kairna-manager"));
    KLocalizedString::setApplicationDomain("kairna");
    app.setApplicationDisplayName(i18n("Kairna"));
    app.setDesktopFileName(QStringLiteral("quest.entropy.kairna.Manager"));
    app.setOrganizationDomain(QStringLiteral("entropy.quest"));

    QCommandLineParser parser;
    parser.setApplicationDescription(i18n("Create and manage DwarFS, SquashFS and EROFS images"));
    parser.addHelpOption();
    parser.addVersionOption();
    const QCommandLineOption standalone(QStringLiteral("standalone"), i18n("Run without Dolphin or tray integration."));
    parser.addOption(standalone);
    const QCommandLineOption compare(QStringLiteral("compare"), i18n("Compare exactly two local filesystem images."));
    parser.addOption(compare);
    parser.addPositionalArgument(QStringLiteral("images"), i18n("DwarFS, SquashFS, EROFS, CramFS, ISO 9660 or UDF files to inspect"), QStringLiteral("[images…]"));
    app.setApplicationVersion(QStringLiteral(KAIRNA_MANAGER_VERSION));
    QCommandLineOption operation(QStringLiteral("image-operation"), QString(), QStringLiteral("timeout"));
    operation.setFlags(QCommandLineOption::HiddenFromHelp);
    parser.addOption(operation);
    parser.process(app);

    if (parser.isSet(compare) && (parser.isSet(operation) || parser.positionalArguments().size() != 2)) return 2;
    const bool portable = parser.isSet(standalone);
    if (portable) {
        app.setDesktopFileName(qEnvironmentVariableIsSet("APPIMAGE")
            ? QStringLiteral("quest.entropy.kairna.Utility.AppImage")
            : QStringLiteral("quest.entropy.kairna.Utility"));
    }
    const QIcon bundledIcon(QStringLiteral(":/kairna/branding/kairna-app.svg"));
    app.setWindowIcon(portable ? bundledIcon : QIcon::fromTheme(QStringLiteral("kairna"), bundledIcon));
    if (!parser.isSet(operation)) KairnaHelp::registerApplication(portable);
    if (parser.isSet(operation)) {
        const auto args = parser.positionalArguments();
        bool ok = false;
        const int timeout = parser.value(operation).toInt(&ok);
        const bool build = args.size() >= 4 && args.first() == QLatin1String("build")
            && args.at(1) == QLatin1String("--output");
        const bool extract = args.size() == 3 && args.first() == QLatin1String("extract");
        if (portable || !ok || timeout < -1 || (!build && !extract)
            || !QFileInfo(args.at(2)).isAbsolute() || !QFileInfo(build ? args.last() : args.at(1)).isAbsolute()) return 2;
        for (int i = 3; build && i < args.size() - 1; ++i) {
            if (args.at(i) == QLatin1String("--force")) continue;
            if (args.at(i) == QLatin1String("--format")) {
                if (++i >= args.size() - 1) return 2;
                if (args.at(i) == QLatin1String("erofs")) {
                    if (i + 2 >= args.size() - 1 || args.at(i + 1) != QLatin1String("--compression")
                        || !erofsCompressionMethods().contains(args.at(i + 2))) return 2;
                    i += 2;
                    if (i + 1 < args.size() - 1 && args.at(i + 1) == QLatin1String("--erofs-level")) {
                        if (i + 4 >= args.size() - 1 || args.at(i + 3) != QLatin1String("--erofs-cluster-kib") ||
                            !parseErofsProfile(args.at(i) + QLatin1Char(':') + args.at(i + 2) + QLatin1Char(':') + args.at(i + 4)).valid()) return 2;
                        i += 4;
                    }
                } else if (args.at(i) != QLatin1String("squashfs")) return 2;
                continue;
            }
            if (args.at(i).startsWith(QLatin1String("--squash-"))) {
                if (i < 5 || args.at(i - 2) != QLatin1String("--format")
                    || args.at(i - 1) != QLatin1String("squashfs") || i + 1 >= args.size() - 1) return 2;
                if (args.at(i) == QLatin1String("--squash-profile")) {
                    if (!squashPreset(args.at(++i)).valid()) return 2;
                    continue;
                }
                if (args.at(i) != QLatin1String("--squash-codec") || i + 5 >= args.size() - 1
                    || args.at(i + 2) != QLatin1String("--squash-level")
                    || args.at(i + 4) != QLatin1String("--squash-block-kib")) return 2;
                bool levelOk, blockOk;
                const SquashSettings settings{args.at(i + 1), args.at(i + 3).toInt(&levelOk),
                                              args.at(i + 5).toInt(&blockOk)};
                if (!levelOk || !blockOk || !settings.valid()) return 2;
                i += 5;
                continue;
            }
            if (args.at(i) != QLatin1String("--mkdwarfs-arg") || ++i >= args.size() - 1) return 2;
        }
        ImageOperation::start(args, timeout, true);
        return app.exec();
    }
    DwarfsManagerWindow window(nullptr, portable ? DwarfsManagerWindow::Mode::Standalone
                                                  : DwarfsManagerWindow::Mode::Integrated);
    const auto paths = parser.positionalArguments();
    window.openImages(paths);
    window.show();
    if (parser.isSet(compare)) {
        window.compareImages(QFileInfo(paths.first()).absoluteFilePath(), QFileInfo(paths.last()).absoluteFilePath());
    }
    return app.exec();
}
