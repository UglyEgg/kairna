// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "applicationhelp.h"
#include "backendquery.h"

#include <KAboutApplicationDialog>
#include <KAboutData>
#include <KColorUtils>
#include <KHelpMenu>
#include <KLocalizedString>

#include <QApplication>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QPainter>
#include <QUrl>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QComboBox>
#include <QLabel>
#include <QMenu>
#include <QPointer>
#include <QScrollArea>
#include <QTabWidget>
#include <QSet>
#include <QPushButton>
#include <QTextBrowser>
#include <QVBoxLayout>
#include <utility>

namespace {
KAboutData metadata(bool standalone, bool forDialog = false)
{
    KAboutData data(QCoreApplication::applicationName(), i18n("Kairna"), QCoreApplication::applicationVersion(),
        standalone ? i18n("Create and browse filesystem images, extract files and inspect application packages.")
                   : i18n("Create, browse and mount filesystem images, extract files and inspect application packages."),
        KAboutLicense::GPL_V3, i18n("© 2026 Richard Majewski"),
        i18n("Kairna is an independent project for KDE Plasma.<br>Released under the GNU GPL, version 3 or later."),
        QStringLiteral("https://kairna.entropy.quest/"));
    data.setLicense(KAboutLicense::GPL_V3, KAboutLicense::OrLaterVersions);
    data.setOrganizationDomain("entropy.quest");
    data.setDesktopFileName(QGuiApplication::desktopFileName());
    data.setProgramLogo(QApplication::windowIcon().pixmap(64, 64));
    data.setBugAddress("https://github.com/UglyEgg/kairna/issues");
    // Keep the author in application metadata. The dialog carries the same
    // credit on About, without generating a separate single-author page.
    if (forDialog)
        data.setCopyrightStatement(i18n("© 2026 Richard Majewski · Design, development and maintenance"));
    else
        data.addAuthor(QStringLiteral("Richard Majewski"), i18n("Design, development and maintenance"));
    const QString dwarfs = QStringLiteral("https://github.com/mhx/dwarfs");
    const QString squash = QStringLiteral("https://github.com/AgentD/squashfs-tools-ng");
    const QString erofs = QStringLiteral("https://github.com/erofs/erofs-utils");
    data.addComponent(QStringLiteral("DwarFS"), i18n("DwarFS images"), QStringLiteral("0.15.10"), dwarfs);
    data.addComponent(QStringLiteral("libsquashfs"), i18n("SquashFS images"), QStringLiteral("1.3.2"), squash);
    data.addComponent(QStringLiteral("erofs-utils"), i18n("EROFS images"), QStringLiteral("1.9.4"), erofs);
    data.addComponent(QStringLiteral("libisofs"), i18n("ISO 9660 images, including Rock Ridge, Joliet and zisofs"), {},
                      QStringLiteral("https://dev.lovelyhq.com/libburnia/libisofs"));
    data.addComponent(QStringLiteral("libudfread"), i18n("UDF disc images"), {},
                      QStringLiteral("https://code.videolan.org/videolan/libudfread"));
    data.addComponent(QStringLiteral("zlib"), i18n("Decompression for Kairna’s CramFS reader"), {},
                      QStringLiteral("https://zlib.net/"));
    data.addComponent(QStringLiteral("CramFS"), i18n("Linux filesystem format • Kairna’s built-in v2 reader"), {},
                      QStringLiteral("https://docs.kernel.org/filesystems/cramfs.html"));
    data.addComponent(QStringLiteral("AppImage"), i18n("Package format • Type 2 inspection using libsquashfs"), {},
                      QStringLiteral("https://appimage.org/"));
    data.addComponent(QStringLiteral("Snap"), i18n("Package format • Inspection using libsquashfs and libyaml"), {},
                      QStringLiteral("https://snapcraft.io/"));
    data.addComponent(QStringLiteral("libyaml"), i18n("Snap package metadata"), {},
                      QStringLiteral("https://pyyaml.org/wiki/LibYAML"));
    data.addCredit(i18n("Marcus Holland-Moritz and contributors"), QStringLiteral("DwarFS"), {}, dwarfs);
    data.addCredit(i18n("squashfs-tools-ng contributors"), i18n("SquashFS support through libsquashfs"), {}, squash);
    data.addCredit(i18n("erofs-utils contributors"), i18n("EROFS support"), {}, erofs);
    data.addCredit(i18n("KDE contributors"), i18n("KDE Frameworks and desktop integration"), {}, QStringLiteral("https://kde.org/"));
    data.addCredit(i18n("Qt contributors"), i18n("Application framework"), {}, QStringLiteral("https://www.qt.io/"));
    data.addCredit(QStringLiteral("OpenAI Codex"), i18n("Assistance with Kairna artwork"));
    return data;
}

QString handbook(bool standalone, QComboBox *topics)
{
    QString html;
    auto topic = [&html, topics](const QString &id, const QString &title, const QString &text) {
        topics->addItem(title, id);
        html += QStringLiteral("<h2><a name=\"%1\"></a>%2</h2><p>%3</p>").arg(id, title.toHtmlEscaped(), text.toHtmlEscaped());
    };
    topic(QStringLiteral("browse"), i18n("Find a file"),
          i18n("Choose File → Open Image and select a DwarFS, SquashFS, self-contained EROFS, CramFS, ISO 9660 or UDF image. Open Files to browse folders. Choose Image → Find in Image to search by name. Select a photo or text file and press Space to preview it."));
    topic(QStringLiteral("packages"), i18n("Inspect an application package"),
          i18n("Open a Type 2 AppImage or Snap package in Kairna to browse or extract files without running or installing the application. Snap permissions in Overview are declarations. Kairna does not verify the publisher or grant access. Packages cannot be mounted or created."));
    topic(QStringLiteral("nested"), i18n("Browse an image inside a disc image"),
          i18n("Kairna reads zisofs compressed files automatically. In Files, double-click a DwarFS, SquashFS or EROFS image. Kairna copies just that image to temporary storage (up to 8 GiB). Close the window to remove the copy and return to the disc image."));
    topic(QStringLiteral("size"), i18n("Understand image sizes"),
          i18n("Overview compares the image size with the original files. Size Map shows sizes before compression. It counts each hard-linked name and excludes symbolic link targets."));
    topic(QStringLiteral("extract"), i18n("Extract files"),
          i18n("In Files, select the files or folders you need and choose Extract Selected. To copy everything, choose Extract All. Pick a destination. Kairna creates a new folder there, keeping the original paths. Existing folders stay unchanged."));
    if (standalone) {
        topic(QStringLiteral("access"), i18n("Using the standalone edition"),
              i18n("Use the file picker to grant access to images and folders. To mount images or add actions to Dolphin, install the native package for your distribution."));
    } else {
        topic(QStringLiteral("associations"), i18n("Choose default applications"),
              i18n("Open Settings → File Associations in Kairna or the tray. Choose an application for each file type and select OK. Restore Defaults removes Kairna’s KDE overrides. You can still inspect files in Dolphin when another application opens them."));
        topic(QStringLiteral("access"), i18n("Open in Dolphin"),
              i18n("Choose Browse Image in Dolphin to look inside without mounting. Choose Mount to make a read-only folder available to other applications. This also works with CramFS, ISO 9660 and UDF images. It appears in Dolphin’s Places. Close files using the image before choosing Unmount in Kairna."));
    }
    topic(QStringLiteral("create"), i18n("Create an image"),
          i18n("Choose File → Create Image, select one source folder, then save the image outside that folder. To measure the size first, enable the measurement option under More Options and choose Preview. This builds a temporary image and can take as long as creation."));
    topic(QStringLiteral("formats"), i18n("Choose a format"),
          i18n("Choose a format your device can read. DwarFS can save space when files share content. SquashFS and EROFS offer presets for faster access or smaller images. Kairna opens self-contained EROFS images without external data devices. Creation omits extended attributes and access control lists, so keep a separate system backup."));
    topic(QStringLiteral("verify"), i18n("Check or compare images"),
          i18n("Use Verify to check readability. Choose Image → Compare With to compare two images. Select Verify Contents to find changes even when file sizes and dates match."));
    if (!standalone || !QFileInfo::exists(QStringLiteral("/.flatpak-info"))) {
        topic(QStringLiteral("checksums"), i18n("Check extracted files"),
              i18n("Use Image → Checksums to export file hashes or check extracted files against a trusted list. Only files named in the list are checked."));
    }
    topic(QStringLiteral("support"), i18n("Get help"),
          i18n("If an image cannot be opened, check that it is still available and that you can read it. For a bug report, include the format, steps to reproduce and version information. Remove personal paths and private filenames before sharing."));
    return html;
}

class MountainBanner final : public QWidget {
public:
    explicit MountainBanner(QWidget *parent) : QWidget(parent)
    {
        setFixedHeight(82);
        setObjectName(QStringLiteral("mountainBanner"));
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(247, 188, 73));
        painter.drawEllipse(QPointF(width() * 0.61, height() * 0.34), 12.0, 12.0);
        painter.scale(width() / 400.0, height() / 100.0);
        const auto ridge = [&](const QColor &color, const QPolygonF &path) {
            QLinearGradient fade(0, 30, 0, 99);
            fade.setColorAt(0, color);
            fade.setColorAt(1, palette().window().color());
            painter.setBrush(fade);
            painter.drawPolygon(path);
        };
        ridge(QColor(135, 222, 218), {{0,87}, {58,67}, {96,40}, {126,56}, {191,11}, {222,42},
                                      {254,56}, {302,37}, {354,73}, {400,87}, {400,100}, {0,100}});
        ridge(QColor(86, 159, 207), {{0,91}, {87,68}, {122,76}, {174,49}, {207,37}, {242,68},
                                     {265,61}, {282,68}, {316,57}, {400,92}, {400,100}, {0,100}});
        ridge(QColor(61, 97, 173), {{0,97}, {88,80}, {114,63}, {153,76}, {201,61}, {232,72},
                                    {274,80}, {331,72}, {400,96}, {400,100}, {0,100}});
    }
};

QWidget *overview(bool standalone)
{
    auto *scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setBackgroundRole(QPalette::Window);
    auto *page = new QWidget;
    page->setBackgroundRole(QPalette::Window);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(18, 15, 18, 15);
    layout->setSpacing(0);
    layout->addWidget(new MountainBanner(page));
    layout->addSpacing(6);
    auto *title = new QLabel(i18n("Filesystem images for KDE Plasma"), page);
    auto font = title->font();
    font.setBold(true);
    if (font.pointSizeF() > 0) font.setPointSizeF(font.pointSizeF() * 1.25);
    title->setFont(font);
    title->setAlignment(Qt::AlignCenter);
    title->setWordWrap(true);
    layout->addWidget(title);
    layout->addSpacing(4);

    const auto capability = [&](const QString &icon, const QString &heading, const QString &formats) {
        layout->addStretch();
        auto *row = new QHBoxLayout;
        row->setSpacing(12);
        auto *symbol = new QLabel(page);
        symbol->setPixmap(QIcon::fromTheme(icon).pixmap(24, 24));
        row->addWidget(symbol);
        auto *description = new QVBoxLayout;
        description->setSpacing(2);
        auto *name = new QLabel(heading, page);
        auto bold = name->font();
        bold.setBold(true);
        name->setFont(bold);
        name->setWordWrap(true);
        description->addWidget(name);
        auto *detail = new QLabel(formats, page);
        detail->setWordWrap(true);
        description->addWidget(detail);
        row->addLayout(description, 1);
        layout->addLayout(row);
    };
    capability(QStringLiteral("drive-harddisk"),
               standalone ? i18n("Create, browse and extract") : i18n("Create, browse and mount"),
               i18n("DwarFS, SquashFS and EROFS"));
    capability(QStringLiteral("media-optical"),
               standalone ? i18n("Browse and extract") : i18n("Browse and mount read-only"),
               i18n("ISO 9660, UDF and CramFS"));
    capability(QStringLiteral("package-x-generic"), i18n("Inspect without running"),
               i18n("AppImage and Snap packages"));

    layout->addStretch();
    auto *rule = new QFrame(page);
    rule->setFrameShape(QFrame::HLine);
    rule->setFrameShadow(QFrame::Sunken);
    layout->addWidget(rule);
    layout->addSpacing(13);
    auto *credit = new QLabel(i18n("© 2026 Richard Majewski · Design and development"), page);
    credit->setWordWrap(true);
    layout->addWidget(credit);
    layout->addSpacing(7);
    auto *links = new QLabel(QStringLiteral("<a href='site'>%1</a> &nbsp; · &nbsp; <a href='license'>%2</a>")
        .arg(i18n("Project website").toHtmlEscaped(), i18n("GNU GPL v3 or later").toHtmlEscaped()), page);
    links->setObjectName(QStringLiteral("aboutLinks"));
    links->setWordWrap(true);
    links->setTextInteractionFlags(Qt::TextBrowserInteraction);
    QObject::connect(links, &QLabel::linkActivated, page, [page](const QString &target) {
        const auto data = KAboutData::applicationData();
        if (target == QLatin1String("site")) {
            QDesktopServices::openUrl(QUrl(data.homepage()));
        } else if (target == QLatin1String("license")) {
            QDialog dialog(page);
            dialog.setWindowTitle(i18n("GNU GPL v3 or later"));
            auto *box = new QVBoxLayout(&dialog);
            auto *license = new QTextBrowser(&dialog);
            license->setPlainText(data.licenses().first().text());
            box->addWidget(license);
            auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
            QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
            box->addWidget(buttons);
            dialog.resize(620, 490);
            dialog.exec();
        }
    });
    layout->addWidget(links);
    scroll->setWidget(page);
    return scroll;
}

// Qt resolves rich-text links from the application palette, even when
// the containing dialog overrides QPalette::Link. Keep the original HTML
// so a change of color scheme can also restore the theme's own link color.
class AboutLinks final : public QObject {
public:
    explicit AboutLinks(QWidget *dialog) : QObject(dialog)
    {
        for (auto *label : dialog->findChildren<QLabel *>()) {
            if (label->text().contains(QStringLiteral("<a href=")))
                m_labels.append({label, label->text()});
        }
        refresh();
        dialog->installEventFilter(this);
    }

private:
    void refresh()
    {
        const auto palette = QApplication::palette();
        const auto background = palette.window().color();
        const auto link = palette.link().color();
        QString style;
        for (int step = 1; step <= 10 && KColorUtils::contrastRatio(link, background) < 4.5; ++step) {
            const auto color = KColorUtils::mix(link, palette.windowText().color(), step / 10.0);
            if (KColorUtils::contrastRatio(color, background) >= 4.5 || step == 10) {
                style = QStringLiteral("<style>a { color: %1; }</style>").arg(color.name());
                break;
            }
        }
        for (const auto &[label, html] : std::as_const(m_labels)) {
            if (label) label->setText(style + html);
        }
    }

    bool eventFilter(QObject *, QEvent *event) override
    {
        if (event->type() == QEvent::ApplicationPaletteChange) refresh();
        return false;
    }

    QList<std::pair<QPointer<QLabel>, QString>> m_labels;
};

QDialog *reader(QWidget *owner, bool standalone, bool changes)
{
    auto *dialog = new QDialog(owner);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(changes ? i18n("What’s New in Kairna") : i18n("Kairna Handbook"));
    auto *layout = new QVBoxLayout(dialog);
    auto *text = new QTextBrowser(dialog);
    text->setAccessibleName(dialog->windowTitle());
    text->setOpenLinks(false);
    layout->addWidget(text);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, dialog);
    if (changes) {
        text->setObjectName(QStringLiteral("changeLogBrowser"));
        QFile file(QStringLiteral(":/kairna/CHANGELOG.md"));
        if (file.open(QIODevice::ReadOnly)) text->setMarkdown(QString::fromUtf8(file.readAll()));
        else text->setPlainText(i18n("The release history is unavailable."));
    } else {
        text->setObjectName(QStringLiteral("handbookBrowser"));
        auto *topics = new QComboBox(dialog);
        topics->setAccessibleName(i18n("Handbook topic"));
        text->setHtml(handbook(standalone, topics));
        topics->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        topics->setMinimumContentsLength(14);
        layout->insertWidget(0, topics);
        QWidget::setTabOrder(topics, text);
        topics->setFocus();
        QObject::connect(topics, &QComboBox::activated, text, [text, topics](int index) {
            text->scrollToAnchor(topics->itemData(index).toString());
        });

        // Query the command only when requested. Opening Help must never start a job.
        auto *version = new QLabel(dialog);
        version->setObjectName(QStringLiteral("backendVersion"));
        version->setTextFormat(Qt::PlainText);
        version->setWordWrap(true);
        version->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
        version->hide();
        layout->addWidget(version);
        auto *check = buttons->addButton(i18n("Version Information"), QDialogButtonBox::ActionRole);
        QWidget::setTabOrder(text, version);
        QWidget::setTabOrder(version, check);
        QWidget::setTabOrder(check, buttons->button(QDialogButtonBox::Close));
        QObject::connect(check, &QPushButton::clicked, dialog, [dialog, version, check, standalone] {
            check->setEnabled(false);
            version->setText(i18n("Checking…"));
            version->show();
            dwarfsplugin::BackendQuery::text(dialog, {QStringLiteral("--version")},
                [version, check, standalone](const dwarfsplugin::BackendReply &reply) {
                    const auto line = reply.text.section(QLatin1Char('\n'), 0, 0).trimmed();
                    auto details = i18n("Command-line tool: %1", reply.ok && !line.isEmpty() ? line : i18n("Unavailable"));
                    if (!standalone) {
                        details += QLatin1Char('\n') + i18n("Tray: %1 · Dolphin integration: %2 · D-Bus interface: %3",
                            QStringLiteral(KAIRNA_TRAY_VERSION), QStringLiteral(KAIRNA_PLUGIN_VERSION), KAIRNA_DBUS_API_MAJOR);
                    }
                    version->setText(details);
                    check->setEnabled(true);
                    check->setText(i18n("Check Again"));
                });
        });
    }
    layout->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::close);
    dialog->resize(620, 490);
    if (changes) text->setFocus();
    return dialog;
}
}

void KairnaHelp::registerApplication(bool standalone)
{
    KAboutData::setApplicationData(metadata(standalone));
}

static void openAbout(QWidget *owner, bool standalone)
{
    static QPointer<KAboutApplicationDialog> about;
    if (!about) {
        about = new KAboutApplicationDialog(metadata(standalone, true), owner);
        about->setAttribute(Qt::WA_DeleteOnClose);
        if (auto *tabs = about->findChild<QTabWidget *>(); tabs && tabs->count()) {
            const auto caption = tabs->tabText(0);
            auto *original = tabs->widget(0);
            tabs->removeTab(0);
            original->deleteLater();
            tabs->insertTab(0, overview(standalone), caption);
            tabs->setCurrentIndex(0);
            for (int i = 0; i < tabs->count(); ++i) {
                auto *page = tabs->widget(i);
                auto areas = page->findChildren<QScrollArea *>();
                if (auto *area = qobject_cast<QScrollArea *>(page)) areas.prepend(area);
                for (auto *area : areas) {
                    if (area->accessibleName().isEmpty()) area->setAccessibleName(tabs->tabText(i));
                }
            }
        }
        new AboutLinks(about);
    }
    about->show();
    about->raise();
    about->activateWindow();
}

void KairnaHelp::showAbout(QWidget *owner)
{
    openAbout(owner, false);
}

QMenu *KairnaHelp::menu(QWidget *owner, bool standalone)
{
    auto *help = new KHelpMenu(owner, metadata(standalone));
    QObject::connect(help, &KHelpMenu::showAboutApplication, owner, [owner, standalone] { openAbout(owner, standalone); });
    auto *menu = help->menu();
    for (const auto id : {KHelpMenu::menuWhatsThis, KHelpMenu::menuDonate}) {
        if (auto *action = help->action(id)) action->setVisible(false);
    }
    if (auto *language = help->action(KHelpMenu::menuSwitchLanguage)) {
        auto translations = KLocalizedString::availableApplicationTranslations();
        translations.remove(QStringLiteral("en_US"));
        if (translations.isEmpty()) language->setVisible(false);
    }
    if (auto *about = help->action(KHelpMenu::menuAboutApp)) {
        about->setObjectName(QStringLiteral("aboutAction"));
        about->setIcon(QApplication::windowIcon());
    }
    auto bindReader = [owner, standalone](QAction *action, bool changes) {
        QObject::connect(action, &QAction::triggered, owner,
            [owner, standalone, changes, window = QPointer<QDialog>()]() mutable {
                if (!window) window = reader(owner, standalone, changes);
                window->show();
                window->raise();
                window->activateWindow();
            });
    };
    if (auto *contents = help->action(KHelpMenu::menuHelpContents)) {
        // The handbook is embedded, including in editions without KHelpCenter.
        QObject::disconnect(contents, &QAction::triggered, nullptr, nullptr);
        contents->setObjectName(QStringLiteral("handbookAction"));
        bindReader(contents, false);
        auto *changes = new QAction(QIcon::fromTheme(QStringLiteral("view-history")), i18n("What’s New in Kairna"), owner);
        changes->setObjectName(QStringLiteral("whatsNewAction"));
        menu->insertAction(menu->actions().value(menu->actions().indexOf(contents) + 1), changes);
        bindReader(changes, true);
    }
    return menu;
}
