// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "settingsdialog.h"
#include "fileassociations.h"
#include <QFutureWatcher>
#include <QtConcurrentRun>
#include "../../../cpp/reader/imageformat.h"
#include <QLineEdit>
#include <QMessageBox>
#include "extractiondestination.h"

#include "backendquery.h"
#include "profileeditordialog.h"
#include "traysettings.h"

#include <KLocalizedString>

#include <KMessageWidget>
#include <KPageWidgetItem>

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QAction>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QVBoxLayout>
#include <QWidget>

namespace {

QWidget* pageWithForm(const QString& description, QFormLayout** formOut, QWidget* parent)
{
    auto* page = new QWidget(parent);
    auto* layout = new QVBoxLayout(page);
    auto* intro = new QLabel(description, page);
    intro->setWordWrap(true);
    layout->addWidget(intro);
    auto* form = new QFormLayout();
    form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
    form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    layout->addLayout(form);
    layout->addStretch(1);
    *formOut = form;
    return page;
}

QString profileLabel(const QString& name)
{
    if (name == QStringLiteral("@balanced"))
        return i18n("Balanced (built in)");
    if (name == QStringLiteral("@fast"))
        return i18n("Faster creation (built in)");
    if (name == QStringLiteral("@max"))
        return i18n("Smaller image (built in)");
    if (name == QStringLiteral("@git"))
        return i18n("Git repositories (built in)");
    return name;
}

} // namespace

SettingsDialog::SettingsDialog(QWidget* parent)
    : KPageDialog(parent)
{
    setWindowTitle(i18n("Kairna Settings"));
    setFaceType(KPageDialog::List);
    setStandardButtons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    setMinimumSize(660, 480);
    resize(740, 620);

    auto* settingsHeader = new QWidget(this);
    auto* settingsHeaderLayout = new QVBoxLayout(settingsHeader);
    settingsHeaderLayout->setContentsMargins(0, 0, 0, 0);
    settingsHeaderLayout->setSpacing(6);

    m_message = new KMessageWidget(settingsHeader);
    m_message->setMessageType(KMessageWidget::Error);
    m_message->setTextFormat(Qt::PlainText);
    m_message->setWordWrap(true);
    m_message->setObjectName(QStringLiteral("settingsStatus"));
    m_retry = new QAction(i18n("Reload settings"), m_message);
    m_retry->setObjectName(QStringLiteral("settingsRetryAction"));
    m_message->addAction(m_retry);
    connect(m_retry, &QAction::triggered, this, [this] { loadSettings(m_ready); });
    m_message->setCloseButtonVisible(true);
    m_message->hide();
    settingsHeaderLayout->addWidget(m_message);

    auto* advancedRow = new QWidget(settingsHeader);
    auto* advancedRowLayout = new QHBoxLayout(advancedRow);
    advancedRowLayout->setContentsMargins(0, 0, 0, 0);
    advancedRowLayout->addStretch(1);
    m_advancedUser = new QCheckBox(i18n("Advanced User"), advancedRow);
    m_advancedUser->setObjectName(QStringLiteral("settingsAdvancedUserToggle"));
    m_advancedUser->setToolTip(i18n("Show custom profiles, diagnostic controls, and compression settings."));
    advancedRowLayout->addWidget(m_advancedUser);
    settingsHeaderLayout->addWidget(advancedRow);
    layout()->setMenuBar(settingsHeader);

    QFormLayout* generalForm = nullptr;
    auto* general = pageWithForm(
        i18n("Choose which folders and images to remember."),
        &generalForm,
        this);
    m_openAfterMount = new QCheckBox(i18n("Open the volume in Dolphin after mounting"), general);
    generalForm->addRow(QString(), m_openAfterMount);
    m_rememberDestination = new QCheckBox(i18n("Remember the last extraction folder"), general);
    m_rememberDestination->setObjectName(QStringLiteral("rememberExtractionFolder"));
    m_rememberDestination->setToolTip(i18n("Use the last folder chosen in Dolphin or Kairna. Turn off to forget it."));
    generalForm->addRow(QString(), m_rememberDestination);
    m_recentLimit = new QSpinBox(general);
    m_recentLimit->setToolTip(i18n("Turning this off also clears integrity check history."));
    m_recentLimit->setRange(0, 9);
    m_recentLimit->setSpecialValueText(i18n("Off"));
    m_recentLimit->setSuffix(i18n(" images"));
    generalForm->addRow(i18n("Recent images:"), m_recentLimit);
    auto* generalItem = addPage(general, i18n("General"));
    generalItem->setIcon(QIcon::fromTheme(QStringLiteral("preferences-system")));

    QFormLayout *assocForm = nullptr;
    auto *associations = pageWithForm(
        i18n("Choose which application opens each file type in KDE. Kairna inspects AppImage and Snap packages without running them."),
        &assocForm, this);
    m_associations = new FileAssociations(associations);
    assocForm->addRow(m_associations);
    m_imageOpen = new QComboBox(associations);
    m_imageOpen->setObjectName(QStringLiteral("imageOpen"));
    m_imageOpen->addItem(i18n("By format (mount DwarFS, browse other images)"), QStringLiteral("default"));
    m_imageOpen->addItem(i18n("Browse in Kairna"), QStringLiteral("utility"));
    m_imageOpen->addItem(i18n("Mount supported images in Dolphin"), QStringLiteral("mount"));
    m_imageOpen->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    assocForm->addRow(i18n("When opening an image:"), m_imageOpen);
    // Handler discovery completes after the dialog has been laid out.
    // Preserve native row heights even when the available page is short.
    auto *scroll = new QScrollArea(this);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setWidget(associations);
    associations->setAutoFillBackground(false);
    scroll->viewport()->setAutoFillBackground(false);
    auto *assocItem = addPage(scroll, i18n("File Associations"));
    assocItem->setIcon(QIcon::fromTheme(QStringLiteral("preferences-desktop-filetype-association")));

    QFormLayout* creationForm = nullptr;
    auto* creation = pageWithForm(
        i18n("Choose a default for each format. Enable advanced settings to manage saved profiles."),
        &creationForm,
        this);
    m_recommendationGoal = new QComboBox(creation);
    m_recommendationGoal->setObjectName(QStringLiteral("creationPriority"));
    m_recommendationGoal->addItem(i18n("Balanced (recommended)"), QStringLiteral("balanced"));
    m_recommendationGoal->addItem(i18n("Smallest image"), QStringLiteral("smallest"));
    m_recommendationGoal->addItem(i18n("Faster browsing"), QStringLiteral("fastest-browse"));
    m_recommendationGoal->addItem(i18n("Fastest creation"), QStringLiteral("fast-build"));
    creationForm->addRow(i18n("DwarFS priority:"), m_recommendationGoal);
    m_recommendationDescription = new QLabel(creation);
    m_recommendationDescription->setObjectName(QStringLiteral("creationPriorityDescription"));
    m_recommendationDescription->setWordWrap(true);
    creationForm->addRow(QString(), m_recommendationDescription);

    m_profileControls = new QWidget(creation);
    m_profileControls->setObjectName(QStringLiteral("advancedCreationControls"));
    auto* profileForm = new QFormLayout(m_profileControls);
    profileForm->setContentsMargins(0, 0, 0, 0);
    profileForm->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
    m_useCustomProfile = new QCheckBox(i18n("Use a custom compression profile"), m_profileControls);
    m_useCustomProfile->setObjectName(QStringLiteral("useCustomProfile"));
    profileForm->addRow(QString(), m_useCustomProfile);
    m_defaultProfile = new QComboBox(m_profileControls);
    profileForm->addRow(i18n("Profile:"), m_defaultProfile);
    m_manageProfiles = new QPushButton(i18n("Manage DwarFS Profiles…"), m_profileControls);
    m_manageProfiles->setIcon(QIcon::fromTheme(QStringLiteral("document-edit")));
    m_manageProfiles->setToolTip(i18n("Create a starting point or tune the exact DwarFS controls."));
    profileForm->addRow(QString(), m_manageProfiles);
    creationForm->addRow(QString(), m_profileControls);
    m_squashDefault = new QComboBox(creation);
    m_squashDefault->setObjectName(QStringLiteral("squashDefault"));
    creationForm->addRow(i18n("SquashFS default:"), m_squashDefault);
    m_manageSquash = new QPushButton(i18n("Manage SquashFS Profiles…"), creation);
    m_manageSquash->setObjectName(QStringLiteral("manageSquashProfiles"));
    m_manageSquash->setIcon(QIcon::fromTheme(QStringLiteral("document-edit")));
    creationForm->addRow(QString(), m_manageSquash);
    connect(m_manageSquash, &QPushButton::clicked, this, [this] { openCompressionEditor(false); });
    m_erofsDefault = new QComboBox(creation);
    m_erofsDefault->setObjectName(QStringLiteral("erofsDefault"));
    creationForm->addRow(i18n("EROFS default:"), m_erofsDefault);
    m_manageErofs = new QPushButton(i18n("Manage EROFS Profiles…"), creation);
    m_manageErofs->setObjectName(QStringLiteral("manageErofsProfiles"));
    m_manageErofs->setIcon(QIcon::fromTheme(QStringLiteral("document-edit")));
    creationForm->addRow(QString(), m_manageErofs);
    connect(m_manageErofs, &QPushButton::clicked, this, [this] { openCompressionEditor(true); });
    auto* creationItem = addPage(creation, i18n("Image Creation"));
    creationItem->setIcon(QIcon::fromTheme(QStringLiteral("drive-harddisk")));

    auto* diagnostics = new QWidget(this);
    auto* diagnosticsLayout = new QVBoxLayout(diagnostics);
    auto* diagnosticsIntro = new QLabel(
        i18n("Control how long Kairna waits for operations before reporting a timeout."),
        diagnostics);
    diagnosticsIntro->setWordWrap(true);
    diagnosticsLayout->addWidget(diagnosticsIntro);
    m_diagnosticHint = new QLabel(
        i18n("Enable Advanced User above to change diagnostic controls."),
        diagnostics);
    m_diagnosticHint->setWordWrap(true);
    diagnosticsLayout->addWidget(m_diagnosticHint);
    m_diagnosticControls = new QWidget(diagnostics);
    m_diagnosticControls->setObjectName(QStringLiteral("advancedDiagnosticControls"));
    auto* diagnosticsForm = new QFormLayout(m_diagnosticControls);
    diagnosticsForm->setContentsMargins(0, 0, 0, 0);
    diagnosticsForm->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
    diagnosticsForm->setRowWrapPolicy(QFormLayout::WrapLongRows);
    m_commandTimeout = new QDoubleSpinBox(m_diagnosticControls);
    m_commandTimeout->setDecimals(3);
    m_commandTimeout->setRange(0, 4294967.295);
    m_commandTimeout->setSingleStep(1.0);
    m_commandTimeout->setSpecialValueText(i18n("No timeout"));
    m_commandTimeout->setSuffix(i18n(" seconds"));
    diagnosticsForm->addRow(i18n("Normal operations:"), m_commandTimeout);
    m_buildTimeout = new QDoubleSpinBox(m_diagnosticControls);
    m_buildTimeout->setDecimals(3);
    m_buildTimeout->setRange(0, 4294967.295);
    m_buildTimeout->setSingleStep(1.0);
    m_buildTimeout->setSpecialValueText(i18n("No timeout"));
    m_buildTimeout->setSuffix(i18n(" seconds"));
    diagnosticsForm->addRow(i18n("Image creation:"), m_buildTimeout);
    diagnosticsLayout->addWidget(m_diagnosticControls);
    diagnosticsLayout->addStretch(1);
    auto* diagnosticsItem = addPage(diagnostics, i18n("Diagnostics"));
    diagnosticsItem->setIcon(QIcon::fromTheme(QStringLiteral("preferences-other")));

    m_backendPages = {general, associations, creation, diagnostics};
    m_openAfterMount->setObjectName(QStringLiteral("openAfterMount"));
    m_recentLimit->setObjectName(QStringLiteral("recentImageLimit"));
    m_defaultProfile->setObjectName(QStringLiteral("defaultCreationProfile"));
    m_commandTimeout->setObjectName(QStringLiteral("commandTimeout"));
    m_buildTimeout->setObjectName(QStringLiteral("buildTimeout"));
    connect(m_defaultProfile, &QComboBox::currentIndexChanged, this, &SettingsDialog::updateCreationControls);
    connect(m_recommendationGoal, &QComboBox::currentIndexChanged, this, &SettingsDialog::updateCreationControls);
    connect(m_advancedUser, &QCheckBox::toggled, this, &SettingsDialog::updateCreationControls);
    connect(m_useCustomProfile, &QCheckBox::toggled, this, &SettingsDialog::updateCreationControls);
    connect(m_manageProfiles, &QPushButton::clicked, this, &SettingsDialog::openProfileEditor);
    updateCreationControls();
    loadSettings();
}

void SettingsDialog::setBusy(bool busy, const QString &message)
{
    m_busy = busy;
    for (auto *page : m_backendPages) page->setEnabled(m_ready && !busy);
    m_advancedUser->setEnabled(m_ready && !busy);
    m_retry->setEnabled(!busy);
    if (!message.isEmpty()) {
        m_message->setMessageType(KMessageWidget::Information);
        m_message->setText(message);
        m_message->animatedShow();
    }
    updateCreationControls();
}

void SettingsDialog::loadSettings(bool preserveEdits)
{
    if (m_busy) return;
    delete m_queryContext;
    m_queryContext = new QObject(this);
    auto *context = m_queryContext;
    setBusy(true, i18n("Loading settings…"));
    dwarfsplugin::BackendQuery::json(context, {QStringLiteral("config"), QStringLiteral("show")},
        [this, context, preserveEdits](const dwarfsplugin::BackendReply &reply) {
        const auto config = reply.envelope.details;
        const auto ui = config.value(QStringLiteral("ui"));
        const auto creation = config.value(QStringLiteral("creation"));
        kairna_kde::UiConfig parsed;
        const QJsonObject envelope{{QStringLiteral("ok"), reply.ok}, {QStringLiteral("details"), ui}};
        const auto values = creation.toObject();
        const auto mode = values.value(QStringLiteral("default_mode"));
        const auto profile = values.value(QStringLiteral("default_profile"));
        const auto goal = values.value(QStringLiteral("recommendation_goal"));
        const bool valid = reply.ok && ui.isObject() && creation.isObject()
            && kairna_kde::parseUiConfig(QJsonDocument(envelope).toJson(), &parsed)
            && mode.isString() && (mode == QJsonValue(QStringLiteral("recommend")) || mode == QJsonValue(QStringLiteral("profile")))
            && ui.toObject().value(QStringLiteral("command_timeout_ms")).toDouble() <= 4294967295.0
            && ui.toObject().value(QStringLiteral("build_timeout_ms")).toDouble() <= 4294967295.0
            && profile.isString() && !profile.toString().isEmpty() && goal.isString()
            && m_recommendationGoal->findData(goal.toString()) >= 0;
        if (!valid) {
            m_needsReload = true;
            setBusy(false);
            showError(reply.ok ? i18n("The settings response is invalid. Reload settings to try again.") : reply.error);
            return;
        }
        dwarfsplugin::BackendQuery::json(context,
            {QStringLiteral("config"), QStringLiteral("mkdwarfs-profiles"), QStringLiteral("list"), QStringLiteral("--all")},
            [this, config, preserveEdits](const dwarfsplugin::BackendReply &profiles) {
            const auto ui = config.value(QStringLiteral("ui")).toObject();
            const auto creation = config.value(QStringLiteral("creation")).toObject();
            const auto selection = preserveEdits ? m_defaultProfile->currentData().toString()
                : creation.value(QStringLiteral("default_profile")).toString();
            if (!profiles.ok || !applyProfiles(profiles.envelope.details, selection)) {
                m_needsReload = true;
                setBusy(false);
                showError(profiles.ok ? i18n("The compression profile list is invalid. Reload settings to try again.") : profiles.error);
                return;
            }
            const auto openKey = ui.value(QStringLiteral("image_open")).toString(QStringLiteral("default"));
            m_imageOpen->setProperty("loadedMode", openKey);
            const auto savedKey = config.value(QStringLiteral("squashfs")).toObject()
                .value(QStringLiteral("default_profile")).toString(QStringLiteral("balanced"));
            m_squashDefault->setProperty("loadedProfile", savedKey);
            const auto selectionKey = preserveEdits ? m_squashDefault->currentData().toString() : savedKey;
            m_squashDefault->clear();
            m_squashDefault->addItem(i18n("Automatic"), QStringLiteral("auto"));
            m_squashDefault->addItem(i18n("Balanced"), QStringLiteral("balanced"));
            m_squashDefault->addItem(i18n("Faster access"), QStringLiteral("fast"));
            m_squashDefault->addItem(i18n("Smaller image"), QStringLiteral("small"));
            m_squashProfiles = config.value(QStringLiteral("squash_profiles")).toObject();
            for (const auto &name : m_squashProfiles.keys())
                m_squashDefault->addItem(i18n("Saved: %1", name), QStringLiteral("saved:%1").arg(name));
            const int selected = m_squashDefault->findData(selectionKey);
            m_squashDefault->setCurrentIndex(selected < 0 ? 1 : selected);
            const auto erofsKey = config.value(QStringLiteral("erofs")).toObject()
                .value(QStringLiteral("default_profile")).toString(QStringLiteral("fast"));
            m_erofsDefault->setProperty("loadedProfile", erofsKey);
            const auto choice = preserveEdits ? m_erofsDefault->currentData().toString() : erofsKey;
            m_erofsDefault->clear();
            m_erofsDefault->addItem(i18n("Faster access (LZ4)"), QStringLiteral("fast"));
            m_erofsDefault->addItem(i18n("Balanced (Zstandard)"), QStringLiteral("balanced"));
            m_erofsDefault->addItem(i18n("Smaller image (Zstandard)"), QStringLiteral("small"));
            m_erofsDefault->addItem(i18n("Automatic"), QStringLiteral("auto"));
            m_erofsProfiles = config.value(QStringLiteral("erofs_profiles")).toObject();
            for (const auto &name : m_erofsProfiles.keys())
                m_erofsDefault->addItem(i18n("Saved: %1", name), QStringLiteral("saved:%1").arg(name));
            m_erofsDefault->setCurrentIndex(qMax(0, m_erofsDefault->findData(choice)));
            if (!preserveEdits) {
                m_imageOpen->setCurrentIndex(qMax(0, m_imageOpen->findData(openKey)));
                m_openAfterMount->setChecked(ui.value(QStringLiteral("open_after_mount")).toBool());
                m_rememberDestination->setChecked(kairna_kde::ExtractionDestination().enabled());
                m_recentLimit->setValue(kairna_tray::recentlyMountedLimit());
                m_commandTimeout->setValue(ui.value(QStringLiteral("command_timeout_ms")).toDouble() / 1000.0);
                m_buildTimeout->setValue(ui.value(QStringLiteral("build_timeout_ms")).toDouble() / 1000.0);
                const bool profileMode = creation.value(QStringLiteral("default_mode")).toString() == QLatin1String("profile");
                m_advancedUser->setChecked(kairna_tray::advancedUserEnabled() || profileMode);
                m_useCustomProfile->setChecked(profileMode);
                m_recommendationGoal->setCurrentIndex(m_recommendationGoal->findData(creation.value(QStringLiteral("recommendation_goal")).toString()));
            }
            m_ready = true;
            m_needsReload = false;
            setBusy(false);
            m_message->animatedHide();
            if (preserveEdits) {
                QStringList differences;
                if (openKey != m_imageOpen->currentData().toString())
                    differences.append(i18n("Opening images: %1", openKey));
                if (erofsKey != m_erofsDefault->currentData().toString())
                    differences.append(i18n("EROFS default: %1", erofsKey));
                if (savedKey != m_squashDefault->currentData().toString())
                    differences.append(i18n("SquashFS default: %1", savedKey));
                if (ui.value(QStringLiteral("open_after_mount")).toBool() != m_openAfterMount->isChecked())
                    differences.append(i18n("Open after mounting: %1", ui.value(QStringLiteral("open_after_mount")).toBool() ? i18n("On") : i18n("Off")));
                const auto timeoutText = [](double ms) { return ms == 0 ? i18n("No timeout") : i18n("%1 seconds", QString::number(ms / 1000.0, 'f', 3)); };
                if (ui.value(QStringLiteral("command_timeout_ms")).toDouble() != qRound64(m_commandTimeout->value() * 1000.0))
                    differences.append(i18n("Normal operation timeout: %1", timeoutText(ui.value(QStringLiteral("command_timeout_ms")).toDouble())));
                if (ui.value(QStringLiteral("build_timeout_ms")).toDouble() != qRound64(m_buildTimeout->value() * 1000.0))
                    differences.append(i18n("Creation timeout: %1", timeoutText(ui.value(QStringLiteral("build_timeout_ms")).toDouble())));
                const auto draftMode = m_advancedUser->isChecked() && m_useCustomProfile->isChecked() ? QStringLiteral("profile") : QStringLiteral("recommend");
                if (creation.value(QStringLiteral("default_mode")).toString() != draftMode
                    || creation.value(QStringLiteral("default_profile")).toString() != m_defaultProfile->currentData().toString()
                    || creation.value(QStringLiteral("recommendation_goal")).toString() != m_recommendationGoal->currentData().toString()) {
                    differences.append(creation.value(QStringLiteral("default_mode")).toString() == QLatin1String("profile")
                        ? i18n("Compression profile: %1", creation.value(QStringLiteral("default_profile")).toString())
                        : i18n("Automatic compression: %1", m_recommendationGoal->itemText(m_recommendationGoal->findData(creation.value(QStringLiteral("recommendation_goal")).toString()))));
                }
                m_message->setMessageType(differences.isEmpty() ? KMessageWidget::Information : KMessageWidget::Warning);
                m_message->setText(differences.isEmpty()
                    ? i18n("Saved image behavior and creation settings match your changes. Review the history and Advanced User preferences, then Save to confirm all settings.")
                    : i18n("Saved settings differ from your changes. Your edits are still shown; Save will apply them.\nSaved values:\n%1", differences.join(QLatin1Char('\n'))));
                m_message->animatedShow();
            }
            if (m_advancedUser->isChecked() && m_useCustomProfile->isChecked() && !m_profiles.contains(selection))
                showError(i18n("The selected compression profile is unavailable. Choose another profile or turn off custom compression."));
        });
    });
}

bool SettingsDialog::applyProfiles(const QJsonObject &details, const QString &selection)
{
    const auto list = details.value(QStringLiteral("profiles"));
    if (!list.isArray()) return false;
    QStringList names{QStringLiteral("default")};
    for (const auto &item : list.toArray()) {
        if (!item.isString() || item.toString().isEmpty()) return false;
        if (!names.contains(item.toString())) names.append(item.toString());
    }
    m_profiles = names;
    m_defaultProfile->clear();
    for (const auto &name : names)
        m_defaultProfile->addItem(name == QLatin1String("default") ? i18n("DwarFS defaults") : profileLabel(name), name);
    if (!names.contains(selection))
        m_defaultProfile->addItem(i18n("%1 (unavailable)", selection), selection);
    m_defaultProfile->setCurrentIndex(m_defaultProfile->findData(selection));
    return true;
}

void SettingsDialog::loadProfiles(const QString &selectedProfile)
{
    if (m_busy) return;
    delete m_queryContext;
    m_queryContext = new QObject(this);
    setBusy(true, i18n("Loading compression profiles…"));
    dwarfsplugin::BackendQuery::json(m_queryContext,
        {QStringLiteral("config"), QStringLiteral("mkdwarfs-profiles"), QStringLiteral("list"), QStringLiteral("--all")},
        [this, selectedProfile](const dwarfsplugin::BackendReply &reply) {
        if (!reply.ok || !applyProfiles(reply.envelope.details, selectedProfile)) {
            m_needsReload = true;
            setBusy(false);
            showError(reply.ok ? i18n("The compression profile list is invalid. Reload settings to try again.") : reply.error);
            return;
        }
        setBusy(false);
        m_message->animatedHide();
        if (!m_profiles.contains(selectedProfile)) showError(i18n("The selected compression profile is unavailable. Choose another profile."));
    });
}

void SettingsDialog::openCompressionEditor(bool erofs)
{
    auto *defaults = erofs ? m_erofsDefault : m_squashDefault;
    const auto saved = erofs ? m_erofsProfiles : m_squashProfiles;
    const auto title = erofs ? i18n("EROFS Profiles") : i18n("SquashFS Profiles");
    QDialog dialog(this);
    dialog.setWindowTitle(title);
    auto *form = new QFormLayout(&dialog);
    auto *profiles = new QComboBox(&dialog);
    profiles->addItem(i18n("New profile…"), QString());
    for (const auto &key : saved.keys())
        profiles->addItem(key, key);
    form->addRow(i18n("Profile:"), profiles);
    auto *name = new QLineEdit(&dialog);
    name->setMaxLength(48);
    form->addRow(i18n("Name:"), name);
    auto *codec = new QComboBox(&dialog);
    for (const auto &method : (erofs ? erofsCompressionMethods() : squashCompressionMethods()))
        codec->addItem(method.toUpper(), method);
    form->addRow(i18n("Compression:"), codec);
    auto *level = new QSpinBox(&dialog);
    form->addRow(i18n("Level:"), level);
    auto *block = new QComboBox(&dialog);
    const QList<int> sizes = erofs ? QList<int>{4, 8, 16, 32, 64} : QList<int>{64, 128, 256, 512, 1024};
    for (int size : sizes)
        block->addItem(i18n("%1 KiB", size), size);
    form->addRow(erofs ? i18n("Cluster size:") : i18n("Block size:"), block);
    if (erofs) block->setToolTip(i18n("Larger clusters can improve compression but require more work for small reads."));
    auto *hint = new QLabel(i18n("Saved changes apply immediately. Choose the default separately in Settings."), &dialog);
    hint->setWordWrap(true);
    form->addRow(hint);
    auto *actions = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    auto *remove = actions->addButton(i18n("Remove"), QDialogButtonBox::DestructiveRole);
    form->addRow(actions);
    const auto updateLevel = [=] {
        const auto method = codec->currentData().toString();
        if (erofs) {
            const int max = ErofsSettings::maxLevel(method);
            level->setRange(0, max);
            level->setValue(ErofsSettings::defaultLevel(method));
            form->setRowVisible(level, max > 0);
            const bool compressed = method != QLatin1String("none");
            form->setRowVisible(block, compressed);
            if (!compressed) block->setCurrentIndex(0);
            return;
        }
        level->setRange(method == QLatin1String("zstd") || method == QLatin1String("gzip") ? 1 : 0,
                        method == QLatin1String("zstd") ? 22 : method == QLatin1String("lz4") ? 1 : 9);
        level->setValue(squashDefaultLevel(method));
    };
    const auto populate = [=] {
        const auto key = profiles->currentData().toString();
        name->setText(key);
        name->setReadOnly(!key.isEmpty());
        const bool active = !key.isEmpty() && defaults->property("loadedProfile").toString() == QStringLiteral("saved:") + key;
        remove->setEnabled(!key.isEmpty() && !active);
        remove->setToolTip(active ? i18n("Save a different default before removing this profile.") : QString());
        auto apply = [&](const auto &value, int size) {
            codec->setCurrentIndex(codec->findData(value.codec));
            updateLevel();
            level->setValue(value.level);
            block->setCurrentIndex(block->findData(size));
        };
        if (erofs) {
            auto value = key.isEmpty() ? erofsPreset(defaults->currentData().toString())
                                       : parseErofsProfile(saved.value(key).toString());
            if (!value.valid()) value = erofsPreset(QStringLiteral("fast"));
            apply(value, value.clusterKiB);
        } else {
            auto value = key.isEmpty() ? squashPreset(defaults->currentData().toString())
                                       : parseSquashProfile(saved.value(key).toString());
            if (!value.valid()) value = squashPreset(QStringLiteral("balanced"));
            apply(value, value.blockKiB);
        }
    };
    connect(codec, &QComboBox::currentIndexChanged, &dialog, updateLevel);
    connect(profiles, &QComboBox::currentIndexChanged, &dialog, populate);
    connect(name, &QLineEdit::textChanged, &dialog, [=] {
        actions->button(QDialogButtonBox::Save)->setEnabled(!name->text().trimmed().isEmpty());
    });
    const auto current = defaults->currentData().toString();
    if (current.startsWith(QLatin1String("saved:")))
        profiles->setCurrentIndex(qMax(0, profiles->findData(current.mid(6))));
    populate();
    actions->button(QDialogButtonBox::Save)->setEnabled(!name->text().trimmed().isEmpty());
    connect(actions, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    const auto submit = [=, &dialog](bool deleting) {
        const auto key = name->text().trimmed();
        if (deleting && QMessageBox::question(&dialog, i18n("Remove Profile"),
                i18n("Remove “%1” from your saved profiles?", key), QMessageBox::Yes | QMessageBox::No,
                QMessageBox::No) != QMessageBox::Yes) return;
        auto value = QStringLiteral("%1:%2:%3").arg(codec->currentData().toString())
                         .arg(level->value()).arg(block->currentData().toInt());
        if (deleting) value = QStringLiteral("remove");
        else if (profiles->currentIndex() > 0)
            value = QStringLiteral("edit:") + saved.value(key).toString() + QLatin1Char(':') + value;
        dialog.setEnabled(false);
        dwarfsplugin::BackendQuery::json(&dialog, {QStringLiteral("config"), QStringLiteral("set"),
            (erofs ? QStringLiteral("erofs_profiles.") : QStringLiteral("squash_profiles.")) + key, value}, [&dialog, title](const dwarfsplugin::BackendReply &reply) {
            dialog.setEnabled(true);
            if (reply.ok) dialog.accept();
            else QMessageBox::warning(&dialog, title, reply.error);
        });
    };
    connect(actions, &QDialogButtonBox::accepted, &dialog, [submit] { submit(false); });
    connect(remove, &QPushButton::clicked, &dialog, [submit] { submit(true); });
    if (dialog.exec() == QDialog::Accepted) loadSettings(true);
}

void SettingsDialog::openProfileEditor()
{
    const QString previousSelection = m_defaultProfile->currentData().toString();
    QString selected = previousSelection;
    if (selected == QStringLiteral("default") || selected.startsWith(QLatin1Char('@')))
        selected.clear();

    dwarfsplugin::ProfileEditorDialog editor(this, selected);
    const int dialogResult = editor.exec();
    const auto result = editor.result();
    loadProfiles(dialogResult == QDialog::Accepted && result.saved
        ? result.profileName
        : previousSelection);
}

void SettingsDialog::saveSettings()
{
    if (!m_ready || m_busy || m_needsReload) return;
    QStringList arguments{
        QStringLiteral("config"), QStringLiteral("set"),
        QStringLiteral("ui.open_after_mount"), m_openAfterMount->isChecked() ? QStringLiteral("true") : QStringLiteral("false"),
        QStringLiteral("ui.command_timeout_ms"), QString::number(qRound64(m_commandTimeout->value() * 1000.0)),
        QStringLiteral("ui.build_timeout_ms"), QString::number(qRound64(m_buildTimeout->value() * 1000.0)),
        QStringLiteral("creation.default_mode"), m_advancedUser->isChecked() && m_useCustomProfile->isChecked() ? QStringLiteral("profile") : QStringLiteral("recommend"),
        QStringLiteral("creation.default_profile"), m_defaultProfile->currentData().toString(),
        QStringLiteral("creation.recommendation_goal"), m_recommendationGoal->currentData().toString()};
    if (m_imageOpen->currentData() != m_imageOpen->property("loadedMode"))
        arguments << QStringLiteral("ui.image_open") << m_imageOpen->currentData().toString();
    if (m_erofsDefault->currentData() != m_erofsDefault->property("loadedProfile"))
        arguments << QStringLiteral("erofs.default_profile") << m_erofsDefault->currentData().toString();
    if (m_squashDefault->currentData() != m_squashDefault->property("loadedProfile"))
        arguments << QStringLiteral("squashfs.default_profile") << m_squashDefault->currentData().toString();
    QJsonObject expected;
    for (int i = 2; i < arguments.size(); i += 2) {
        const auto &key = arguments[i];
        if (key == QLatin1String("ui.open_after_mount")) expected.insert(key, arguments[i + 1] == QLatin1String("true"));
        else if (key.endsWith(QLatin1String("_ms"))) expected.insert(key, arguments[i + 1].toLongLong());
        else expected.insert(key, arguments[i + 1]);
    }
    const bool remember = m_rememberDestination->isChecked();
    const int recent = m_recentLimit->value();
    const bool advanced = m_advancedUser->isChecked();
    delete m_queryContext;
    m_queryContext = new QObject(this);
    setBusy(true, i18n("Saving settings…"));
    dwarfsplugin::BackendQuery::json(m_queryContext, arguments,
        [this, expected, recent, advanced, remember](const dwarfsplugin::BackendReply &reply) {
        if (!reply.ok || reply.envelope.details.value(QStringLiteral("preferences")) != QJsonValue(expected)) {
            const auto kind = reply.envelope.error.kind;
            m_needsReload = reply.ok || (kind != QLatin1String("busy") && kind != QLatin1String("spawn")
                && kind != QLatin1String("Usage") && kind != QLatin1String("LockBusy"));
            setBusy(false);
            showError(m_needsReload
                ? i18n("The settings save could not be confirmed. Changes may have been saved. Reload settings to check before saving again.\n%1", reply.error)
                : reply.error);
            return;
        }
        setBusy(false);
        if (!kairna_kde::setRecentImageLimit(recent)) {
            showError(i18n("Image behavior and creation defaults were saved, but the history limit could not be saved. Your changes are still shown."));
            return;
        }
        if (!kairna_tray::setAdvancedUserEnabled(advanced)) {
            showError(i18n("Image behavior and history settings were saved, but the Advanced User preference could not be saved. Your changes are still shown."));
            return;
        }
        if (!kairna_kde::ExtractionDestination().setEnabled(remember)) {
            showError(i18n("Other settings were saved, but the extraction folder preference could not be saved."));
            return;
        }
        const auto edits = m_associations->changes();
        if (edits.isEmpty()) {
            KPageDialog::accept();
            return;
        }
        setBusy(true, i18n("Saving file associations…"));
        auto *watch = new QFutureWatcher<bool>(this);
        connect(watch, &QFutureWatcherBase::finished, this, [this, watch] {
            watch->deleteLater();
            setBusy(false);
            if (watch->result()) {
                KPageDialog::accept();
                return;
            }
            m_associations->reload();
            showError(i18n("Other settings were saved. KDE file associations changed or could not be saved. Review the reloaded choices."));
        });
        watch->setFuture(QtConcurrent::run([edits] { return FileAssociations::save(edits); }));
    });
}

void SettingsDialog::accept()
{
    if (buttonBox()->button(QDialogButtonBox::Ok)->isEnabled()) saveSettings();
}

void SettingsDialog::showError(const QString& message)
{
    m_message->setMessageType(KMessageWidget::Error);
    m_message->setText(message);
    m_message->animatedShow();
}

void SettingsDialog::updateCreationControls()
{
    const bool advanced = m_advancedUser->isChecked();
    const bool profileMode = advanced && m_useCustomProfile->isChecked();
    const bool usable = m_ready && !m_busy;
    buttonBox()->button(QDialogButtonBox::Ok)->setEnabled(usable && !m_needsReload
        && (!profileMode || m_profiles.contains(m_defaultProfile->currentData().toString())));
    m_imageOpen->setEnabled(usable);
    m_erofsDefault->setEnabled(usable);
    m_manageErofs->setVisible(advanced);
    m_manageErofs->setEnabled(usable && advanced);
    m_squashDefault->setEnabled(usable);
    m_profileControls->setVisible(advanced);
    m_defaultProfile->setEnabled(usable && profileMode);
    m_manageSquash->setVisible(advanced);
    m_manageSquash->setEnabled(usable && advanced);
    m_manageProfiles->setEnabled(usable && advanced);
    m_recommendationGoal->setEnabled(usable && !profileMode);
    m_diagnosticControls->setVisible(advanced);
    m_diagnosticHint->setVisible(!advanced);

    const QString goal = m_recommendationGoal->currentData().toString();
    if (goal == QStringLiteral("smallest"))
        m_recommendationDescription->setText(i18n("Spend more time creating the image to use less storage."));
    else if (goal == QStringLiteral("fastest-browse"))
        m_recommendationDescription->setText(i18n("Favor quick browsing and opening files inside the image."));
    else if (goal == QStringLiteral("fast-build"))
        m_recommendationDescription->setText(i18n("Create the image sooner, even if the file is larger."));
    else
        m_recommendationDescription->setText(i18n("Balance creation time, image size, and browsing speed for everyday use."));
}
