#include "camera_control_panel.hpp"

#include "camera_settings_persistence.hpp"
#include "collapsible_section.hpp"
#include "automation_controls.hpp"
#include "roi_overview.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace planetcapture::ui {
namespace {

QString pixelFormatName(PixelFormat format)
{
    switch (format) {
    case PixelFormat::Mono8: return QStringLiteral("Mono8");
    case PixelFormat::Mono16: return QStringLiteral("Mono16");
    case PixelFormat::Raw8: return QStringLiteral("RAW8");
    case PixelFormat::Raw16: return QStringLiteral("RAW16");
    case PixelFormat::Rgb24: return QStringLiteral("RGB24");
    case PixelFormat::Bgr24: return QStringLiteral("BGR24");
    }
    return QStringLiteral("—");
}

int sliderLimit(std::int64_t value)
{
    return static_cast<int>(std::clamp(
        value,
        static_cast<std::int64_t>(std::numeric_limits<int>::min()),
        static_cast<std::int64_t>(std::numeric_limits<int>::max())));
}

int widgetLimit(std::uint32_t value)
{
    return static_cast<int>(std::min<std::uint64_t>(
        value, static_cast<std::uint64_t>(std::numeric_limits<int>::max())));
}

QString byteCount(std::uint64_t bytes)
{
    constexpr double gibibyte = 1024.0 * 1024.0 * 1024.0;
    constexpr double mebibyte = 1024.0 * 1024.0;
    if (bytes >= static_cast<std::uint64_t>(gibibyte)) {
        return QObject::tr("%1 GiB").arg(bytes / gibibyte, 0, 'f', 1);
    }
    return QObject::tr("%1 MiB").arg(bytes / mebibyte, 0, 'f', 0);
}

} // namespace

CameraControlPanel::CameraControlPanel(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("cameraControlPanel"));
    setMinimumSize(0, 0);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(6, 6, 6, 6);
    layout->setSpacing(5);
    layout->setSizeConstraint(QLayout::SetNoConstraint);

    auto* imageGroup = new QGroupBox(this);
    imageGroup->setObjectName(QStringLiteral("cameraImageSectionContent"));
    auto* imageLayout = new QVBoxLayout(imageGroup);
    imageLayout->setContentsMargins(7, 6, 7, 7);
    imageLayout->setSpacing(4);
    auto* imageForm = new QFormLayout;
    imageForm->setHorizontalSpacing(6);
    imageForm->setVerticalSpacing(3);
    cameraNameLabel_ = new QLabel(tr("未连接"), imageGroup);
    imageFormatControl_ = new QComboBox(imageGroup);
    imageFormatControl_->setObjectName(QStringLiteral("cameraImageFormat"));
    imageBinningControl_ = new QComboBox(imageGroup);
    imageBinningControl_->setObjectName(QStringLiteral("cameraImageBinning"));
    auto* formatRow = new QWidget(imageGroup);
    auto* formatRowLayout = new QHBoxLayout(formatRow);
    formatRowLayout->setContentsMargins(0, 0, 0, 0);
    formatRowLayout->setSpacing(4);
    formatRowLayout->addWidget(imageFormatControl_, 1);
    formatRowLayout->addWidget(imageBinningControl_);

    roiXControl_ = new QSpinBox(imageGroup);
    roiYControl_ = new QSpinBox(imageGroup);
    roiWidthControl_ = new QSpinBox(imageGroup);
    roiHeightControl_ = new QSpinBox(imageGroup);
    roiXControl_->setObjectName(QStringLiteral("cameraRoiX"));
    roiYControl_->setObjectName(QStringLiteral("cameraRoiY"));
    roiWidthControl_->setObjectName(QStringLiteral("cameraRoiWidth"));
    roiHeightControl_->setObjectName(QStringLiteral("cameraRoiHeight"));
    auto makePair = [imageGroup](QSpinBox* first, const QString& separator,
                                 QSpinBox* second) {
        auto* row = new QWidget(imageGroup);
        auto* rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(0, 0, 0, 0);
        rowLayout->setSpacing(4);
        rowLayout->addWidget(first, 1);
        rowLayout->addWidget(new QLabel(separator, row));
        rowLayout->addWidget(second, 1);
        return row;
    };
    imageFrameRateControl_ = new QDoubleSpinBox(imageGroup);
    imageFrameRateControl_->setObjectName(QStringLiteral("cameraImageFps"));
    imageFrameRateControl_->setRange(0.1, 1000.0);
    imageFrameRateControl_->setDecimals(1);
    imageFrameRateControl_->setSuffix(tr(" FPS"));
    imageForm->addRow(tr("相机"), cameraNameLabel_);
    imageForm->addRow(tr("格式 / 合并"), formatRow);
    imageForm->addRow(tr("ROI 起点"), makePair(roiXControl_, QStringLiteral(","), roiYControl_));
    imageForm->addRow(tr("ROI 尺寸"), makePair(roiWidthControl_, QStringLiteral("×"), roiHeightControl_));
    imageForm->addRow(tr("目标帧率"), imageFrameRateControl_);
    imageLayout->addLayout(imageForm);
    roiOverview_ = new RoiOverview(imageGroup);
    roiOverview_->onMove = [this](QPoint origin) { moveAppliedRoi(origin); };
    imageLayout->addWidget(roiOverview_);
    auto* imageButtons = new QHBoxLayout;
    fullFrameButton_ = new QPushButton(tr("最大分辨率"), imageGroup);
    fullFrameButton_->setObjectName(QStringLiteral("cameraFullFrameButton"));
    drawRoiButton_ = new QPushButton(tr("框选 ROI"), imageGroup);
    drawRoiButton_->setObjectName(QStringLiteral("cameraDrawRoiButton"));
    drawRoiButton_->setCheckable(true);
    applyImageButton_ = new QPushButton(tr("应用 Image"), imageGroup);
    applyImageButton_->setObjectName(QStringLiteral("cameraApplyImageButton"));
    imageButtons->addWidget(fullFrameButton_);
    imageButtons->addWidget(drawRoiButton_, 1);
    imageLayout->addLayout(imageButtons);
    imageLayout->addWidget(applyImageButton_);
    auto* imageSection = new CollapsibleSection(
        tr("图像"), imageGroup, QStringLiteral("cameraImageSection"),
        QStringLiteral("cameraControl/sections/image"), true, this);
    layout->addWidget(imageSection);

    connect(imageBinningControl_, &QComboBox::currentIndexChanged, this,
            [this] { updateImageRanges(); });
    connect(roiWidthControl_, &QSpinBox::valueChanged, this,
            [this] { updateImageRanges(); });
    connect(roiHeightControl_, &QSpinBox::valueChanged, this,
            [this] { updateImageRanges(); });
    connect(fullFrameButton_, &QPushButton::clicked, this, [this] {
        if (!camera_) return;
        const auto capabilities = camera_->capabilities();
        const auto binning = std::max(1, imageBinningControl_->currentData().toInt());
        roiXControl_->setValue(0);
        roiYControl_->setValue(0);
        roiWidthControl_->setValue(widgetLimit(capabilities.roi.sensorWidth / binning));
        roiHeightControl_->setValue(widgetLimit(capabilities.roi.sensorHeight / binning));
        updateImageRanges();
        applyImageSettings();
    });
    connect(drawRoiButton_, &QPushButton::toggled, this, [this](bool enabled) {
        if (roiSelectionHandler_) roiSelectionHandler_(enabled);
    });
    connect(applyImageButton_, &QPushButton::clicked, this,
            [this] { applyImageSettings(); });

    auto* controlGroup = new QGroupBox(this);
    controlGroup->setObjectName(QStringLiteral("cameraControlSectionContent"));
    auto* controlLayout = new QVBoxLayout(controlGroup);
    controlLayout->setContentsMargins(5, 5, 5, 5);
    controlLayout->setSpacing(3);
    auto* hint = new QLabel(
        tr("参数由当前相机 SDK 自动提供；A 表示厂商自动模式。"), controlGroup);
    hint->setObjectName(QStringLiteral("mutedLabel"));
    hint->setWordWrap(true);
    controlLayout->addWidget(hint);

    auto* scroll = new QScrollArea(controlGroup);
    scroll->setObjectName(QStringLiteral("cameraControlScroll"));
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    rowsHost_ = new QWidget(scroll);
    rowsHost_->setObjectName(QStringLiteral("cameraControlRows"));
    rowsLayout_ = new QVBoxLayout(rowsHost_);
    rowsLayout_->setContentsMargins(0, 0, 0, 0);
    rowsLayout_->setSpacing(2);
    rowsLayout_->addStretch();
    scroll->setWidget(rowsHost_);
    controlLayout->addWidget(scroll, 1);

    moreButton_ = new QPushButton(tr("更多参数 ▾"), controlGroup);
    moreButton_->setObjectName(QStringLiteral("flatButton"));
    moreButton_->setVisible(false);
    connect(moreButton_, &QPushButton::clicked, this, [this] {
        showAll_ = !showAll_;
        moreButton_->setText(showAll_ ? tr("收起参数 ▴") : tr("更多参数 ▾"));
        for (auto& row : rows_) {
            row.widget->setVisible(row.descriptor.visibleByDefault || showAll_);
        }
    });
    controlLayout->addWidget(moreButton_);
    exposureRangeButton_ = new QPushButton(tr("曝光范围：0–10 ms"), controlGroup);
    exposureRangeButton_->setObjectName(QStringLiteral("cameraExposureRangeButton"));
    exposureRangeButton_->setToolTip(
        tr("切换曝光控制范围；大于 1 秒时隐藏滑块并使用数值输入"));
    exposureRangeButton_->setVisible(false);
    connect(exposureRangeButton_, &QPushButton::clicked, this, [this] {
        exposureRangeIndex_ = (exposureRangeIndex_ + 1) % 4;
        updateExposureRange();
    });
    controlLayout->addWidget(exposureRangeButton_);
    auto* controlSection = new CollapsibleSection(
        tr("控制"), controlGroup, QStringLiteral("cameraControlSection"),
        QStringLiteral("cameraControl/sections/control"), true, this);
    layout->addWidget(controlSection, 1);

    auto* statusGroup = new QGroupBox(this);
    statusGroup->setObjectName(QStringLiteral("cameraStatusSectionContent"));
    auto* statusLayout = new QGridLayout(statusGroup);
    statusLayout->setContentsMargins(7, 5, 7, 5);
    statusLayout->setHorizontalSpacing(6);
    statusLayout->setVerticalSpacing(3);
    diskStatusLabel_ = new QLabel(QStringLiteral("—"), statusGroup);
    diskStatusLabel_->setObjectName(QStringLiteral("cameraDiskStatus"));
    bufferStatusBar_ = new QProgressBar(statusGroup);
    bufferStatusBar_->setObjectName(QStringLiteral("cameraBufferStatusBar"));
    bufferStatusBar_->setTextVisible(false);
    bufferStatusBar_->setRange(0, 1);
    bufferStatusLabel_ = new QLabel(QStringLiteral("—"), statusGroup);
    bufferStatusLabel_->setObjectName(QStringLiteral("cameraBufferStatus"));
    fpsStatusLabel_ = new QLabel(QStringLiteral("—"), statusGroup);
    fpsStatusLabel_->setObjectName(QStringLiteral("cameraFpsStatus"));
    droppedStatusLabel_ = new QLabel(QStringLiteral("—"), statusGroup);
    droppedStatusLabel_->setObjectName(QStringLiteral("cameraDroppedStatus"));
    sdkSyncLabel_ = new QLabel(tr("等待相机连接"), statusGroup);
    sdkSyncLabel_->setObjectName(QStringLiteral("cameraControlStatus"));
    sdkSyncLabel_->setProperty("muted", true);
    statusLayout->addWidget(new QLabel(tr("硬盘"), statusGroup), 0, 0);
    statusLayout->addWidget(diskStatusLabel_, 0, 1, 1, 2);
    statusLayout->addWidget(new QLabel(tr("缓冲"), statusGroup), 1, 0);
    statusLayout->addWidget(bufferStatusBar_, 1, 1);
    statusLayout->addWidget(bufferStatusLabel_, 1, 2);
    statusLayout->addWidget(new QLabel(tr("FPS"), statusGroup), 2, 0);
    statusLayout->addWidget(fpsStatusLabel_, 2, 1, 1, 2);
    statusLayout->addWidget(new QLabel(tr("丢帧"), statusGroup), 3, 0);
    statusLayout->addWidget(droppedStatusLabel_, 3, 1, 1, 2);
    statusLayout->addWidget(sdkSyncLabel_, 4, 0, 1, 3);
    auto* statusSection = new CollapsibleSection(
        tr("状态"), statusGroup, QStringLiteral("cameraStatusSection"),
        QStringLiteral("cameraControl/sections/status"), true, this);
    layout->addWidget(statusSection);

    refreshTimer_ = new QTimer(this);
    refreshTimer_->setInterval(1000);
    connect(refreshTimer_, &QTimer::timeout, this,
            [this] { refreshValues(); });
}

void CameraControlPanel::setCamera(ICameraDriver* camera, const QString& displayName)
{
    camera_ = camera;
    cameraDisplayName_ = displayName;
    descriptors_ = camera_ ? camera_->cameraControls()
                           : std::vector<CameraControlDescriptor>{};
    showAll_ = false;
    moreButton_->setText(tr("更多参数 ▾"));
    rebuildRows();
    imageFormatControl_->clear();
    imageBinningControl_->clear();
    if (camera_) {
        const auto capabilities = camera_->capabilities();
        for (const auto format : capabilities.pixelFormats) {
            imageFormatControl_->addItem(
                pixelFormatName(format), static_cast<int>(format));
        }
        for (const auto binning : capabilities.binningModes) {
            imageBinningControl_->addItem(
                tr("%1×%1").arg(binning), static_cast<int>(binning));
        }
    }
    updateImageSummary();
    const auto exposure = std::ranges::find_if(
        rows_, [](const ControlRow& row) { return row.descriptor.key == "exposure"; });
    if (exposure != rows_.end()) {
        try {
            const auto value = camera_->cameraControl(exposure->descriptor.id).value;
            exposureRangeIndex_ = value <= 10'000 ? 0 : value <= 100'000 ? 1
                                  : value <= 1'000'000 ? 2 : 3;
        } catch (const std::exception&) {
            exposureRangeIndex_ = 0;
        }
    }
    restorePersistedControls();
    updateExposureRange();
    refreshValues();
    refreshTimer_->start();
}

void CameraControlPanel::setPersistenceKey(QString connectionKey)
{
    persistenceKey_ = normalizedCameraPersistenceKey(std::move(connectionKey));
}

void CameraControlPanel::clearCamera()
{
    refreshTimer_->stop();
    camera_ = nullptr;
    cameraDisplayName_.clear();
    descriptors_.clear();
    showAll_ = false;
    rebuildRows();
    cameraNameLabel_->setText(tr("未连接"));
    roiOverview_->setGeometryInfo({}, {}, {1,1});
    imageFormatControl_->clear();
    imageBinningControl_->clear();
    drawRoiButton_->setChecked(false);
    exposureRangeButton_->setVisible(false);
    setRuntimeStatus({});
    sdkSyncLabel_->setText(tr("等待相机连接"));
}

void CameraControlPanel::setImageEditingEnabled(bool enabled)
{
    imageEditingEnabled_ = enabled;
    for (auto* control : {static_cast<QWidget*>(imageFormatControl_),
                          static_cast<QWidget*>(imageBinningControl_),
                          static_cast<QWidget*>(roiXControl_),
                          static_cast<QWidget*>(roiYControl_),
                          static_cast<QWidget*>(roiWidthControl_),
                          static_cast<QWidget*>(roiHeightControl_),
                          static_cast<QWidget*>(roiOverview_),
                          static_cast<QWidget*>(imageFrameRateControl_),
                          static_cast<QWidget*>(fullFrameButton_),
                          static_cast<QWidget*>(drawRoiButton_),
                          static_cast<QWidget*>(applyImageButton_)}) {
        control->setEnabled(enabled);
    }
}

void CameraControlPanel::setRuntimeStatus(const CameraPanelRuntimeStatus& status)
{
    if (!status.connected) {
        diskStatusLabel_->setText(QStringLiteral("—"));
        bufferStatusBar_->setRange(0, 1);
        bufferStatusBar_->setValue(0);
        bufferStatusLabel_->setText(QStringLiteral("—"));
        fpsStatusLabel_->setText(QStringLiteral("—"));
        droppedStatusLabel_->setText(QStringLiteral("—"));
        return;
    }
    diskStatusLabel_->setText(status.diskAvailableBytes > 0
        ? tr("剩余 %1").arg(byteCount(status.diskAvailableBytes))
        : tr("余量暂不可用"));
    const auto capacity = std::max<std::size_t>(1, status.bufferCapacityFrames);
    bufferStatusBar_->setRange(0, sliderLimit(capacity));
    bufferStatusBar_->setValue(sliderLimit(
        std::min(status.bufferAvailableFrames, capacity)));
    bufferStatusLabel_->setText(
        tr("%1 / %2 帧").arg(status.bufferAvailableFrames).arg(status.bufferCapacityFrames));
    fpsStatusLabel_->setText(
        status.recording
            ? tr("相机 %1 · 拍摄 %2")
                  .arg(status.cameraFramesPerSecond, 0, 'f', 1)
                  .arg(status.recordingFramesPerSecond, 0, 'f', 1)
            : tr("相机 %1").arg(status.cameraFramesPerSecond, 0, 'f', 1));
    droppedStatusLabel_->setText(
        tr("%1 帧 · 已拍摄 %2").arg(status.droppedFrames).arg(status.recordedFrames));
}

void CameraControlPanel::setEditingEnabled(bool enabled)
{
    editingEnabled_ = enabled;
    for (auto& row : rows_) {
        updateRowAvailability(row);
    }
}

void CameraControlPanel::setAppliedHandler(AppliedHandler handler)
{
    appliedHandler_ = std::move(handler);
}

void CameraControlPanel::setImageSettingsHandler(ImageSettingsHandler handler)
{
    imageSettingsHandler_ = std::move(handler);
}

void CameraControlPanel::setRoiSelectionHandler(RoiSelectionHandler handler)
{
    roiSelectionHandler_ = std::move(handler);
}

void CameraControlPanel::setErrorHandler(ErrorHandler handler)
{
    errorHandler_ = std::move(handler);
}

void CameraControlPanel::rebuildRows()
{
    while (auto* item = rowsLayout_->takeAt(0)) {
        if (item->widget()) {
            delete item->widget();
        }
        delete item;
    }
    rows_.clear();

    if (descriptors_.empty()) {
        auto* empty = new QLabel(
            camera_ ? tr("此驱动未提供扩展参数") : tr("连接相机后显示参数"), rowsHost_);
        empty->setObjectName(QStringLiteral("mutedLabel"));
        empty->setAlignment(Qt::AlignCenter);
        rowsLayout_->addWidget(empty);
        rowsLayout_->addStretch();
        moreButton_->setVisible(false);
        return;
    }

    rows_.reserve(descriptors_.size());
    const bool hasAdditional = std::ranges::any_of(
        descriptors_, [](const CameraControlDescriptor& item) {
            return !item.visibleByDefault;
        });
    for (const auto& descriptor : descriptors_) {
        ControlRow row;
        row.descriptor = descriptor;
        row.widget = new QWidget(rowsHost_);
        row.widget->setObjectName(QStringLiteral("cameraControlRow"));
        row.widget->setProperty("controlKey", QString::fromStdString(descriptor.key));
        row.widget->setToolTip(QString::fromStdString(descriptor.description));
        auto* rowLayout = new QHBoxLayout(row.widget);
        rowLayout->setContentsMargins(2, 1, 2, 1);
        rowLayout->setSpacing(4);
        auto* name = new QLabel(QString::fromStdString(descriptor.displayName), row.widget);
        name->setObjectName(QStringLiteral("cameraControlName"));
        name->setMinimumWidth(72);
        name->setMaximumWidth(100);
        if (descriptor.momentary) {
            row.action = new QPushButton(tr("执行"), row.widget);
            row.action->setObjectName(
                QStringLiteral("cameraControlAction_%1")
                    .arg(QString::fromStdString(descriptor.key)));
            rowLayout->addWidget(name);
            rowLayout->addWidget(row.action, 1);
            rowsLayout_->addWidget(row.widget);
            rows_.push_back(row);
            auto* stored = &rows_.back();
            connect(stored->action, &QPushButton::clicked, this,
                    [this, stored] { applyRow(*stored, 1, false); });
            stored->widget->setVisible(descriptor.visibleByDefault || showAll_);
            updateRowAvailability(*stored);
            continue;
        }
        row.automatic = new QCheckBox(QStringLiteral("A"), row.widget);
        row.automatic->setToolTip(tr("使用相机 SDK 的自动模式"));
        row.automatic->setVisible(descriptor.automaticSupported);
        row.slider = new QSlider(Qt::Horizontal, row.widget);
        row.slider->setRange(sliderLimit(descriptor.range.minimum),
                             sliderLimit(descriptor.range.maximum));
        row.slider->setSingleStep(std::max(1, sliderLimit(descriptor.range.step)));
        row.value = new QDoubleSpinBox(row.widget);
        row.value->setObjectName(
            QStringLiteral("cameraControlValue_%1")
                .arg(QString::fromStdString(descriptor.key)));
        const auto scale = descriptor.displayScale == 0.0 ? 1.0 : descriptor.displayScale;
        row.value->setRange(descriptor.range.minimum * scale,
                            descriptor.range.maximum * scale);
        row.value->setDecimals(std::clamp(descriptor.displayDecimals, 0, 6));
        row.value->setSingleStep(std::max(std::abs(scale * descriptor.range.step), 0.001));
        row.value->setKeyboardTracking(false);
        row.value->setMinimumWidth(92);
        if (!descriptor.unit.empty()) {
            row.value->setSuffix(
                QStringLiteral(" ") + QString::fromStdString(descriptor.unit));
        }
        if (!descriptor.writable) {
            row.value->setReadOnly(true);
            row.value->setButtonSymbols(QAbstractSpinBox::NoButtons);
        }
        rowLayout->addWidget(name);
        rowLayout->addWidget(row.automatic);
        rowLayout->addWidget(row.slider, 1);
        rowLayout->addWidget(row.value);
        rowsLayout_->addWidget(row.widget);
        rows_.push_back(row);
        auto* stored = &rows_.back();
        connect(stored->slider, &QSlider::sliderReleased, this, [this, stored] {
            applyRow(*stored, stored->slider->value(), stored->automatic->isChecked());
        });
        connect(stored->value, &QDoubleSpinBox::editingFinished, this, [this, stored] {
            const auto scale = stored->descriptor.displayScale == 0.0
                                   ? 1.0 : stored->descriptor.displayScale;
            applyRow(*stored,
                     static_cast<std::int64_t>(std::llround(stored->value->value() / scale)),
                     stored->automatic->isChecked());
        });
        connect(stored->automatic, &QCheckBox::toggled, this,
                [this, stored](bool automatic) {
                    applyRow(*stored, stored->slider->value(), automatic);
                });
        stored->widget->setVisible(descriptor.visibleByDefault || showAll_);
        updateRowAvailability(*stored);
    }
    rowsLayout_->addStretch();
    moreButton_->setVisible(hasAdditional);
    updateExposureRange();
}

void CameraControlPanel::updateExposureRange()
{
    const auto exposure = std::ranges::find_if(
        rows_, [](const ControlRow& row) { return row.descriptor.key == "exposure"; });
    if (exposure == rows_.end()) {
        exposureRangeButton_->setVisible(false);
        return;
    }
    exposureRangeButton_->setVisible(true);
    static const std::array<const char*, 4> labels{
        QT_TRANSLATE_NOOP("CameraControlPanel", "曝光范围：0–10 ms"),
        QT_TRANSLATE_NOOP("CameraControlPanel", "曝光范围：0–100 ms"),
        QT_TRANSLATE_NOOP("CameraControlPanel", "曝光范围：100 ms–1 s"),
        QT_TRANSLATE_NOOP("CameraControlPanel", "曝光范围：大于 1 s（直接输入）")};
    exposureRangeButton_->setText(
        tr(labels[static_cast<std::size_t>(exposureRangeIndex_)]));

    const auto& descriptor = exposure->descriptor;
    std::int64_t lower = descriptor.range.minimum;
    std::int64_t upper = descriptor.range.maximum;
    switch (exposureRangeIndex_) {
    case 0: upper = std::min<std::int64_t>(upper, 10'000); break;
    case 1: upper = std::min<std::int64_t>(upper, 100'000); break;
    case 2:
        lower = std::max<std::int64_t>(lower, 100'000);
        upper = std::min<std::int64_t>(upper, 1'000'000);
        break;
    case 3: lower = std::max<std::int64_t>(lower, 1'000'000); break;
    default: break;
    }
    if (lower > upper) {
        lower = descriptor.range.minimum;
        upper = descriptor.range.maximum;
    }
    const QSignalBlocker sliderBlocker(exposure->slider);
    const QSignalBlocker valueBlocker(exposure->value);
    exposure->slider->setRange(sliderLimit(lower), sliderLimit(upper));
    exposure->slider->setSingleStep(std::max(1, sliderLimit(descriptor.range.step)));
    exposure->slider->setVisible(exposureRangeIndex_ != 3);
    const auto scale = descriptor.displayScale == 0.0 ? 1.0 : descriptor.displayScale;
    exposure->value->setRange(lower * scale, upper * scale);
    try {
        updateRow(*exposure, camera_->cameraControl(descriptor.id));
    } catch (const std::exception&) {
    }
}

void CameraControlPanel::applyRow(
    ControlRow& row, std::int64_t rawValue, bool automatic)
{
    if (!camera_ || !editingEnabled_ || !row.descriptor.writable) {
        return;
    }
    try {
        const auto accepted = camera_->setCameraControl(
            row.descriptor.id, rawValue, automatic);
        updateRow(row, accepted);
        saveCameraControlValue(
            persistenceKey_, QString::fromStdString(row.descriptor.key), accepted);
        sdkSyncLabel_->setText(row.descriptor.momentary
            ? tr("%1 已触发；结果将在参数刷新后显示")
                  .arg(QString::fromStdString(row.descriptor.displayName))
            : tr("已同步 %1 项 · SDK 动态控制").arg(rows_.size()));
        if (appliedHandler_) {
            appliedHandler_(row.descriptor, accepted);
        }
    } catch (const std::exception& error) {
        sdkSyncLabel_->setText(tr("参数写入失败"));
        setProperty("automationError", QString::fromUtf8(error.what()));
        if (errorHandler_) {
            errorHandler_(QString::fromUtf8(error.what()));
        }
    }
}

void CameraControlPanel::restorePersistedControls()
{
    if (!camera_ || !camera_->isConnected() || persistenceKey_.isEmpty()) return;
    // Builds before the transport-control fix persisted ToupTek's legacy
    // readout-speed value even for precise-frame-rate cameras.  Restoring that
    // stale value can silently put a USB3 camera back near one quarter of its
    // normal bandwidth on the first connection.  Skip the three transport
    // controls once, keeping all exposure/gain/colour preferences intact; new
    // values selected with this build continue to persist normally.
    QSettings settings;
    settings.beginGroup(cameraPreferenceGroup(persistenceKey_));
    const auto transportSchema = settings.value(
        QStringLiteral("transportControlsSchema"), 0).toInt();
    settings.endGroup();

    std::size_t restored = 0;
    for (auto& row : rows_) {
        if (!row.descriptor.writable || row.descriptor.momentary) continue;
        const auto controlKey = QString::fromStdString(row.descriptor.key);
        const bool transportControl =
            controlKey == QStringLiteral("readout_speed") ||
            controlKey == QStringLiteral("usb_bandwidth") ||
            controlKey == QStringLiteral("precise_frame_rate");
        if (transportSchema < 2 && transportControl) continue;
        const auto saved = loadCameraControlValue(
            persistenceKey_, controlKey, row.descriptor.id);
        if (!saved) continue;
        try {
            const auto accepted = camera_->setCameraControl(
                row.descriptor.id, saved->value, saved->automatic);
            updateRow(row, accepted);
            ++restored;
        } catch (const std::exception&) {
            // Capabilities or firmware may have changed.  Leave the SDK's
            // current safe value in place and let the normal refresh show it.
        }
    }
    if (transportSchema < 2) {
        settings.beginGroup(cameraPreferenceGroup(persistenceKey_));
        settings.setValue(QStringLiteral("transportControlsSchema"), 2);
        settings.endGroup();
    }
    if (restored > 0) {
        sdkSyncLabel_->setText(
            tr("已恢复 %1 项历史相机参数").arg(restored));
    }
}

void CameraControlPanel::updateImageRanges()
{
    if (!camera_ || !camera_->isConnected()) return;
    const auto capabilities = camera_->capabilities();
    const auto binning = std::max(1, imageBinningControl_->currentData().toInt());
    const auto maxWidth = std::max<std::uint32_t>(
        1, capabilities.roi.sensorWidth / static_cast<std::uint32_t>(binning));
    const auto maxHeight = std::max<std::uint32_t>(
        1, capabilities.roi.sensorHeight / static_cast<std::uint32_t>(binning));
    const auto widthStep = std::max(1, widgetLimit(capabilities.roi.widthAlignment));
    const auto heightStep = std::max(1, widgetLimit(capabilities.roi.heightAlignment));
    roiWidthControl_->setRange(std::min(widthStep, widgetLimit(maxWidth)),
                               widgetLimit(maxWidth));
    roiHeightControl_->setRange(std::min(heightStep, widgetLimit(maxHeight)),
                                widgetLimit(maxHeight));
    roiWidthControl_->setSingleStep(widthStep);
    roiHeightControl_->setSingleStep(heightStep);
    roiXControl_->setRange(
        0, std::max(0, widgetLimit(maxWidth) - roiWidthControl_->value()));
    roiYControl_->setRange(
        0, std::max(0, widgetLimit(maxHeight) - roiHeightControl_->value()));
    roiXControl_->setSingleStep(
        std::max(1, widgetLimit(capabilities.roi.xAlignment)));
    roiYControl_->setSingleStep(
        std::max(1, widgetLimit(capabilities.roi.yAlignment)));
}

void CameraControlPanel::updateImageControls(const CameraSettings& settings)
{
    const QSignalBlocker formatBlocker(imageFormatControl_);
    const QSignalBlocker binningBlocker(imageBinningControl_);
    const QSignalBlocker xBlocker(roiXControl_);
    const QSignalBlocker yBlocker(roiYControl_);
    const QSignalBlocker widthBlocker(roiWidthControl_);
    const QSignalBlocker heightBlocker(roiHeightControl_);
    const QSignalBlocker fpsBlocker(imageFrameRateControl_);
    const auto formatIndex = imageFormatControl_->findData(
        static_cast<int>(settings.pixelFormat));
    if (formatIndex >= 0) imageFormatControl_->setCurrentIndex(formatIndex);
    const auto binningIndex = imageBinningControl_->findData(
        static_cast<int>(settings.binning));
    if (binningIndex >= 0) imageBinningControl_->setCurrentIndex(binningIndex);
    updateImageRanges();
    roiWidthControl_->setValue(widgetLimit(settings.roi.width));
    roiHeightControl_->setValue(widgetLimit(settings.roi.height));
    updateImageRanges();
    roiXControl_->setValue(widgetLimit(settings.roi.x));
    roiYControl_->setValue(widgetLimit(settings.roi.y));
    imageFrameRateControl_->setValue(settings.requestedFramesPerSecond);
}

void CameraControlPanel::applyImageSettings()
{
    if (!camera_ || !camera_->isConnected() || !imageEditingEnabled_ ||
        !imageSettingsHandler_) {
        return;
    }
    try {
        auto requested = camera_->settings();
        requested.roi = {
            static_cast<std::uint32_t>(roiXControl_->value()),
            static_cast<std::uint32_t>(roiYControl_->value()),
            static_cast<std::uint32_t>(roiWidthControl_->value()),
            static_cast<std::uint32_t>(roiHeightControl_->value()),
        };
        requested.binning = static_cast<std::uint32_t>(
            std::max(1, imageBinningControl_->currentData().toInt()));
        requested.pixelFormat = static_cast<PixelFormat>(
            imageFormatControl_->currentData().toInt());
        requested.requestedFramesPerSecond = imageFrameRateControl_->value();
        const auto accepted = imageSettingsHandler_(requested);
        updateImageControls(accepted);
        sdkSyncLabel_->setText(tr("Image/ROI 设置已应用"));
    } catch (const std::exception& error) {
        sdkSyncLabel_->setText(tr("Image/ROI 设置失败"));
        setProperty("automationError", QString::fromUtf8(error.what()));
        if (errorHandler_) errorHandler_(QString::fromUtf8(error.what()));
    }
}

void CameraControlPanel::moveAppliedRoi(QPoint origin)
{
    if (!camera_ || !camera_->isConnected() || !imageEditingEnabled_ || !imageSettingsHandler_) return;
    try {
        auto requested = camera_->settings();
        requested.roi.x = static_cast<std::uint32_t>(origin.x());
        requested.roi.y = static_cast<std::uint32_t>(origin.y());
        const auto accepted = imageSettingsHandler_(requested);
        updateImageControls(accepted);
        sdkSyncLabel_->setText(tr("ROI 位置已应用"));
        updateImageSummary();
    } catch (const std::exception& error) {
        updateImageSummary();
        if (errorHandler_) errorHandler_(QString::fromUtf8(error.what()));
    }
}

void CameraControlPanel::applyPreviewRoi(
    const QRect& frameSelection, const QSize& sourceFrameSize)
{
    drawRoiButton_->setChecked(false);
    if (!camera_ || !camera_->isConnected() || !imageEditingEnabled_ ||
        !imageSettingsHandler_ || frameSelection.width() < 2 ||
        frameSelection.height() < 2) {
        return;
    }
    try {
        auto requested = camera_->settings();
        const auto capabilities = camera_->capabilities();
        const auto alignDown = [](std::uint32_t value, std::uint32_t alignment) {
            const auto step = std::max<std::uint32_t>(1, alignment);
            return value - value % step;
        };
        const auto alignUp = [](std::uint32_t value, std::uint32_t alignment) {
            const auto step = std::max<std::uint32_t>(1, alignment);
            return value + (step - value % step) % step;
        };
        // Preview coordinates describe the delivered frame.  Most SDKs use
        // the same binned coordinate space for ROI, but a driver may round the
        // delivered size.  Mapping through the actual frame dimensions keeps
        // mouse selection accurate in both cases.
        const double scaleX = sourceFrameSize.width() > 0
            ? static_cast<double>(requested.roi.width) / sourceFrameSize.width()
            : 1.0;
        const double scaleY = sourceFrameSize.height() > 0
            ? static_cast<double>(requested.roi.height) / sourceFrameSize.height()
            : 1.0;
        const auto requestedLeft = requested.roi.x + static_cast<std::uint32_t>(
            std::floor(frameSelection.left() * scaleX));
        const auto requestedTop = requested.roi.y + static_cast<std::uint32_t>(
            std::floor(frameSelection.top() * scaleY));
        const auto requestedRight = requested.roi.x + static_cast<std::uint32_t>(
            std::ceil((frameSelection.right() + 1.0) * scaleX));
        const auto requestedBottom = requested.roi.y + static_cast<std::uint32_t>(
            std::ceil((frameSelection.bottom() + 1.0) * scaleY));
        auto left = alignDown(requestedLeft, capabilities.roi.xAlignment);
        auto top = alignDown(requestedTop, capabilities.roi.yAlignment);
        const auto binnedSensorWidth = capabilities.roi.sensorWidth /
            std::max<std::uint32_t>(1, requested.binning);
        const auto binnedSensorHeight = capabilities.roi.sensorHeight /
            std::max<std::uint32_t>(1, requested.binning);
        // Width/height alignment is relative to the selected ROI origin, not
        // to the absolute sensor origin.  Aligning the absolute right/bottom
        // edge made the driver round the size a second time whenever the
        // origin alignment (commonly 2 px) differed from the size alignment
        // (commonly 8 px), so the delivered ROI did not match the box.
        const auto minimumWidth = std::max<std::uint32_t>(
            1, capabilities.roi.widthAlignment);
        const auto minimumHeight = std::max<std::uint32_t>(
            1, capabilities.roi.heightAlignment);
        if (binnedSensorWidth >= minimumWidth &&
            binnedSensorWidth - std::min(left, binnedSensorWidth) < minimumWidth) {
            left = alignDown(binnedSensorWidth - minimumWidth,
                             capabilities.roi.xAlignment);
        }
        if (binnedSensorHeight >= minimumHeight &&
            binnedSensorHeight - std::min(top, binnedSensorHeight) < minimumHeight) {
            top = alignDown(binnedSensorHeight - minimumHeight,
                            capabilities.roi.yAlignment);
        }
        const auto availableWidth = left < binnedSensorWidth
            ? binnedSensorWidth - left : 0U;
        const auto availableHeight = top < binnedSensorHeight
            ? binnedSensorHeight - top : 0U;
        const auto maximumAlignedWidth = alignDown(
            availableWidth, capabilities.roi.widthAlignment);
        const auto maximumAlignedHeight = alignDown(
            availableHeight, capabilities.roi.heightAlignment);
        const auto selectedWidth = requestedRight > left
            ? requestedRight - left : 0U;
        const auto selectedHeight = requestedBottom > top
            ? requestedBottom - top : 0U;
        const auto width = std::min(
            alignUp(selectedWidth, capabilities.roi.widthAlignment),
            maximumAlignedWidth);
        const auto height = std::min(
            alignUp(selectedHeight, capabilities.roi.heightAlignment),
            maximumAlignedHeight);
        requested.roi.x = left;
        requested.roi.y = top;
        requested.roi.width = std::max(
            minimumWidth, width);
        requested.roi.height = std::max(
            minimumHeight, height);
        const auto accepted = imageSettingsHandler_(requested);
        updateImageControls(accepted);
        sdkSyncLabel_->setText(
            tr("框选 ROI 已应用：%1 × %2 @ (%3, %4)")
                .arg(accepted.roi.width).arg(accepted.roi.height)
                .arg(accepted.roi.x).arg(accepted.roi.y));
    } catch (const std::exception& error) {
        sdkSyncLabel_->setText(tr("画面框选 ROI 失败"));
        if (errorHandler_) errorHandler_(QString::fromUtf8(error.what()));
    }
}

void CameraControlPanel::updateRow(
    ControlRow& row, const CameraControlValue& controlValue)
{
    if (row.descriptor.momentary) {
        updateRowAvailability(row);
        return;
    }
    const QSignalBlocker sliderBlocker(row.slider);
    const QSignalBlocker spinBlocker(row.value);
    const QSignalBlocker autoBlocker(row.automatic);
    row.slider->setValue(sliderLimit(controlValue.value));
    const auto scale = row.descriptor.displayScale == 0.0
                           ? 1.0 : row.descriptor.displayScale;
    if (!row.value->hasFocus()) {
        row.value->setValue(controlValue.value * scale);
    }
    row.automatic->setChecked(controlValue.automatic);
    updateRowAvailability(row);
}

void CameraControlPanel::updateRowAvailability(ControlRow& row)
{
    if (row.descriptor.momentary) {
        if (row.action) {
            row.action->setEnabled(editingEnabled_ && row.descriptor.writable);
        }
        return;
    }
    const bool writable = editingEnabled_ && row.descriptor.writable &&
                          (!row.descriptor.automaticSupported ||
                           !row.automatic->isChecked());
    row.slider->setEnabled(writable);
    row.value->setEnabled(editingEnabled_ || !row.descriptor.writable);
    row.value->setReadOnly(!writable);
    row.automatic->setEnabled(editingEnabled_ && row.descriptor.writable);
}

void CameraControlPanel::updateImageSummary()
{
    if (!camera_ || !camera_->isConnected()) {
        return;
    }
    try {
        const auto settings = camera_->settings();
        const auto roi = camera_->capabilities().roi;
        const auto bin = std::max(1u,settings.binning);
        roiOverview_->setGeometryInfo({widgetLimit(roi.sensorWidth/bin),widgetLimit(roi.sensorHeight/bin)},
                                      settings.roi,{widgetLimit(roi.xAlignment),widgetLimit(roi.yAlignment)});
        cameraNameLabel_->setText(cameraDisplayName_);
        if (!imageFormatControl_->hasFocus() && !imageBinningControl_->hasFocus() &&
            !roiXControl_->hasFocus() && !roiYControl_->hasFocus() &&
            !roiWidthControl_->hasFocus() && !roiHeightControl_->hasFocus() &&
            !imageFrameRateControl_->hasFocus()) {
            updateImageControls(settings);
        }
    } catch (const std::exception&) {
    }
}

void CameraControlPanel::refreshValues()
{
    if (!camera_ || !camera_->isConnected()) {
        return;
    }
    std::size_t synchronized = 0;
    for (auto& row : rows_) {
        if (row.descriptor.momentary) {
            updateRowAvailability(row);
            ++synchronized;
            continue;
        }
        if (row.slider->isSliderDown() || row.value->hasFocus()) {
            continue;
        }
        try {
            updateRow(row, camera_->cameraControl(row.descriptor.id));
            ++synchronized;
        } catch (const std::exception&) {
            // A control may disappear during disconnect or a device reset.  A
            // later refresh will retry it without interrupting the live view.
        }
    }
    updateImageSummary();
    sdkSyncLabel_->setText(
        synchronized == rows_.size()
            ? tr("已同步 %1 项 · SDK 动态控制").arg(synchronized)
            : tr("已同步 %1 / %2 项").arg(synchronized).arg(rows_.size()));
}

} // namespace planetcapture::ui
