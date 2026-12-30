// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "../../../cpp/reader/imageformat.h"
#include "builddialog.h"
#include <QComboBox>
#include <QInputDialog>

#include "bannerwidget.h"
#include "kairnajob.h"
#include "kairnajson.h"
#include "backendquery.h"
#include "logging.h"
#include "recommendation.h"
#include "../../common/uipresentation.h"

#include <KLocalizedString>

#include <QCheckBox>
#include <functional>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QFormLayout>
#include <QIcon>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QSizePolicy>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

namespace dwarfsplugin {

namespace {

struct CreationDefaults {
    QString mode;
    QString profile;
    QString goal;
};

bool parseCreationDefaults(const QJsonObject &details, CreationDefaults *out)
{
    const auto mode = details.value(QStringLiteral("default_mode"));
    const auto profile = details.value(QStringLiteral("default_profile"));
    const auto goal = details.value(QStringLiteral("recommendation_goal"));
    if (!mode.isString() || !profile.isString() || !goal.isString()) return false;
    if (mode == QJsonValue(QStringLiteral("profile")) && profile.toString().isEmpty()) return false;
    if (mode != QJsonValue(QStringLiteral("profile")) && mode != QJsonValue(QStringLiteral("recommend"))) return false;
    const auto goalName = goal.toString();
    if (goalName != QLatin1String("balanced") && goalName != QLatin1String("smallest")
        && goalName != QLatin1String("fastest-browse") && goalName != QLatin1String("fast-build")) return false;
    *out = {mode.toString(), profile.toString(), goalName};
    return true;
}

bool parseProfileArgs(const QJsonObject &details, QStringList *out)
{
    const auto profile = details.value(QStringLiteral("profile"));
    const auto args = profile.toObject().value(QStringLiteral("args"));
    if (!profile.isObject() || !args.isArray()) return false;
    QStringList parsed;
    for (const auto &arg : args.toArray()) {
        if (!arg.isString()) return false;
        parsed.append(arg.toString());
    }
    *out = parsed;
    return true;
}

bool validCreationSchema(const QJsonValue &schema)
{
    const auto categories = schema.toObject().value(QStringLiteral("categories"));
    if (!schema.isObject() || !categories.isArray() || categories.toArray().isEmpty()) return false;
    bool hasOptions = false;
    for (const auto &category : categories.toArray()) {
        const auto object = category.toObject();
        const auto options = object.value(QStringLiteral("options"));
        if (!category.isObject() || !object.value(QStringLiteral("name")).isString() || !options.isArray()) return false;
        for (const auto &option : options.toArray()) {
            const auto fields = option.toObject();
            if (!option.isObject() || !fields.value(QStringLiteral("opt")).isString()
                || fields.value(QStringLiteral("opt")).toString().isEmpty()
                || !fields.value(QStringLiteral("label")).isString() || !fields.value(QStringLiteral("kind")).isString()) return false;
            hasOptions = true;
        }
    }
    return hasOptions;
}

QString goalLabel(const QString &goal)
{
    if (goal == QStringLiteral("smallest"))
        return i18n("Smallest image");
    if (goal == QStringLiteral("fastest-browse"))
        return i18n("Fastest browsing");
    if (goal == QStringLiteral("fast-build"))
        return i18n("Fastest creation");
    return i18n("Balanced");
}

QString sampleDescription(const QJsonObject &data)
{
    const auto bytes = data.value(QStringLiteral("sampled_bytes")).toInt(-1);
    const auto files = data.value(QStringLiteral("sampled_files")).toInt(-1);
    const auto fast = data.value(QStringLiteral("fast_bytes")).toInt(-1);
    const auto balanced = data.value(QStringLiteral("balanced_bytes")).toInt(-1);
    const auto partial = data.value(QStringLiteral("partial"));
    if (data.value(QStringLiteral("schema")).toString() != QLatin1String("kairna.sample.v1")
        || !partial.isBool() || bytes < 0 || bytes > 8 * 1024 * 1024 || files < 0 || files > 64
        || fast < 0 || fast > bytes || balanced < 0 || balanced > bytes
        || (bytes > 0 && (!files || !fast || !balanced))) {
        return i18n("The compression test was unavailable. You can still create or measure the image.");
    }
    if (!bytes && partial.toBool())
        return i18n("No readable sample was available. You can still measure the full image in More options.");
    if (bytes < 65536)
        return i18n("Too little data to test. Use More options to measure the full image.");
    // Avoid rounding a small nonzero result to a claim of 100% savings.
    const auto saved = qMin(99, qRound(100.0 * (bytes - balanced) / bytes));
    QString result = saved < 1
        ? i18n("The %1 sample barely compressed.", QLocale().formattedDataSize(bytes))
        : i18n("The %1 sample compressed by %2%.", QLocale().formattedDataSize(bytes), saved);
    if (partial.toBool())
        return i18n("%1 Some items could not be sampled. Use More options to measure the full image.", result);
    if (saved < 5)
        return i18n("%1 Duplicate files may still save space.", result);
    if (balanced - fast >= bytes / 50)
        return i18n("%1 Fast compression saved even more space in this test.", result);
    if (fast - balanced < bytes / 50)
        return i18n("%1 Fast compression saved about as much space.", result);
    return i18n("%1 Balanced compression saved more space than fast compression.", result);
}

} // namespace

BuildDialogResult promptBuildOptions(QWidget *parent, const QString &sourceDir, BuildDialogMode mode, ImageBackend initialFormat)
{
    BuildDialogResult result;
    const bool chooseFolder = mode == BuildDialogMode::Portal;

    QDialog dialog(parent);
    dialog.setWindowTitle(i18n("Create Filesystem Image"));
    dialog.setModal(true);
    dialog.setMinimumWidth(580);

    auto *root = new QVBoxLayout(&dialog);
    root->setContentsMargins(kairna_kde::contentMargins(&dialog));
    root->setSpacing(kairna_kde::layoutSpacing(&dialog));
    const QFileInfo sourceInfo(QDir::cleanPath(sourceDir));
    auto *header = new QWidget(&dialog);
    auto *headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(0, 0, 0, 0);
    auto *sourceIcon = new QLabel(header);
    sourceIcon->setPixmap(QIcon::fromTheme(QStringLiteral("folder")).pixmap(36, 36));
    sourceIcon->setFixedSize(40, 40);
    sourceIcon->setAlignment(Qt::AlignCenter);
    auto *sourceText = new QWidget(header);
    auto *sourceTextLayout = new QVBoxLayout(sourceText);
    sourceTextLayout->setContentsMargins(0, 0, 0, 0);
    sourceTextLayout->setSpacing(2);
    auto *sourceName = new QLabel(sourceInfo.fileName(), sourceText);
    sourceName->setFont(kairna_kde::headingFont(sourceName->font()));
    sourceName->setWordWrap(true);
    auto *sourcePath = new QLabel(sourceDir, sourceText);
    sourcePath->setWordWrap(true);
    sourcePath->setTextInteractionFlags(Qt::TextSelectableByMouse);
    sourceTextLayout->addWidget(sourceName);
    sourceTextLayout->addWidget(sourcePath);
    headerLayout->addWidget(sourceIcon);
    headerLayout->addWidget(sourceText, 1);
    root->addWidget(header);

    auto addDivider = [&] {
        auto *line = new QFrame(&dialog);
        line->setFrameShape(QFrame::HLine);
        line->setFrameShadow(QFrame::Plain);
        root->addWidget(line);
    };
    addDivider();

    auto *banner = new BannerWidget(&dialog);
    banner->setSeverity(BannerWidget::Severity::Warning);

    auto sectionFont = dialog.font();
    sectionFont.setBold(true);
    auto *format = new QComboBox(&dialog);
    format->setObjectName(QStringLiteral("buildFormat"));
    format->addItem(QStringLiteral("DwarFS"));
    format->addItem(QStringLiteral("SquashFS"));
    format->addItem(QStringLiteral("EROFS"));
    format->setAccessibleName(i18n("Image format"));
    root->addWidget(format);
    auto erofs = [format] { return format->currentIndex() == 2; };
    auto squash = [format] { return format->currentIndex() == 1; };
    auto *saveTitle = new QLabel(i18n("Save as"), &dialog);
    saveTitle->setFont(sectionFont);
    root->addWidget(saveTitle);

    auto *outputRow = new QWidget(&dialog);
    auto *outputLayout = new QHBoxLayout(outputRow);
    outputLayout->setContentsMargins(0, 0, 0, 0);
    auto *outputEdit = new QLineEdit(outputRow);
    outputEdit->setObjectName(QStringLiteral("buildOutput"));
    outputEdit->setPlaceholderText(i18n("Image name.dwarfs"));
    outputEdit->setText(sourceInfo.fileName() + QStringLiteral(".dwarfs"));
    QString outputDirectory = chooseFolder ? QString{} : sourceInfo.dir().absolutePath();
    auto *browseButton = new QPushButton(chooseFolder ? i18n("Choose Folder…") : i18n("Browse…"), outputRow);
    outputLayout->addWidget(outputEdit, 1);
    outputLayout->addWidget(browseButton);
    root->addWidget(outputRow);

    auto *destinationLabel = new QLabel(&dialog);
    destinationLabel->setObjectName(QStringLiteral("buildDestination"));
    destinationLabel->setWordWrap(true);
    destinationLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    auto updateDestination = [&] {
        if (chooseFolder && outputDirectory.isEmpty()) {
            destinationLabel->setText(i18n("Choose a folder to save the image."));
            return;
        }
        const QString name = outputEdit->text().trimmed();
        const QString path = QDir::isAbsolutePath(name)
            ? name : QDir(outputDirectory).filePath(name);
        const QString location = name.isEmpty() ? outputDirectory : QFileInfo(path).absolutePath();
        destinationLabel->setText(i18n("Location: %1", QDir::toNativeSeparators(location)));
        destinationLabel->setToolTip(location);
    };
    updateDestination();
    root->addWidget(destinationLabel);
    QObject::connect(outputEdit, &QLineEdit::textChanged, &dialog,
                     [&](const QString &) { updateDestination(); });

    std::function<void()> updateCreate;
    QObject::connect(browseButton, &QPushButton::clicked, &dialog, [&]() {
        if (chooseFolder) {
            // Atomic publication needs access to the destination directory and its staging entries.
            const QString directory = QFileDialog::getExistingDirectory(
                &dialog, i18n("Choose a Folder for the Image"), outputDirectory);
            if (!directory.isEmpty()) {
                outputDirectory = directory;
                updateDestination();
                updateCreate();
            }
            return;
        }
        const QString current = outputEdit->text().trimmed();
        const QString suggested = QDir::isAbsolutePath(current)
            ? current : QDir(outputDirectory).filePath(current);
        const QString path = QFileDialog::getSaveFileName(
            &dialog, i18n("Select output image"), suggested,
            erofs() ? i18n("EROFS images (*.erofs);;All files (*)") :
            squash() ? i18n("SquashFS images (*.squashfs *.sqfs *.sfs *.sqsh);;All files (*)")
                     : i18n("DwarFS images (*.dwarfs);;All files (*)"));
        if (!path.isEmpty()) {
            const QFileInfo chosen(path);
            outputDirectory = chosen.absolutePath();
            outputEdit->setText(chosen.fileName());
            updateDestination();
        }
    });

    addDivider();
    QString automatic;
    QString automaticReason;
    auto *erofsPanel = new QWidget(&dialog);
    auto *erofsForm = new QFormLayout(erofsPanel);
    erofsForm->setContentsMargins(0, 0, 0, 0);
    auto *erofsProfile = new QComboBox(erofsPanel);
    erofsProfile->setObjectName(QStringLiteral("erofsProfile"));
    erofsProfile->addItem(i18n("Faster access (LZ4)"), QStringLiteral("fast"));
    erofsProfile->addItem(i18n("Balanced (Zstandard)"), QStringLiteral("balanced"));
    erofsProfile->addItem(i18n("Smaller image (Zstandard)"), QStringLiteral("small"));
    erofsProfile->addItem(i18n("Automatic"), QStringLiteral("auto"));
    erofsProfile->addItem(i18n("Custom…"), QStringLiteral("custom"));
    erofsForm->addRow(i18n("Compression:"), erofsProfile);
    auto *erofsCodec = new QComboBox(erofsPanel);
    erofsCodec->setObjectName(QStringLiteral("erofsCompression"));
    for (const auto &method : erofsCompressionMethods()) {
        QString label = method.toUpper();
        if (method == QLatin1String("lz4")) label = QStringLiteral("LZ4");
        if (method == QLatin1String("lz4hc")) label = i18n("LZ4 high compression");
        if (method == QLatin1String("zstd")) label = QStringLiteral("Zstandard");
        if (method == QLatin1String("none")) label = i18n("No compression");
        erofsCodec->addItem(label, method);
    }
    erofsForm->addRow(i18n("Method:"), erofsCodec);
    auto *erofsLevel = new QComboBox(erofsPanel);
    erofsLevel->setObjectName(QStringLiteral("erofsLevel"));
    erofsForm->addRow(i18n("Level:"), erofsLevel);
    auto *cluster = new QComboBox(erofsPanel);
    cluster->setObjectName(QStringLiteral("erofsClusterKiB"));
    for (int size : {4, 8, 16, 32, 64}) cluster->addItem(i18n("%1 KiB", size), size);
    erofsForm->addRow(i18n("Cluster size:"), cluster);
    auto *erofsHint = new QLabel(erofsPanel);
    erofsHint->setWordWrap(true);
    erofsForm->addRow(erofsHint);
    auto showErofs = [&] {
        const auto key = erofsProfile->currentData().toString();
        const bool custom = key == QLatin1String("custom");
        const auto method = erofsCodec->currentData().toString();
        const int max = ErofsSettings::maxLevel(method);
        erofsLevel->clear();
        for (int n = 0; n <= max; ++n) erofsLevel->addItem(QString::number(n), n);
        erofsLevel->setCurrentIndex(ErofsSettings::defaultLevel(method));
        erofsForm->setRowVisible(erofsCodec, custom);
        erofsForm->setRowVisible(erofsLevel, custom && max);
        erofsForm->setRowVisible(cluster, custom && method != QLatin1String("none"));
        if (method == QLatin1String("none")) cluster->setCurrentIndex(0);
        erofsHint->setText(key == QLatin1String("auto")
            ? (automatic.isEmpty() ? i18n("Checking file types…") : automaticReason)
            : custom ? i18n("Larger clusters can improve compression but make small reads more expensive.")
                                 : i18n("Save the image outside the source folder."));
        erofsHint->setVisible(!custom || method != QLatin1String("none"));
        QTimer::singleShot(0, &dialog, [&dialog] { dialog.adjustSize(); });
    };
    QObject::connect(erofsCodec, &QComboBox::currentIndexChanged, &dialog, showErofs);
    QObject::connect(erofsProfile, &QComboBox::currentIndexChanged, &dialog, showErofs);
    showErofs();
    erofsPanel->setEnabled(false);
    erofsPanel->hide();
    root->addWidget(erofsPanel);
    auto *codecPanel = new QWidget(&dialog);
    auto *codecLayout = new QFormLayout(codecPanel);
    codecLayout->setContentsMargins(0, 0, 0, 0);
    codecLayout->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
    auto *preset = new QComboBox(codecPanel);
    preset->setObjectName(QStringLiteral("squashProfile"));
    preset->addItem(i18n("Automatic"), QStringLiteral("auto"));
    preset->addItem(i18n("Balanced"), QStringLiteral("balanced"));
    preset->addItem(i18n("Faster access"), QStringLiteral("fast"));
    preset->addItem(i18n("Smaller image"), QStringLiteral("small"));
    preset->addItem(i18n("Custom"), QStringLiteral("custom"));
    codecLayout->addRow(i18n("Compression:"), preset);
    auto *description = new QLabel(codecPanel);
    description->setWordWrap(true);
    codecLayout->addRow(QString(), description);
    auto *codec = new QComboBox(codecPanel);
    codec->setObjectName(QStringLiteral("squashCompression"));
    for (const auto &method : squashCompressionMethods()) {
        auto label = method.toUpper();
        if (method == QLatin1String("zstd")) label = QStringLiteral("Zstandard");
        if (method == QLatin1String("lzma")) label = i18n("LZMA (legacy)");
        codec->addItem(label, method);
    }
    auto *level = new QComboBox(codecPanel);
    level->setObjectName(QStringLiteral("squashLevel"));
    auto *block = new QComboBox(codecPanel);
    block->setObjectName(QStringLiteral("squashBlockKiB"));
    for (int size : {64, 128, 256, 512, 1024})
        block->addItem(i18n("%1 KiB", size), size);
    block->setCurrentIndex(1);
    block->setToolTip(i18n("Larger blocks may compress better. Smaller blocks can make individual files faster to open."));
    codecLayout->addRow(i18n("Method:"), codec);
    codecLayout->addRow(i18n("Level:"), level);
    codecLayout->addRow(i18n("Block size:"), block);
    auto showLevels = [=] {
        level->clear();
        const QString method = codec->currentData().toString();
        if (method == QLatin1String("lz4")) {
            level->addItem(i18n("Fast"), 0);
            level->addItem(i18n("High compression"), 1);
        } else {
            for (int n = 0; n <= 22; ++n)
                if (SquashSettings{method, n, 128}.valid()) level->addItem(QString::number(n), n);
        }
        level->setCurrentIndex(level->findData(squashDefaultLevel(method)));
    };
    auto *saveProfile = new QPushButton(i18n("Save as Profile…"), codecPanel);
    saveProfile->setObjectName(QStringLiteral("saveSquashProfile"));
    auto *removeProfile = new QPushButton(i18n("Remove Profile…"), codecPanel);
    removeProfile->setObjectName(QStringLiteral("removeSquashProfile"));
    codecLayout->addRow(QString(), saveProfile);
    codecLayout->addRow(QString(), removeProfile);
    description->setTextFormat(Qt::PlainText);
    bool profilesLoaded = false;
    bool profileBusy = false;
    auto selectedSettings = [=] {
        return SquashSettings{codec->currentData().toString(), level->currentData().toInt(), block->currentData().toInt()};
    };
    auto showProfile = [&] {
        const auto key = preset->currentData().toString();
        const bool custom = key == QLatin1String("custom");
        const bool saved = key.startsWith(QLatin1String("saved:"));
        codecLayout->setRowVisible(saveProfile, custom);
        codecLayout->setRowVisible(removeProfile, saved);
        if (saved) {
            const auto settings = parseSquashProfile(preset->currentData(Qt::UserRole + 1).toString());
            codec->setCurrentIndex(codec->findData(settings.codec));
            level->setCurrentIndex(level->findData(settings.level));
            block->setCurrentIndex(block->findData(settings.blockKiB));
            description->setText(i18n("%1 · %2 · %3", codec->currentText(), level->currentText(), block->currentText()));
        }
        if (key == QLatin1String("auto"))
            description->setText(automatic.isEmpty() ? i18n("Checking file types…") : automaticReason);
        if (updateCreate) updateCreate();
        for (auto *field : {codec, level, block}) codecLayout->setRowVisible(field, custom);
        codecLayout->setRowVisible(description, !custom);
        if (key == QLatin1String("balanced")) description->setText(i18n("Zstandard balances image size and speed."));
        if (key == QLatin1String("fast")) description->setText(i18n("LZ4 favors quick reads and may use more space."));
        if (key == QLatin1String("small")) description->setText(i18n("XZ favors smaller images and takes longer to create."));
        QTimer::singleShot(0, &dialog, [&dialog] { dialog.adjustSize(); });
    };
    QObject::connect(codec, &QComboBox::currentIndexChanged, &dialog, showLevels);
    QObject::connect(preset, &QComboBox::currentIndexChanged, &dialog, showProfile);
    showLevels();
    preset->setCurrentIndex(preset->findData(QStringLiteral("balanced")));
    codecPanel->setEnabled(false);
    codecPanel->hide();
    root->addWidget(codecPanel);
    auto *squashStatus = new QLabel(i18n("Save the image outside the source folder."), &dialog);
    squashStatus->setWordWrap(true);
    squashStatus->hide();
    root->addWidget(squashStatus);
    auto *profilePanel = new QWidget(&dialog);
    auto *profileLayout = new QVBoxLayout(profilePanel);
    profileLayout->setContentsMargins(0, 0, 0, 0);
    root->addWidget(profilePanel);
    auto *compressionHeader = new QWidget(&dialog);
    auto *compressionLayout = new QHBoxLayout(compressionHeader);
    compressionLayout->setContentsMargins(0, 0, 0, 0);
    auto *compressionTitle = new QLabel(i18n("Compression"), compressionHeader);
    compressionTitle->setFont(sectionFont);
    compressionLayout->addWidget(compressionTitle);
    compressionLayout->addStretch();
    auto *whyButton = new QToolButton(compressionHeader);
    whyButton->setObjectName(QStringLiteral("buildWhy"));
    whyButton->setText(i18n("Why this setting?"));
    whyButton->setAutoRaise(true);
    whyButton->hide();
    compressionLayout->addWidget(whyButton);
    profileLayout->addWidget(compressionHeader);

    auto *compressionStatus = new QLabel(&dialog);
    compressionStatus->setObjectName(QStringLiteral("compressionStatus"));
    compressionStatus->setWordWrap(true);
    compressionStatus->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    compressionStatus->setText(i18n("Loading image creation settings…"));
    compressionStatus->setTextInteractionFlags(Qt::TextSelectableByMouse);
    profileLayout->addWidget(compressionStatus);

    auto *detailsPanel = new QFrame(&dialog);
    detailsPanel->setObjectName(QStringLiteral("buildDetailsPanel"));
    detailsPanel->setFrameShape(QFrame::StyledPanel);
    auto *detailsLayout = new QVBoxLayout(detailsPanel);
    detailsLayout->setContentsMargins(12, 10, 12, 10);
    auto *recommendationDetails = new QLabel(detailsPanel);
    recommendationDetails->setObjectName(QStringLiteral("buildRecommendationDetails"));
    recommendationDetails->setWordWrap(true);
    recommendationDetails->setTextInteractionFlags(Qt::TextSelectableByMouse);
    recommendationDetails->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
    detailsLayout->addWidget(recommendationDetails);
    detailsPanel->hide();
    profileLayout->addWidget(detailsPanel);
    QObject::connect(whyButton, &QToolButton::clicked, &dialog, [=, &dialog] {
        const bool expanded = !detailsPanel->isVisible();
        detailsPanel->setVisible(expanded);
        whyButton->setText(expanded ? i18n("Hide explanation") : i18n("Why this setting?"));
        QTimer::singleShot(0, &dialog, [&dialog] { dialog.adjustSize(); });
    });

    profileLayout->addWidget(banner);

    auto *moreButton = new QToolButton(&dialog);
    moreButton->setObjectName(QStringLiteral("buildMoreOptions"));
    moreButton->setText(i18n("More options"));
    moreButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    moreButton->setArrowType(Qt::RightArrow);
    moreButton->setAutoRaise(true);
    auto *options = new QHBoxLayout;
    options->addWidget(moreButton);
    options->addStretch();
    auto *sampleButton = new QToolButton(&dialog);
    sampleButton->setObjectName(QStringLiteral("buildTestCompression"));
    sampleButton->setText(i18n("Test compression"));
    sampleButton->setToolTip(i18n("Read up to 8 MiB to compare two compression speeds. No image is created and your settings stay the same."));
    sampleButton->setAutoRaise(true);
    sampleButton->setEnabled(false);
    options->addWidget(sampleButton);
    root->addLayout(options);
    auto *sampleResult = new QLabel(&dialog);
    sampleResult->setObjectName(QStringLiteral("buildSampleResult"));
    sampleResult->setWordWrap(true);
    sampleResult->setTextFormat(Qt::PlainText);
    sampleResult->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
    sampleResult->hide();
    root->addWidget(sampleResult);
    QPointer<KairnaJob> sampling;
    QObject::connect(sampleButton, &QToolButton::clicked, &dialog, [&] {
        if (sampling) {
            sampleButton->setEnabled(false);
            sampleResult->setText(i18n("Stopping the compression test…"));
            sampling->kill(KJob::EmitResult);
            return;
        }
        sampleResult->setText(i18n("Testing a small sample of this folder…"));
        sampleResult->show();
        sampleButton->setText(i18n("Stop test"));
        QTimer::singleShot(0, &dialog, [&dialog] { dialog.adjustSize(); });
        KairnaJob::Request request;
        request.title = i18n("Test compression");
        request.args = {squash() ? QStringLiteral("squashfs") : QStringLiteral("mkdwarfs"), QStringLiteral("estimate"), sourceDir};
        format->setEnabled(false);
        request.timeout_ms = 30000;
        request.show_ui = false;
        request.responseLimit = BackendQuery::ResponseLimit;
        auto *job = new KairnaJob(request, &dialog);
        sampling = job;
        QObject::connect(job, &KJob::result, &dialog, [&, job] {
            sampling.clear();
            format->setEnabled(!profileBusy);
            sampleButton->setEnabled(true);
            sampleButton->setText(i18n("Test again"));
            if (job->error() == KJob::KilledJobError) {
                sampleResult->hide();
                sampleButton->setText(i18n("Test compression"));
            } else {
                const auto data = job->error() ? QJsonObject{} : job->envelope().details;
                QString text = sampleDescription(data);
                const int bytes = data.value(QStringLiteral("sampled_bytes")).toInt();
                if (squash() && bytes >= 65536 && bytes <= 8 * 1024 * 1024
                    && data.value(QStringLiteral("schema")).toString() == QLatin1String("kairna.sample.v1")) {
                    const auto saving = [&](const QString &field) {
                        return qBound(0, qRound(100.0 * (bytes - data.value(field).toInt(bytes)) / bytes), 99);
                    };
                    text = i18n("Savings on a %1 sample: Balanced %2%, Faster access %3%.",
                                QLocale().formattedDataSize(bytes), saving(QStringLiteral("balanced_bytes")),
                                saving(QStringLiteral("fast_bytes")));
                    if (data.value(QStringLiteral("partial")).toBool()) text += i18n(" Some items were skipped.");
                }
                sampleResult->setText(text);
            }
            QTimer::singleShot(0, &dialog, [&dialog] { dialog.adjustSize(); });
        });
        job->start();
    });
    auto *advancedPanel = new QWidget(&dialog);
    advancedPanel->setObjectName(QStringLiteral("buildOptionsPanel"));
    auto *advancedLayout = new QVBoxLayout(advancedPanel);
    advancedLayout->setContentsMargins(20, 0, 0, 0);
    auto *force = new QCheckBox(i18n("Replace an existing image"), advancedPanel);
    force->setObjectName(QStringLiteral("buildReplaceExisting"));
    auto *previewCheck = new QCheckBox(i18n("Measure image size before creating"), advancedPanel);
    previewCheck->setObjectName(QStringLiteral("buildPreviewOnly"));
    auto *previewHint = new QWidget(advancedPanel);
    previewHint->setObjectName(QStringLiteral("buildPreviewHint"));
    auto *previewHintLayout = new QVBoxLayout(previewHint);
    previewHintLayout->setContentsMargins(0, 0, 0, 0);
    previewHintLayout->setSpacing(2);
    auto *previewDescription = new QLabel(i18n("Builds and measures a temporary image. Create it from the preview, or close to discard it."), previewHint);
    previewDescription->setObjectName(QStringLiteral("buildPreviewDescription"));
    previewDescription->setWordWrap(true);
    auto *previewTime = new QLabel(i18n("This may take as long as creating the image."), previewHint);
    previewTime->setObjectName(QStringLiteral("buildPreviewTime"));
    previewTime->setWordWrap(true);
    previewHintLayout->addWidget(previewDescription);
    previewHintLayout->addWidget(previewTime);
    previewCheck->setToolTip(i18n("Builds a temporary image to measure its actual size. Create it from the preview, or close to discard it. This may take as long as creating the image."));
    previewHint->hide();
    advancedLayout->addWidget(force);
    advancedLayout->addWidget(previewCheck);
    advancedLayout->addWidget(previewHint);
    QObject::connect(previewCheck, &QCheckBox::toggled, &dialog, [=, &dialog](bool checked) {
        previewHint->setVisible(checked);
        previewHint->updateGeometry();
        advancedLayout->activate();
        QTimer::singleShot(0, &dialog, [&dialog] { dialog.adjustSize(); });
    });
    advancedPanel->hide();
    root->addWidget(advancedPanel);
    QObject::connect(moreButton, &QToolButton::clicked, &dialog, [=, &dialog] {
        const bool expanded = !advancedPanel->isVisible();
        advancedPanel->setVisible(expanded);
        moreButton->setArrowType(expanded ? Qt::DownArrow : Qt::RightArrow);
        QTimer::singleShot(0, &dialog, [&dialog] { dialog.adjustSize(); });
    });

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel | QDialogButtonBox::Ok, &dialog);
    auto *createButton = buttons->button(QDialogButtonBox::Ok);
    createButton->setText(i18n("Create"));
    createButton->setEnabled(false);
    QObject::connect(previewCheck, &QCheckBox::toggled, &dialog,
                     [=](bool preview) { createButton->setText(preview ? i18n("Preview") : i18n("Create")); });
    auto *retryButton = buttons->addButton(i18n("Retry"), QDialogButtonBox::ActionRole);
    retryButton->setObjectName(QStringLiteral("buildRetry"));
    retryButton->hide();
    root->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    QStringList compressionArgs;
    QString compressionName;
    bool ready = false;
    bool loading = false;
    const auto validOutput = [&] {
        const QString name = outputEdit->text().trimmed();
        if (imageCapabilities(name).format == ImageFormat::Optical) return false;
        if (imageCapabilities(name).format == ImageFormat::CramFS) return false;
        if (imageBackend(name) != (erofs() ? ImageBackend::Erofs : squash() ? ImageBackend::SquashFS : ImageBackend::DwarFS)) return false;
        return !name.isEmpty() && (!chooseFolder
            || (!outputDirectory.isEmpty() && name != QLatin1String(".") && name != QLatin1String("..")
                && !name.contains(QLatin1Char('/'))));
    };
    updateCreate = [&] {
        const bool available = erofs() ? profilesLoaded &&
            (erofsProfile->currentData() != QStringLiteral("auto") || !automatic.isEmpty()) : (squash() ? profilesLoaded && !profileBusy &&
            (preset->currentData() != QStringLiteral("auto") || !automatic.isEmpty()) : ready && !loading);
        createButton->setEnabled(available && validOutput());
    };
    auto addProfile = [&](const QString &name, const QString &encoded) {
        preset->addItem(i18n("Saved: %1", name), QStringLiteral("saved:%1").arg(name));
        preset->setItemData(preset->count() - 1, encoded, Qt::UserRole + 1);
    };
    auto changeProfile = [&](bool remove) {
        QString name;
        if (remove) {
            name = preset->currentData().toString().mid(6);
            if (QMessageBox::question(&dialog, i18n("Remove Profile"), i18n("Remove “%1” from your saved profiles?", name),
                                      QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return;
        } else {
            name = QInputDialog::getText(&dialog, i18n("Save SquashFS Profile"), i18n("Profile name:")).trimmed();
            if (name.isEmpty()) return;
        }
        const auto settings = selectedSettings();
        const auto encoded = remove ? QStringLiteral("remove") :
            QStringLiteral("%1:%2:%3").arg(settings.codec).arg(settings.level).arg(settings.blockKiB);
        profileBusy = true;
        codecPanel->setEnabled(false);
        format->setEnabled(false);
        updateCreate();
        BackendQuery::json(&dialog, {QStringLiteral("config"), QStringLiteral("set"),
                                    QStringLiteral("squash_profiles.") + name, encoded},
                           [&, remove, name, encoded](const BackendReply &reply) {
            profileBusy = false;
            codecPanel->setEnabled(true);
            format->setEnabled(!sampling);
            if (!reply.ok) {
                QMessageBox::warning(&dialog, i18n("SquashFS Profiles"), reply.error);
            } else if (remove) {
                const int previous = preset->currentIndex();
                preset->setCurrentIndex(preset->findData(QStringLiteral("custom")));
                preset->removeItem(previous);
            } else {
                addProfile(name, encoded);
                preset->setCurrentIndex(preset->count() - 1);
            }
            updateCreate();
        });
    };
    QObject::connect(saveProfile, &QPushButton::clicked, &dialog, [&] { changeProfile(false); });
    QObject::connect(removeProfile, &QPushButton::clicked, &dialog, [&] { changeProfile(true); });
    bool requested = false;
    auto loadProfiles = [&] {
        if (requested) return;
        requested = true;
        BackendQuery::json(&dialog, {QStringLiteral("config"), QStringLiteral("show")}, [&](const BackendReply &reply) {
            const auto config = reply.envelope.details;
            const auto profiles = config.value(QStringLiteral("squash_profiles")).toObject();
            for (auto it = profiles.begin(); it != profiles.end(); ++it)
                if (parseSquashProfile(it.value().toString()).valid()) addProfile(it.key(), it.value().toString());
            const auto key = config.value(QStringLiteral("squashfs")).toObject().value(QStringLiteral("default_profile")).toString(QStringLiteral("balanced"));
            const int index = preset->findData(key);
            if (!reply.ok || index < 0)
                squashStatus->setText(i18n("Saved settings unavailable. Using Balanced."));
            const auto saved = config.value(QStringLiteral("erofs_profiles")).toObject();
            for (auto it = saved.begin(); it != saved.end(); ++it) {
                if (!parseErofsProfile(it.value().toString()).valid()) continue;
                erofsProfile->addItem(i18n("Saved: %1", it.key()), QStringLiteral("saved:%1").arg(it.key()));
                erofsProfile->setItemData(erofsProfile->count() - 1, it.value().toString(), Qt::UserRole + 1);
            }
            const auto erofsDefault = config.value(QStringLiteral("erofs")).toObject()
                .value(QStringLiteral("default_profile")).toString(QStringLiteral("fast"));
            const int erofsIndex = erofsProfile->findData(erofsDefault);
            erofsProfile->setCurrentIndex(qMax(0, erofsIndex));
            if (!reply.ok || erofsIndex < 0) erofsHint->setText(i18n("Saved settings unavailable. Using Faster access."));
            erofsPanel->setEnabled(true);
            profilesLoaded = true;
            preset->setCurrentIndex(index < 0 ? preset->findData(QStringLiteral("balanced")) : index);
            codecPanel->setEnabled(true);
            showProfile();
        });
    };
    bool recommending = false;
    auto recommendProfile = [&] {
        updateCreate();
        if (recommending || !automatic.isEmpty() || (!squash() && !erofs())) return;
        if ((erofs() ? erofsProfile : preset)->currentData() != QStringLiteral("auto")) return;
        recommending = true;
        BackendQuery::json(&dialog, {erofs() ? QStringLiteral("erofs") : QStringLiteral("squashfs"), QStringLiteral("recommend"), sourceDir},
                           [&](const BackendReply &reply) {
            const auto data = reply.envelope.details;
            const bool fast = reply.ok && data.value(QStringLiteral("profile")).toString() == QLatin1String("fast");
            automatic = fast ? QStringLiteral("fast") : QStringLiteral("balanced");
            automaticReason = fast ? i18n("Faster access · Most sampled data appears to be compressed already.")
                : !reply.ok || data.value(QStringLiteral("partial")).toBool() ? i18n("Balanced · Folder scan incomplete.")
                : i18n("Balanced · A good starting point for general files.");
            if (preset->currentData() == QStringLiteral("auto")) showProfile();
            if (erofsProfile->currentData() == QStringLiteral("auto")) showErofs();
            updateCreate();
        });
    };
    QObject::connect(preset, &QComboBox::currentIndexChanged, &dialog, recommendProfile);
    QObject::connect(erofsProfile, &QComboBox::currentIndexChanged, &dialog, recommendProfile);
    QObject::connect(outputEdit, &QLineEdit::textChanged, &dialog, [&](const QString &) { updateCreate(); });
    auto fail = [&](const QString &message) {
        loading = false;
        ready = false;
        updateCreate();
        compressionStatus->setText(i18n("Compression settings unavailable"));
        banner->setTitleAndBody(i18n("Image creation unavailable"), message);
        banner->show();
        retryButton->setVisible(!squash() && !erofs());
        retryButton->setEnabled(true);
    };
    auto prepared = [&] {
        loading = false;
        ready = true;
        sampleButton->setEnabled(true);
        updateCreate();
        retryButton->hide();
    };

    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&]() {
        if (!createButton->isEnabled() || !validOutput()) return;
        result.accepted = true;
        const QString imageName = outputEdit->text().trimmed();
        result.outputPath = QDir::isAbsolutePath(imageName)
            ? imageName : QDir(outputDirectory).filePath(imageName);
        if (erofs()) {
            result.format = QStringLiteral("erofs");
            const auto key = erofsProfile->currentData().toString();
            auto settings = erofsPreset(key == QLatin1String("auto") ? automatic : key);
            if (key == QLatin1String("custom"))
                settings = {erofsCodec->currentData().toString(), erofsLevel->currentData().toInt(), cluster->currentData().toInt()};
            else if (key.startsWith(QLatin1String("saved:")))
                settings = parseErofsProfile(erofsProfile->currentData(Qt::UserRole + 1).toString());
            if (!settings.valid()) { result.accepted = false; return; }
            result.formatArgs = {QStringLiteral("--compression"), settings.codec,
                                 QStringLiteral("--erofs-level"), QString::number(settings.level),
                                 QStringLiteral("--erofs-cluster-kib"), QString::number(settings.clusterKiB)};
        } else if (squash()) {
            result.format = QStringLiteral("squashfs");
            const auto key = preset->currentData().toString();
            if (key == QLatin1String("custom") || key.startsWith(QLatin1String("saved:")))
                result.formatArgs = {QStringLiteral("--squash-codec"), codec->currentData().toString(),
                                     QStringLiteral("--squash-level"), level->currentData().toString(),
                                     QStringLiteral("--squash-block-kib"), block->currentData().toString()};
            else
                result.formatArgs = {QStringLiteral("--squash-profile"), key == QLatin1String("auto") ? automatic : key};
        }
        if (result.format.isEmpty()) {
            result.profileName = compressionName;
            result.profileArgs = compressionArgs;
        }
        result.force = force->isChecked();
        result.preview = previewCheck->isChecked();
        dialog.accept();
    });

    std::function<void()> load;
    load = [&] {
        if (loading) return;
        loading = true;
        ready = false;
        updateCreate();
        retryButton->setEnabled(false);
        banner->hide();
        whyButton->hide();
        detailsPanel->hide();
        whyButton->setText(i18n("Why this setting?"));
        compressionStatus->setText(i18n("Loading image creation settings…"));
        BackendQuery::ui(&dialog, [&](bool valid, const kairna_kde::UiConfig &, const QString &error) {
            if (!valid) { fail(error); return; }
            BackendQuery::json(&dialog, {QStringLiteral("config"), QStringLiteral("show"),
                                         QStringLiteral("--section"), QStringLiteral("creation")},
                               [&](const BackendReply &reply) {
                CreationDefaults defaults;
                if (!reply.ok || !parseCreationDefaults(reply.envelope.details, &defaults)) {
                    fail(reply.ok ? i18n("The image creation settings response is invalid.") : reply.error);
                    return;
                }
                BackendQuery::json(&dialog, {QStringLiteral("mkdwarfs"), QStringLiteral("schema")},
                                   [&, defaults](const BackendReply &schemaReply) {
                    const auto schema = schemaReply.envelope.details.value(QStringLiteral("schema"));
                    if (!schemaReply.ok || !validCreationSchema(schema)) {
                        fail(schemaReply.ok ? i18n("The image creation schema response is invalid.") : schemaReply.error);
                        return;
                    }
                    if (defaults.mode == QLatin1String("profile")) {
                        if (defaults.profile == QLatin1String("default")) {
                            compressionName = defaults.profile;
                            compressionArgs.clear();
                            compressionStatus->setText(i18n("Default compression"));
                            prepared();
                            return;
                        }
                        BackendQuery::json(&dialog, {QStringLiteral("config"), QStringLiteral("mkdwarfs-profiles"),
                                                     QStringLiteral("get"), defaults.profile},
                                           [&, defaults](const BackendReply &profileReply) {
                            QStringList args;
                            if (!profileReply.ok || !parseProfileArgs(profileReply.envelope.details, &args)) {
                                fail(profileReply.ok ? i18n("The selected profile response is invalid.") : profileReply.error);
                                return;
                            }
                            compressionName = defaults.profile;
                            compressionArgs = args;
                            compressionStatus->setText(i18n("Profile: %1", defaults.profile));
                            prepared();
                        });
                        return;
                    }
                    compressionStatus->setText(i18n("Choosing the best settings for this folder…"));
                    KairnaJob::Request request;
                    request.title = i18n("Choose compression settings automatically");
                    request.args = {QStringLiteral("mkdwarfs"), QStringLiteral("recommend"), sourceDir,
                                    QStringLiteral("--goal"), defaults.goal};
                    request.timeout_ms = 30000;
                    request.show_ui = false;
                    request.responseLimit = BackendQuery::ResponseLimit;
                    auto *job = new KairnaJob(request, &dialog);
                    QObject::connect(job, &KJob::result, &dialog, [&, job, defaults] {
                        const auto recommendation = parseRecommendation(job->envelope().details);
                        if (job->error() || !recommendation.valid) {
                            fail(job->error() ? job->errorString() : i18n("The recommendation response was invalid."));
                            return;
                        }
                        compressionName = QStringLiteral("recommended");
                        compressionArgs = recommendation.flags;
                        compressionStatus->setText(defaults.goal == QLatin1String("balanced")
                            ? i18n("Balanced compression") : i18n("Optimized for %1", goalLabel(defaults.goal)));
                        QStringList explanation = recommendation.reasons;
                        explanation.append(recommendation.notes);
                        if (mode == BuildDialogMode::Integrated)
                            explanation.append(i18n("Change this default in Kairna tray Settings."));
                        recommendationDetails->setText(explanation.join(QStringLiteral("\n\n")));
                        whyButton->show();
                        if (!recommendation.warnings.isEmpty()) {
                            banner->setTitleAndBody(i18n("Some items could not be fully considered"),
                                                    recommendation.warnings.join(QStringLiteral("\n")));
                            banner->show();
                        }
                        prepared();
                    });
                    job->start();
                });
            });
        });
    };
    QObject::connect(retryButton, &QPushButton::clicked, &dialog, [&] { load(); });
    QObject::connect(format, &QComboBox::currentIndexChanged, &dialog, [&] {
        QString name = outputEdit->text().trimmed();
        for (const auto &ext : {QStringLiteral(".dwarfs"), QStringLiteral(".squashfs"), QStringLiteral(".sqfs"), QStringLiteral(".sfs"), QStringLiteral(".sqsh"), QStringLiteral(".erofs")}) {
            if (name.endsWith(ext, Qt::CaseInsensitive)) {
                name.chop(ext.size());
                break;
            }
        }
        outputEdit->setText(name + (erofs() ? QStringLiteral(".erofs") : squash() ? QStringLiteral(".squashfs") : QStringLiteral(".dwarfs")));
        profilePanel->setVisible(!squash() && !erofs());
        erofsPanel->setVisible(erofs());
        sampleButton->setVisible(!erofs());
        sampleResult->hide();
        sampleButton->setText(i18n("Test compression"));
        sampleButton->setEnabled(squash() || ready);
        sampleButton->setToolTip(squash() ? i18n("Compare Balanced and Faster access on up to 8 MiB without changing your settings.")
                                          : i18n("Compare two compression speeds on up to 8 MiB without changing your settings."));
        if (squash() || erofs()) { loadProfiles(); recommendProfile(); }
        codecPanel->setVisible(squash());
        squashStatus->setVisible(squash());
        retryButton->hide();
        if (!squash() && !erofs() && !ready && !loading) load();
        updateCreate();
        QTimer::singleShot(0, &dialog, [&dialog] { dialog.adjustSize(); });
    });
    if (initialFormat == ImageBackend::Erofs) format->setCurrentIndex(2);
    else if (initialFormat == ImageBackend::SquashFS) format->setCurrentIndex(1);
    else QTimer::singleShot(0, &dialog, [&] { if (!squash() && !erofs()) load(); });

    dialog.exec();
    return result;
}

} // namespace dwarfsplugin
