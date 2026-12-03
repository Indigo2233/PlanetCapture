#include "plate_solve_panel.hpp"

#include "collapsible_section.hpp"
#include "planetcapture/processing/plate_solver.hpp"
#include "planetcapture/recording/fits_sequence_writer.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTimer>
#include <QUuid>
#include <QVariant>
#include <QVBoxLayout>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <utility>
#include <filesystem>
#include <fstream>
#include <limits>
#include <numbers>
#include <span>

namespace planetcapture::ui {
namespace {

QString solverPath(int kind, const QLineEdit* astap, const QLineEdit* plateSolve3)
{
    if (kind == static_cast<int>(PlateSolverKind::Sparse)) {
        QString name = QStringLiteral("/planetcapture_sparse_solver");
#ifdef Q_OS_WIN
        name += QStringLiteral(".exe");
#endif
        return QCoreApplication::applicationDirPath() + name;
    }
    if (kind == static_cast<int>(PlateSolverKind::Astap))
        return astap->text().trimmed().isEmpty() ? defaultAstapExecutable() : astap->text().trimmed();
    return plateSolve3->text();
}

PlateSolverKind solverKind(int value)
{
    if (value == static_cast<int>(PlateSolverKind::Sparse)) return PlateSolverKind::Sparse;
    return value == static_cast<int>(PlateSolverKind::PlateSolve3)
        ? PlateSolverKind::PlateSolve3 : PlateSolverKind::Astap;
}

QString resultSummary(const PlateSolveResult& result)
{
    return QObject::tr("中心：RA %1 h / Dec %2°　比例：%3″/px　旋转：%4°　%5　匹配 %6 星")
        .arg(result.rightAscensionHours, 0, 'f', 6)
        .arg(result.declinationDegrees, 0, 'f', 5)
        .arg(result.pixelScaleArcseconds, 0, 'f', 3)
        .arg(result.rotationDegrees, 0, 'f', 2)
        .arg(result.mirrored ? QObject::tr("镜像") : QObject::tr("未镜像"))
        .arg(result.matchedStars);
}

QString newSolveDirectory()
{
    auto parent = qEnvironmentVariable("PLANETCAPTURE_TEST_SETTINGS_DIRECTORY");
    if (parent.isEmpty()) parent = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    return parent + "/PlateSolver/" + QDateTime::currentDateTimeUtc().toString("yyyyMMdd-HHmmss-zzz-") +
        QUuid::createUuid().toString(QUuid::Id128).left(8);
}

double angularSeparationDegrees(double ra1Hours, double dec1Degrees,
                                double ra2Hours, double dec2Degrees)
{
    constexpr double radiansPerDegree = std::numbers::pi / 180.0;
    const double dec1 = dec1Degrees * radiansPerDegree;
    const double dec2 = dec2Degrees * radiansPerDegree;
    const double deltaRa = std::remainder(
        (ra1Hours - ra2Hours) * 15.0 * radiansPerDegree,
        2.0 * std::numbers::pi);
    const double cosine = std::clamp(
        std::sin(dec1) * std::sin(dec2) +
            std::cos(dec1) * std::cos(dec2) * std::cos(deltaRa),
        -1.0, 1.0);
    return std::acos(cosine) / radiansPerDegree;
}

} // namespace

PlateSolvePanel::PlateSolvePanel(QWidget* parent, QString settingsPrefix,
                                 bool mountActionsEnabled)
    : QWidget(parent),
      settingsPrefix_(settingsPrefix.trimmed().isEmpty()
                          ? QStringLiteral("plateSolve")
                          : std::move(settingsPrefix)),
      mountActionsEnabled_(mountActionsEnabled)
{
    setObjectName(QStringLiteral("plateSolvePanel"));
    setProperty("mountActionsEnabled", mountActionsEnabled_);
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(8, 8, 8, 8);

    configurationWidget_ = new QWidget(this);
    configurationWidget_->setObjectName(QStringLiteral("plateSolveConfiguration"));
    auto* configurationLayout = new QVBoxLayout(configurationWidget_);
    configurationLayout->setContentsMargins(0, 0, 0, 0);
    configurationLayout->setSpacing(4);

    auto* solverContent = new QWidget(configurationWidget_);
    auto* solverLayout = new QGridLayout(solverContent);
    primarySolver_ = new QComboBox(solverContent);
    primarySolver_->setObjectName(QStringLiteral("plateSolvePrimarySolver"));
    primarySolver_->addItem(QStringLiteral("ASTAP"), static_cast<int>(PlateSolverKind::Astap));
    primarySolver_->addItem(QStringLiteral("PlateSolve3"), static_cast<int>(PlateSolverKind::PlateSolve3));
    primarySolver_->addItem(tr("少星点解析（需指向提示）"), static_cast<int>(PlateSolverKind::Sparse));
    fallbackSolver_ = new QComboBox(solverContent);
    fallbackSolver_->addItem(QStringLiteral("ASTAP（可盲解）"), static_cast<int>(PlateSolverKind::Astap));
    fallbackSolver_->addItem(QStringLiteral("PlateSolve3"), static_cast<int>(PlateSolverKind::PlateSolve3));
    fallbackSolver_->addItem(tr("少星点解析（需指向提示）"), static_cast<int>(PlateSolverKind::Sparse));
    fallbackEnabled_ = new QCheckBox(tr("主解析失败时启用回退"), solverContent);
    fallbackEnabled_->setChecked(true);
    astapPath_ = new QLineEdit(solverContent);
    astapPath_->setPlaceholderText(QDir::toNativeSeparators(defaultAstapExecutable()));
    plateSolve3Path_ = new QLineEdit(QStringLiteral("D:\\pl\\pl\\PlateSolve3.80.exe"), solverContent);
    // On machines where both user-provided solvers are present, a genuinely
    // independent fallback is more useful than rerunning ASTAP with the same
    // catalogue.  Saved user choices still take precedence in restoreSettings.
    fallbackSolver_->setCurrentIndex(
        QFileInfo::exists(plateSolve3Path_->text()) ? 1 : 0);
    auto* astapBrowse = new QPushButton(tr("浏览…"), solverContent);
    auto* ps3Browse = new QPushButton(tr("浏览…"), solverContent);
    solverLayout->addWidget(new QLabel(tr("主解析器")), 0, 0); solverLayout->addWidget(primarySolver_, 0, 1, 1, 2);
    solverLayout->addWidget(fallbackEnabled_, 1, 0); solverLayout->addWidget(fallbackSolver_, 1, 1, 1, 2);
    solverLayout->addWidget(new QLabel(QStringLiteral("ASTAP")), 2, 0); solverLayout->addWidget(astapPath_, 2, 1); solverLayout->addWidget(astapBrowse, 2, 2);
    solverLayout->addWidget(new QLabel(QStringLiteral("PlateSolve3")), 3, 0); solverLayout->addWidget(plateSolve3Path_, 3, 1); solverLayout->addWidget(ps3Browse, 3, 2);
    sparseCatalog_ = new QLineEdit(solverContent);
    sparseCatalog_->setPlaceholderText(tr("自动使用已安装的星库或随包 D80"));
    auto* catalogBrowse = new QPushButton(tr("浏览…"), solverContent);
    connect(catalogBrowse, &QPushButton::clicked, this, [this] {
        const auto path = QFileDialog::getExistingDirectory(this, tr("选择 .1476 星表目录"), sparseCatalog_->text());
        if (!path.isEmpty()) sparseCatalog_->setText(path);
    });
    solverLayout->addWidget(new QLabel(tr("少星点星表目录")), 4, 0);
    solverLayout->addWidget(sparseCatalog_, 4, 1);
    solverLayout->addWidget(catalogBrowse, 4, 2);
    astapCatalog_ = new QLineEdit(solverContent);
    astapCatalog_->setPlaceholderText(tr("自动按视场选择星库；可填写目录覆盖"));
    auto* astapCatalogBrowse = new QPushButton(tr("浏览…"), solverContent);
    connect(astapCatalogBrowse, &QPushButton::clicked, this, [this] {
        const auto path = QFileDialog::getExistingDirectory(this, tr("选择 ASTAP 星库目录"), astapCatalog_->text());
        if (!path.isEmpty()) astapCatalog_->setText(path);
    });
    solverLayout->addWidget(new QLabel(tr("ASTAP 星库目录")), 5, 0);
    solverLayout->addWidget(astapCatalog_, 5, 1);
    solverLayout->addWidget(astapCatalogBrowse, 5, 2);
    configurationLayout->addWidget(new CollapsibleSection(
        tr("解析器"), solverContent, QStringLiteral("plateSolverSection"),
        settingsPrefix_ + QStringLiteral("/sections/solver"), true,
        configurationWidget_));

    auto* searchContent = new QWidget(configurationWidget_);
    auto* search = new QFormLayout(searchContent);
    attempts_ = new QSpinBox(searchContent); attempts_->setRange(1, 10); attempts_->setValue(2);
    timeoutSeconds_ = new QSpinBox(searchContent); timeoutSeconds_->setRange(5, 600); timeoutSeconds_->setValue(90); timeoutSeconds_->setSuffix(tr(" 秒"));
    searchRadius_ = new QDoubleSpinBox(searchContent); searchRadius_->setRange(0.1, 180); searchRadius_->setValue(30); searchRadius_->setSuffix(QStringLiteral("°"));
    downsample_ = new QSpinBox(searchContent); downsample_->setRange(0, 8); downsample_->setSpecialValueText(tr("自动"));
    maximumStars_ = new QSpinBox(searchContent); maximumStars_->setRange(20, 10'000); maximumStars_->setValue(500);
    blind_ = new QCheckBox(tr("忽略坐标提示，进行盲解（ASTAP）"), searchContent);
    search->addRow(tr("尝试次数"), attempts_); search->addRow(tr("单次超时"), timeoutSeconds_);
    search->addRow(tr("搜索半径"), searchRadius_); search->addRow(tr("降采样"), downsample_);
    sparseRadius_ = new QDoubleSpinBox(searchContent);
    sparseRadius_->setRange(0.05, 6.0); sparseRadius_->setValue(3.0); sparseRadius_->setSuffix(QStringLiteral("°"));
    search->addRow(tr("少星点搜索半径"), sparseRadius_);
    search->addRow(tr("最多使用星数"), maximumStars_); search->addRow(QString{}, blind_);
    configurationLayout->addWidget(new CollapsibleSection(
        tr("搜索参数"), searchContent, QStringLiteral("plateSearchSection"),
        settingsPrefix_ + QStringLiteral("/sections/search"), false,
        configurationWidget_));
    root->addWidget(configurationWidget_);
    externalConfigurationHint_ = new QLabel(
        tr("解析器路径、回退策略与搜索参数位于“选项 → 解析设置”。"), this);
    externalConfigurationHint_->setObjectName(
        QStringLiteral("plateSolveExternalConfigurationHint"));
    externalConfigurationHint_->setWordWrap(true);
    externalConfigurationHint_->setProperty("muted", true);
    externalConfigurationHint_->hide();
    root->addWidget(externalConfigurationHint_);

    auto* opticsContent = new QWidget(this);
    auto* optics = new QFormLayout(opticsContent);
    focalLength_ = new QDoubleSpinBox(opticsContent); focalLength_->setRange(1, 100'000); focalLength_->setValue(1000); focalLength_->setSuffix(tr(" mm"));
    focalLength_->setObjectName(QStringLiteral("plateSolveFocalLength"));
    focalLength_->setReadOnly(mountActionsEnabled_);
    focalLength_->setButtonSymbols(mountActionsEnabled_
        ? QAbstractSpinBox::NoButtons : QAbstractSpinBox::UpDownArrows);
    focalLength_->setToolTip(mountActionsEnabled_
        ? tr("统一读取“选项 → 设备设置”中的有效焦距。")
        : tr("附加相机/寻星镜独立焦距；按具体镜头保存。"));
    pixelSize_ = new QDoubleSpinBox(opticsContent); pixelSize_->setRange(0.01, 100); pixelSize_->setDecimals(3); pixelSize_->setValue(2.4); pixelSize_->setSuffix(tr(" µm"));
    pixelSize_->setObjectName(QStringLiteral("plateSolvePixelSize"));
    pixelSize_->setToolTip(tr("填写相机未合并时的像元尺寸。已连接相机时自动读取原始像元和 Bin，解析时只计入一次合并倍率。"));
    fieldOfView_ = new QLabel(tr("连接相机后计算"), opticsContent);
    raHint_ = new QDoubleSpinBox(opticsContent); raHint_->setRange(0, 24); raHint_->setDecimals(8); raHint_->setWrapping(true); raHint_->setSuffix(tr(" h"));
    decHint_ = new QDoubleSpinBox(opticsContent); decHint_->setRange(-90, 90); decHint_->setDecimals(7); decHint_->setSuffix(QStringLiteral("°"));
    auto* mountHint = new QPushButton(tr("从赤道仪读取坐标"), opticsContent);
    optics->addRow(mountActionsEnabled_ ? tr("全局有效焦距")
                                       : tr("附加镜头焦距"), focalLength_);
    optics->addRow(tr("相机原始像元"), pixelSize_);
    optics->addRow(tr("当前视场"), fieldOfView_); optics->addRow(tr("RA 提示 / 目标"), raHint_);
    optics->addRow(tr("Dec 提示 / 目标"), decHint_); optics->addRow(QString{}, mountHint);
    root->addWidget(new CollapsibleSection(
        tr("坐标与光学参数"), opticsContent, QStringLiteral("plateOpticsSection"),
        settingsPrefix_ + QStringLiteral("/sections/optics"), true, this));

    auto* actions = new QGridLayout;
    auto* current = new QPushButton(tr("解析当前画面"), this); current->setObjectName(QStringLiteral("solveCurrentFrameButton"));
    auto* file = new QPushButton(tr("选择图像并解析"), this);
    auto* sync = new QPushButton(tr("解析并同步赤道仪"), this);
    auto* center = new QPushButton(tr("解析、同步并回指目标"), this);
    syncDetectedTargetButton_ = new QPushButton(
        tr("按已识别目标轮廓同步赤道仪"), this);
    syncDetectedTargetButton_->setObjectName(
        QStringLiteral("syncMountFromDetectedTargetButton"));
    syncDetectedTargetButton_->setToolTip(
        tr("日月行星已在画面内且轮廓可靠时，以目标当前星历坐标和轮廓中心反算主镜光轴坐标，再同步给赤道仪；不会移动赤道仪。"));
    syncDetectedTargetButton_->setEnabled(false);
    actions->addWidget(current, 0, 0); actions->addWidget(file, 0, 1);
    actions->addWidget(sync, 1, 0); actions->addWidget(center, 1, 1);
    actions->addWidget(syncDetectedTargetButton_, 2, 0, 1, 2);
    root->addLayout(actions);
    sync->setVisible(mountActionsEnabled_);
    center->setVisible(mountActionsEnabled_);
    syncDetectedTargetButton_->setVisible(mountActionsEnabled_);
    mountHint->setVisible(mountActionsEnabled_);
    status_ = new QLabel(
        mountActionsEnabled_
            ? tr("就绪；解析使用未拉伸原始帧。")
            : tr("附加相机独立解析；结果只用于寻星镜标注，不会同步或移动赤道仪。"),
        this);
    status_->setWordWrap(true); status_->setObjectName(QStringLiteral("plateSolveStatus"));
    coordinates_ = new QLabel(tr("尚无解析结果"), this); coordinates_->setWordWrap(true);
    log_ = new QPlainTextEdit(this); log_->setReadOnly(true); log_->setMaximumBlockCount(1000); log_->setMinimumHeight(100);
    root->addWidget(status_); root->addWidget(coordinates_); root->addWidget(log_, 1);
    process_ = new QProcess(this);

    connect(astapBrowse, &QPushButton::clicked, this, [this] { browseExecutable(astapPath_, tr("选择 ASTAP 命令行程序")); });
    connect(ps3Browse, &QPushButton::clicked, this, [this] { browseExecutable(plateSolve3Path_, tr("选择 PlateSolve3 程序")); });
    connect(mountHint, &QPushButton::clicked, this, [this] { readMountHint(); });
    connect(current, &QPushButton::clicked, this, [this] { solveCurrent(false, false); });
    connect(file, &QPushButton::clicked, this, [this] { chooseImage(); });
    connect(sync, &QPushButton::clicked, this, [this] { solveCurrent(true, false); });
    connect(center, &QPushButton::clicked, this, [this] { solveCurrent(true, true); });
    connect(syncDetectedTargetButton_, &QPushButton::clicked, this, [this] {
        if (!detectedTargetSync_) {
            showResult(false, tr("尚未配置目标轮廓同步。"));
            return;
        }
        syncDetectedTargetButton_->setEnabled(false);
        status_->setStyleSheet({});
        status_->setText(tr("正在根据目标轮廓中心反算主镜光轴并同步赤道仪…"));
        detectedTargetSync_([this](bool success, const QString& message) {
            syncDetectedTargetButton_->setEnabled(true);
            showResult(success, message);
        });
    });
    connect(process_, &QProcess::readyReadStandardOutput, this, [this] { log_->appendPlainText(QString::fromLocal8Bit(process_->readAllStandardOutput())); });
    connect(process_, &QProcess::readyReadStandardError, this, [this] { log_->appendPlainText(QString::fromLocal8Bit(process_->readAllStandardError())); });
    connect(process_, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
            [this](int code, QProcess::ExitStatus) { finishProcess(code); });
    connect(process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) finishProcess(-1);
    });
    restoreSettings();
    connect(astapCatalog_, &QLineEdit::textChanged, this, [this] { saveSettings(); });
    connect(sparseCatalog_, &QLineEdit::textChanged, this, [this] { saveSettings(); });
    connect(astapPath_, &QLineEdit::textChanged, this, [this] { saveSettings(); });
    restoreLastResult();
}

void PlateSolvePanel::setFrameProvider(FrameProvider provider) { frameProvider_ = std::move(provider); }
void PlateSolvePanel::setOpticsProvider(OpticsProvider provider) { opticsProvider_ = std::move(provider); }
void PlateSolvePanel::setMountRead(MountRead reader) { mountRead_ = std::move(reader); }
void PlateSolvePanel::setMountSync(MountAction action) { mountSync_ = std::move(action); }
void PlateSolvePanel::setMountSlew(MountAction action) { mountSlew_ = std::move(action); }
void PlateSolvePanel::setSolutionHandler(SolutionHandler handler) { solutionHandler_ = std::move(handler); }
void PlateSolvePanel::setDetectedTargetSync(DetectedTargetSync action)
{
    detectedTargetSync_ = std::move(action);
    if (syncDetectedTargetButton_)
        syncDetectedTargetButton_->setEnabled(static_cast<bool>(detectedTargetSync_));
}

QWidget* PlateSolvePanel::takeConfigurationWidget(QWidget* newParent)
{
    if (!configurationWidget_ || !newParent) return configurationWidget_;
    if (configurationWidget_->parentWidget() == this) {
        if (layout()) layout()->removeWidget(configurationWidget_);
        configurationWidget_->setParent(newParent);
        configurationWidget_->show();
        if (externalConfigurationHint_) externalConfigurationHint_->show();
    }
    return configurationWidget_;
}

void PlateSolvePanel::solveAndCenterTarget(double rightAscensionHours,
                                           double declinationDegrees,
                                           int maximumCorrections,
                                           double toleranceArcminutes,
                                           CenterCompletion completion)
{
    if (!std::isfinite(rightAscensionHours) || rightAscensionHours < 0.0 ||
        rightAscensionHours >= 24.0 || !std::isfinite(declinationDegrees) ||
        declinationDegrees < -90.0 || declinationDegrees > 90.0) {
        if (completion) completion(false, tr("目标坐标无效，无法开始闭环居中。"));
        return;
    }
    if (process_->state() != QProcess::NotRunning || closedLoopActive_) {
        if (completion) completion(false, tr("已有解析或居中任务正在运行。"));
        return;
    }
    if (!frameProvider_) {
        if (completion) completion(false, tr("当前预览不可用。"));
        return;
    }
    const auto frame = frameProvider_();
    if (!frame || !frame->data) {
        if (completion) completion(false, tr("还没有收到可解析的相机帧，请先打开预览。"));
        return;
    }
    closedLoopActive_ = true;
    closedLoopCorrectionsRemaining_ = std::max(1, maximumCorrections);
    closedLoopToleranceDegrees_ = std::max(0.05, toleranceArcminutes) / 60.0;
    closedLoopRightAscensionHours_ = rightAscensionHours;
    closedLoopDeclinationDegrees_ = declinationDegrees;
    centerCompletion_ = std::move(completion);
    raHint_->setValue(rightAscensionHours);
    decHint_->setValue(declinationDegrees);
    solveCurrent(true, true);
}

void PlateSolvePanel::browseExecutable(QLineEdit* target, const QString& title)
{
    const auto path = QFileDialog::getOpenFileName(this, title, QFileInfo(target->text()).absolutePath(), tr("程序 (*.exe);;所有文件 (*)"));
    if (!path.isEmpty()) target->setText(QDir::toNativeSeparators(path));
}

void PlateSolvePanel::chooseImage()
{
    const auto path = QFileDialog::getOpenFileName(this, tr("选择待解析图像"), {}, tr("天文图像 (*.fits *.fit *.fts *.xisf *.tif *.tiff *.png *.jpg *.jpeg);;所有文件 (*)"));
    if (!path.isEmpty()) solveFile(path);
}

void PlateSolvePanel::solveFile(const QString& path, CenterCompletion completion)
{
    if (process_->state() != QProcess::NotRunning || closedLoopActive_) {
        const auto message = tr("已有解析任务正在运行。");
        if (completion) completion(false, message);
        else status_->setText(message);
        return;
    }
    fileCompletion_ = std::move(completion);
    beginSolve(path, false, false);
}

void PlateSolvePanel::readMountHint()
{
    if (!mountRead_) { showResult(false, tr("尚未配置赤道仪连接。")); return; }
    status_->setText(tr("正在读取赤道仪坐标…"));
    mountRead_([this](bool ok, double ra, double dec, const QString& error) {
        if (!ok) { showResult(false, error); return; }
        raHint_->setValue(ra); decHint_->setValue(dec);
        status_->setText(tr("已从赤道仪读取坐标。"));
    });
}

void PlateSolvePanel::solveCurrent(bool sync, bool reslew)
{
    if (!frameProvider_) {
        const auto message = tr("当前预览不可用。");
        showResult(false, message);
        finishClosedLoopFailure(message);
        return;
    }
    const auto frame = frameProvider_();
    if (!frame || !frame->data) {
        const auto message = tr("还没有收到可解析的预览画面，请先打开预览并等待新帧。");
        showResult(false, message);
        finishClosedLoopFailure(message);
        return;
    }
    auto source = *frame;
    const auto bytesPerSourcePixel = bytesPerPixel(source.descriptor.pixelFormat);
    const auto width = static_cast<std::size_t>(source.descriptor.width);
    const auto height = static_cast<std::size_t>(source.descriptor.height);
    const auto maximumSize = std::numeric_limits<std::size_t>::max();
    if (width == 0 || height == 0 || bytesPerSourcePixel == 0 ||
        width > maximumSize / bytesPerSourcePixel) {
        const auto message = tr("当前相机帧尺寸或像素格式无效，已拒绝交给解析器。");
        showResult(false, message);
        finishClosedLoopFailure(message);
        return;
    }
    const auto packedSourceStride = width * bytesPerSourcePixel;
    const auto sourceStride = std::max<std::size_t>(
        source.descriptor.strideBytes, packedSourceStride);
    if (sourceStride > std::numeric_limits<std::uint32_t>::max() ||
        height > maximumSize / sourceStride) {
        const auto message = tr("当前相机帧步幅或数据长度超出解析器支持范围。");
        showResult(false, message);
        finishClosedLoopFailure(message);
        return;
    }
    const auto requiredSourceBytes = sourceStride * height;
    if (source.data->size() < requiredSourceBytes) {
        const auto message = tr("当前相机帧尺寸或数据长度无效，已拒绝交给解析器。");
        showResult(false, message);
        finishClosedLoopFailure(message);
        return;
    }
    if (sourceStride != packedSourceStride) {
        auto packed = std::make_shared<std::vector<std::byte>>(
            packedSourceStride * height);
        for (std::uint32_t row = 0; row < source.descriptor.height; ++row) {
            std::memcpy(packed->data() + row * packedSourceStride,
                        source.data->data() + row * sourceStride,
                        packedSourceStride);
        }
        source.data = std::move(packed);
        source.descriptor.strideBytes =
            static_cast<std::uint32_t>(packedSourceStride);
    }
    if (closedLoopActive_) {
        closedLoopLastFrameSequence_ = source.descriptor.sequence;
        closedLoopLastFrameReceivedAt_ = source.descriptor.receivedAt;
    }
    if (source.descriptor.pixelFormat == PixelFormat::Rgb24 || source.descriptor.pixelFormat == PixelFormat::Bgr24) {
        auto mono = std::make_shared<std::vector<std::byte>>(width * height);
        for (std::size_t i = 0; i < mono->size(); ++i) (*mono)[i] = (*source.data)[i * 3 + 1];
        source.data = std::move(mono); source.descriptor.pixelFormat = PixelFormat::Mono8; source.descriptor.strideBytes = source.descriptor.width;
    }
    const auto root = newSolveDirectory();
    QDir{}.mkpath(root);
    try {
        FitsSequenceWriter writer;
        const auto base = std::filesystem::path(QDir::toNativeSeparators(root + QStringLiteral("/current.fits")).toStdWString());
        writer.open(base, source.descriptor.width, source.descriptor.height, source.descriptor.pixelFormat,
                    {"", "PlanetCapture current preview image", ""});
        const auto expected = static_cast<std::size_t>(source.descriptor.width) * source.descriptor.height * bytesPerPixel(source.descriptor.pixelFormat);
        if (source.data->size() < expected) throw std::runtime_error("Current frame payload is incomplete");
        writer.appendFrame(std::span<const std::byte>(source.data->data(), expected), source.descriptor.utcReceivedAt);
        writer.close();
        beginSolve(root + QStringLiteral("/current_000001.fits"), sync, reslew, true);
    } catch (const std::exception& error) {
        const auto message = QString::fromUtf8(error.what());
        showResult(false, message);
        finishClosedLoopFailure(message);
    }
}

void PlateSolvePanel::beginSolve(const QString& sourceImage, bool sync, bool reslew, bool privateCopy)
{
    if (process_->state() != QProcess::NotRunning) {
        const auto message = tr("已有解析任务正在运行。");
        showResult(false, message);
        finishClosedLoopFailure(message);
        return;
    }
    const auto root = privateCopy ? QFileInfo(sourceImage).absolutePath() : newSolveDirectory();
    QDir{}.mkpath(root);
    const auto destination = root + QLatin1Char('/') + QFileInfo(sourceImage).fileName();
    if (QFileInfo(sourceImage).absoluteFilePath() != QFileInfo(destination).absoluteFilePath() && !QFile::copy(sourceImage, destination)) {
        const auto message = tr("无法把图像复制到解析工作目录。");
        showResult(false, message);
        finishClosedLoopFailure(message);
        return;
    }
    workingDirectory_ = root;
    workingImage_ = QFileInfo(sourceImage).absoluteFilePath() == QFileInfo(destination).absoluteFilePath() ? sourceImage : destination;
    auto optics = opticsProvider_ ? opticsProvider_() : SolverOptics{};
    if (optics.nativePitchUm > 0) pixelSize_->setValue(optics.nativePitchUm);
    else optics.nativePitchUm = pixelSize_->value();
    if (optics.focalMm > 0) focalLength_->setValue(optics.focalMm);
    else optics.focalMm = focalLength_->value();
    imageGeometry_ = solverImageGeometry(workingImage_, optics);
    const auto [size, sx, sy, fieldW, fieldH] = imageGeometry_;
    fieldOfView_->setText(fieldW > 0 && fieldH > 0
        ? tr("%1° × %2°（%3 × %4 px）").arg(fieldW, 0, 'f', 4).arg(fieldH, 0, 'f', 4).arg(size.width()).arg(size.height())
        : tr("请先连接相机或输入光学参数"));
    astapCatalogDirectory_ = astapCatalog_->text().trimmed();
    if (astapCatalogDirectory_.isEmpty())
        astapCatalogDirectory_ = automaticAstapCatalog(solverPath(static_cast<int>(PlateSolverKind::Astap), astapPath_, plateSolve3Path_), imageGeometry_);
    recommendedDownsample_ = !astapCatalogDirectory_.isEmpty() && QFileInfo::exists(astapCatalogDirectory_ + "/d80_0101.1476")
        ? 0 : std::clamp(static_cast<int>(std::ceil(std::max(size.width(), size.height()) / 1600.)), 1, downsample_->maximum());
    currentSolver_ = primarySolver_->currentData().toInt(); remainingAttempts_ = attempts_->value();
    effectiveDownsample_ = downsample_->value() > 0 ? downsample_->value() : recommendedDownsample_;
    attemptedAstapDownsamples_.clear();
    fallbackTried_ = false;
    syncAfterSolve_ = sync; reslewAfterSolve_ = reslew; targetRa_ = raHint_->value(); targetDec_ = decHint_->value();
    log_->clear(); saveSettings(); launchAttempt();
}

void PlateSolvePanel::launchAttempt()
{
    process_->setProperty("resultPath", QVariant{});
    const auto executable = solverPath(currentSolver_, astapPath_, plateSolve3Path_);
    if (!QFileInfo::exists(executable)) { finishProcess(-1); return; }
    if (solverKind(currentSolver_) == PlateSolverKind::Astap)
        attemptedAstapDownsamples_.insert(effectiveDownsample_);
    PlateSolveRequest request;
    request.imagePath = std::filesystem::path(QDir::toNativeSeparators(workingImage_).toStdWString());
    request.hintRightAscensionHours = raHint_->value(); request.hintDeclinationDegrees = decHint_->value();
    request.fieldWidthDegrees = imageGeometry_.widthDegrees;
    request.fieldHeightDegrees = imageGeometry_.heightDegrees;
    if (request.fieldWidthDegrees <= 0) request.fieldWidthDegrees = 1.0;
    if (request.fieldHeightDegrees <= 0) request.fieldHeightDegrees = request.fieldWidthDegrees;
    request.searchRadiusDegrees = searchRadius_->value(); request.downsample = effectiveDownsample_; request.maximumStars = maximumStars_->value();
    request.blind = blind_->isChecked() || fallbackTried_;
    if (solverKind(currentSolver_) == PlateSolverKind::Astap)
        request.catalogDirectory = astapCatalogDirectory_.toStdWString();
    if (solverKind(currentSolver_) == PlateSolverKind::Sparse) {
        request.blind = false;
        request.searchRadiusDegrees = sparseRadius_->value();
        request.pixelScaleArcseconds = imageGeometry_.scaleX;
        const QString catalog = sparseCatalog_->text().trimmed();
        request.catalogDirectory = (catalog.isEmpty() ? defaultSparseCatalog(
            solverPath(static_cast<int>(PlateSolverKind::Astap), astapPath_, plateSolve3Path_)) : catalog).toStdWString();
        remainingAttempts_ = 1;
    }
    try {
        const auto specification = buildPlateSolverProcess(solverKind(currentSolver_),
            std::filesystem::path(QDir::toNativeSeparators(executable).toStdWString()), request);
        status_->setText(tr("正在使用 %1%2（剩余尝试 %3 次）…")
            .arg(QString::fromStdString(plateSolverName(solverKind(currentSolver_))))
            .arg(fallbackTried_ ? (request.blind && solverKind(currentSolver_) == PlateSolverKind::Astap ? tr("盲解回退") : tr("回退解析")) : tr("解析"))
            .arg(remainingAttempts_));
        process_->setWorkingDirectory(QFileInfo(executable).absolutePath());
        QStringList arguments; for (const auto& arg : specification.arguments) arguments.push_back(QString::fromStdString(arg));
        const auto invocation = fieldOfView_->text() + "\n" + QDir::toNativeSeparators(executable) + " " + arguments.join(' ');
        log_->appendPlainText(invocation);
        QFile trace(workingDirectory_ + "/invocations.log");
        if (trace.open(QIODevice::WriteOnly | QIODevice::Append)) trace.write((invocation + '\n').toUtf8());
        process_->setProperty("resultPath", QString::fromStdWString(specification.resultPath.wstring()));
        // A retry reuses the FITS path. Never parse an earlier attempt's
        // result if this invocation exits without writing a new one.
        QFile::remove(QString::fromStdWString(specification.resultPath.wstring()));
        if (solverKind(currentSolver_) == PlateSolverKind::Astap) {
            const QFileInfo image(workingImage_);
            QFile::remove(image.absolutePath() + QLatin1Char('/') +
                          image.completeBaseName() + QStringLiteral(".log"));
        }
        const auto token = ++solveToken_;
        process_->start(executable, arguments);
        QTimer::singleShot(timeoutSeconds_->value() * 1000, this, [this, token] {
            if (token == solveToken_ && process_->state() != QProcess::NotRunning) {
                log_->appendPlainText(tr("解析超时，已终止本次尝试。"));
                process_->kill();
            }
        });
    } catch (const std::exception& error) {
        const auto message = QString::fromUtf8(error.what());
        showResult(false, message);
        finishClosedLoopFailure(message);
    }
}

void PlateSolvePanel::finishProcess(int exitCode)
{
    ++solveToken_;
    auto path = process_->property("resultPath").toString();
    if (exitCode >= 0 && !QFileInfo::exists(path) &&
        solverKind(currentSolver_) == PlateSolverKind::PlateSolve3) {
        // PlateSolve3 3.80 currently writes *_PS3.txt, while some distributed
        // command-line documentation and older builds specify <stem>.txt.
        // Accept both in the isolated per-attempt directory.
        const QFileInfo image(workingImage_);
        const auto legacyPath = image.absolutePath() + QLatin1Char('/') +
                                image.completeBaseName() + QStringLiteral(".txt");
        if (QFileInfo::exists(legacyPath)) path = legacyPath;
    }
    PlateSolveResult result;
    if (exitCode >= 0 && QFileInfo::exists(path)) {
        QFile file(path);
        if (file.open(QIODevice::ReadOnly)) {
            const auto bytes = file.readAll();
            const auto kind = solverKind(currentSolver_);
            result = kind == PlateSolverKind::PlateSolve3
                ? parsePlateSolve3Result(std::string_view(bytes.constData(), bytes.size()))
                : parseAstapResult(std::string_view(bytes.constData(), bytes.size()));
            if (kind == PlateSolverKind::Sparse) result.method = plateSolverName(kind);
        }
    }
    if (!result.success) {
        QString astapLog;
        if (solverKind(currentSolver_) == PlateSolverKind::Astap) {
            const QFileInfo image(workingImage_);
            QFile diagnosticFile(image.absolutePath() + QLatin1Char('/') +
                                 image.completeBaseName() + QStringLiteral(".log"));
            if (diagnosticFile.open(QIODevice::ReadOnly)) {
                astapLog = QString::fromLocal8Bit(diagnosticFile.readAll());
                for (const auto& line : astapLog.split(QLatin1Char('\n'))) {
                    if (line.contains(QStringLiteral("stars found"), Qt::CaseInsensitive) ||
                        line.contains(QStringLiteral("stars,"), Qt::CaseInsensitive) ||
                        line.contains(QStringLiteral("No solution found"), Qt::CaseInsensitive) ||
                        line.contains(QStringLiteral("downsampling"), Qt::CaseInsensitive))
                        log_->appendPlainText(line.trimmed());
                }
            }
        }
        if (!result.error.empty())
            log_->appendPlainText(tr("%1 失败：%2")
                .arg(QString::fromStdString(plateSolverName(solverKind(currentSolver_))),
                     QString::fromStdString(result.error)));
        if (!result.warning.empty())
            log_->appendPlainText(QString::fromStdString(result.warning));
        if (solverKind(currentSolver_) == PlateSolverKind::Astap) {
            const auto diagnostic = QString::fromStdString(
                result.error + " " + result.warning) + QLatin1Char(' ') + astapLog;
            const int practicalMaximum = std::min(
                downsample_->maximum(),
                std::max(effectiveDownsample_,
                         std::max(4, recommendedDownsample_ + 1)));
            int nextDownsample = recommendAstapRetryDownsample(
                effectiveDownsample_, diagnostic.toStdString(),
                practicalMaximum);
            if (nextDownsample == effectiveDownsample_ ||
                attemptedAstapDownsamples_.contains(nextDownsample)) {
                nextDownsample = effectiveDownsample_;
                // An unchanged retry of the same FITS image cannot create
                // missing stars. Explore an untried sampling scale instead.
                for (int distance = 1; distance <= practicalMaximum; ++distance) {
                    const int higher = effectiveDownsample_ + distance;
                    const int lower = effectiveDownsample_ - distance;
                    if (higher <= practicalMaximum &&
                        !attemptedAstapDownsamples_.contains(higher)) {
                        nextDownsample = higher;
                        break;
                    }
                    if (lower >= 1 &&
                        !attemptedAstapDownsamples_.contains(lower)) {
                        nextDownsample = lower;
                        break;
                    }
                }
            }
            if (nextDownsample != effectiveDownsample_ && remainingAttempts_ > 1) {
                effectiveDownsample_ = nextDownsample;
                log_->appendPlainText(
                    tr("ASTAP 改用尚未尝试的 %1× 降采样重试。").arg(effectiveDownsample_));
            } else if (nextDownsample == effectiveDownsample_) {
                remainingAttempts_ = 1;
            }
        }
        if (--remainingAttempts_ > 0) { launchAttempt(); return; }
        const auto fallback = fallbackSolver_->currentData().toInt();
        const bool canBlindRetrySameAstap = fallback == currentSolver_ &&
            solverKind(currentSolver_) == PlateSolverKind::Astap && !blind_->isChecked();
        if (fallbackEnabled_->isChecked() && !fallbackTried_ &&
            (fallback != currentSolver_ || canBlindRetrySameAstap)) {
            fallbackTried_ = true; currentSolver_ = fallback;
            remainingAttempts_ = attempts_->value();
            attemptedAstapDownsamples_.clear();
            launchAttempt(); return;
        }
        const auto error = exitCode < 0
            ? tr("解析器无法启动，请检查程序路径。")
            : tr("解析失败。原始图像与日志保留在：%1").arg(workingDirectory_);
        showResult(false, error);
        if (closedLoopActive_) {
            closedLoopActive_ = false;
            auto completion = std::move(centerCompletion_);
            centerCompletion_ = {};
            if (completion) completion(false, error);
        }
        return;
    }
    saveLastResult(result);
    coordinates_->setText(resultSummary(result));
    log_->appendPlainText(QString::fromStdString(result.warning));
    const auto complete = [this, result](bool ok, const QString& error) {
        if (solutionHandler_) solutionHandler_(result);
        if (!ok) {
            showResult(false, error);
            if (closedLoopActive_) {
                closedLoopActive_ = false;
                auto completion = std::move(centerCompletion_);
                centerCompletion_ = {};
                if (completion) completion(false, error);
            }
            return;
        }
        if (!closedLoopActive_) {
            showResult(true, tr("解析及赤道仪操作完成。"));
            return;
        }
        const double errorDegrees = angularSeparationDegrees(
            result.rightAscensionHours, result.declinationDegrees,
            closedLoopRightAscensionHours_, closedLoopDeclinationDegrees_);
        if (errorDegrees <= closedLoopToleranceDegrees_) {
            closedLoopActive_ = false;
            const auto message = tr("闭环居中完成，残差 %1′。")
                .arg(errorDegrees * 60.0, 0, 'f', 2);
            showResult(true, message);
            auto completion = std::move(centerCompletion_);
            centerCompletion_ = {};
            if (completion) completion(true, message);
            return;
        }
        --closedLoopCorrectionsRemaining_;
        if (closedLoopCorrectionsRemaining_ <= 0) {
            closedLoopActive_ = false;
            const auto message = tr("已达到最大校正次数，最后残差 %1′。")
                .arg(errorDegrees * 60.0, 0, 'f', 2);
            showResult(false, message);
            auto completion = std::move(centerCompletion_);
            centerCompletion_ = {};
            if (completion) completion(false, message);
            return;
        }
        status_->setText(tr("残差 %1′，等待新画面后继续闭环解析…")
            .arg(errorDegrees * 60.0, 0, 'f', 2));
        const auto maximumWaitSeconds =
            std::clamp(timeoutSeconds_->value(), 10, 120);
        closedLoopFreshFrameDeadline_ = std::chrono::steady_clock::now() +
            std::chrono::seconds(maximumWaitSeconds);
        QTimer::singleShot(1800, this,
                           [this] { waitForFreshClosedLoopFrame(); });
    };
    if (syncAfterSolve_ && mountSync_) {
        mountSync_(result.rightAscensionHours, result.declinationDegrees,
            [this, complete](bool ok, const QString& error) {
                if (!ok || !reslewAfterSolve_ || !mountSlew_) { complete(ok, error); return; }
                mountSlew_(targetRa_, targetDec_, complete);
            });
    } else complete(true, {});
}

void PlateSolvePanel::showResult(bool success, const QString& message)
{
    status_->setText(message); status_->setStyleSheet(success ? QString{} : QStringLiteral("color:#ff7366;"));
    auto callback = std::exchange(fileCompletion_, {});
    if (callback) callback(success, message);
}

void PlateSolvePanel::finishClosedLoopFailure(const QString& message)
{
    if (!closedLoopActive_) return;
    closedLoopActive_ = false;
    auto completion = std::move(centerCompletion_);
    centerCompletion_ = {};
    if (completion) completion(false, message);
}

void PlateSolvePanel::waitForFreshClosedLoopFrame()
{
    if (!closedLoopActive_) return;
    const auto frame = frameProvider_ ? frameProvider_() : std::nullopt;
    const bool fresh = frame && frame->data &&
        (frame->descriptor.sequence != closedLoopLastFrameSequence_ ||
         frame->descriptor.receivedAt > closedLoopLastFrameReceivedAt_);
    if (fresh) {
        raHint_->setValue(closedLoopRightAscensionHours_);
        decHint_->setValue(closedLoopDeclinationDegrees_);
        solveCurrent(true, true);
        return;
    }
    if (std::chrono::steady_clock::now() >= closedLoopFreshFrameDeadline_) {
        finishClosedLoopFailure(
            tr("赤道仪校正后一直没有收到新相机帧，闭环居中已停止；请检查预览、曝光或相机连接。"));
        return;
    }
    status_->setText(tr("赤道仪已校正，正在等待曝光完成后的新画面…"));
    QTimer::singleShot(250, this,
                       [this] { waitForFreshClosedLoopFrame(); });
}

void PlateSolvePanel::saveSettings() const
{
    QSettings s; s.beginGroup(settingsPrefix_);
    s.setValue("primary", primarySolver_->currentData()); s.setValue("fallback", fallbackSolver_->currentData());
    s.setValue("sparseCatalog", sparseCatalog_->text());
    s.setValue("astapCatalog", astapCatalog_->text());
    s.setValue("astapPathVersion", 2);
    s.setValue("sparseRadius", sparseRadius_->value());
    s.setValue("fallbackEnabled", fallbackEnabled_->isChecked()); s.setValue("astap", astapPath_->text()); s.setValue("ps3", plateSolve3Path_->text());
    s.setValue("attempts", attempts_->value()); s.setValue("timeout", timeoutSeconds_->value()); s.setValue("radius", searchRadius_->value());
    s.setValue("downsample", downsample_->value()); s.setValue("stars", maximumStars_->value());
    s.setValue("nativePixelSize", pixelSize_->value()); s.setValue("focalLength", focalLength_->value()); s.setValue("blind", blind_->isChecked());
    s.setValue("raHint", raHint_->value()); s.setValue("decHint", decHint_->value());
    s.endGroup();
}
void PlateSolvePanel::restoreSettings()
{
    QSettings s; s.beginGroup(settingsPrefix_);
    const int primaryIndex = primarySolver_->findData(s.value("primary", 0));
    sparseCatalog_->setText(s.value("sparseCatalog").toString());
    astapCatalog_->setText(s.value("astapCatalog").toString());
    sparseRadius_->setValue(s.value("sparseRadius", 3.0).toDouble());
    const int fallbackIndex = fallbackSolver_->findData(
        s.value("fallback", fallbackSolver_->currentData()));
    primarySolver_->setCurrentIndex(primaryIndex >= 0 ? primaryIndex : 0);
    fallbackSolver_->setCurrentIndex(fallbackIndex >= 0 ? fallbackIndex : 0);
    fallbackEnabled_->setChecked(s.value("fallbackEnabled", true).toBool()); astapPath_->setText(s.value("astap", astapPath_->text()).toString()); plateSolve3Path_->setText(s.value("ps3", plateSolve3Path_->text()).toString());
    if (!s.contains("astapPathVersion") && QDir::fromNativeSeparators(astapPath_->text()).compare("C:/astap/astap_cli.exe", Qt::CaseInsensitive) == 0)
        astapPath_->clear();
    attempts_->setValue(s.value("attempts", 2).toInt()); timeoutSeconds_->setValue(s.value("timeout", 90).toInt()); searchRadius_->setValue(s.value("radius", 30).toDouble());
    downsample_->setValue(s.value("downsample", 0).toInt()); maximumStars_->setValue(s.value("stars", 500).toInt());
    pixelSize_->setValue(s.value("nativePixelSize", s.value("pixelSize", 2.4)).toDouble()); focalLength_->setValue(s.value("focalLength", mountActionsEnabled_ ? 1000.0 : 200.0).toDouble()); blind_->setChecked(s.value("blind", false).toBool());
    raHint_->setValue(s.value("raHint", 0.0).toDouble()); decHint_->setValue(s.value("decHint", 0.0).toDouble());
    s.endGroup();
}

void PlateSolvePanel::saveLastResult(const PlateSolveResult& result) const
{
    QSettings settings;
    settings.beginGroup(settingsPrefix_);
    settings.setValue(QStringLiteral("last/valid"), result.success);
    settings.setValue(QStringLiteral("last/rightAscensionHours"), result.rightAscensionHours);
    settings.setValue(QStringLiteral("last/declinationDegrees"), result.declinationDegrees);
    settings.setValue(QStringLiteral("last/pixelScaleArcseconds"), result.pixelScaleArcseconds);
    settings.setValue(QStringLiteral("last/rotationDegrees"), result.rotationDegrees);
    settings.setValue(QStringLiteral("last/mirrored"), result.mirrored);
    settings.setValue(QStringLiteral("last/matchedStars"), result.matchedStars);
    settings.setValue(QStringLiteral("last/method"), QString::fromStdString(result.method));
    settings.setValue(QStringLiteral("last/savedAtUtc"),
                      QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    settings.endGroup();
}

void PlateSolvePanel::restoreLastResult()
{
    QSettings settings;
    settings.beginGroup(settingsPrefix_);
    if (!settings.value(QStringLiteral("last/valid"), false).toBool()) {
        settings.endGroup();
        return;
    }
    PlateSolveResult result;
    result.success = true;
    result.rightAscensionHours = settings.value(
        QStringLiteral("last/rightAscensionHours")).toDouble();
    result.declinationDegrees = settings.value(
        QStringLiteral("last/declinationDegrees")).toDouble();
    result.pixelScaleArcseconds = settings.value(
        QStringLiteral("last/pixelScaleArcseconds")).toDouble();
    result.rotationDegrees = settings.value(
        QStringLiteral("last/rotationDegrees")).toDouble();
    result.mirrored = settings.value(QStringLiteral("last/mirrored")).toBool();
    result.matchedStars = settings.value(QStringLiteral("last/matchedStars")).toInt();
    result.method = settings.value(QStringLiteral("last/method"),
                                   QStringLiteral("已保存解析")).toString().toStdString();
    if (!std::isfinite(result.rightAscensionHours) ||
        result.rightAscensionHours < 0.0 ||
        result.rightAscensionHours >= 24.0 ||
        !std::isfinite(result.declinationDegrees) ||
        result.declinationDegrees < -90.0 ||
        result.declinationDegrees > 90.0 ||
        !std::isfinite(result.pixelScaleArcseconds) ||
        result.pixelScaleArcseconds <= 0.0 ||
        !std::isfinite(result.rotationDegrees) ||
        result.matchedStars < 0) {
        settings.endGroup();
        status_->setText(tr("已忽略不完整或无效的历史解析数据。"));
        return;
    }
    coordinates_->setText(resultSummary(result));
    const auto savedAt = QDateTime::fromString(
        settings.value(QStringLiteral("last/savedAtUtc")).toString(),
        Qt::ISODateWithMs);
    settings.endGroup();
    status_->setText(savedAt.isValid()
        ? tr("已恢复上次解析数据（%1）；视场旋转和镜像状态已保存。")
              .arg(savedAt.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")))
        : tr("已恢复上次解析数据；视场旋转和镜像状态已保存。"));
}

} // namespace planetcapture::ui
