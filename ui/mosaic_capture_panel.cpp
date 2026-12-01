#include "mosaic_capture_panel.hpp"
#include "mosaic_registration.hpp"
#include "planetcapture/core/logging.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTimer>
#include <QTimeZone>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <numbers>

namespace planetcapture::ui {

namespace {

bool insideIlluminatedDisc(double x, double y, double width, double height,
                           double illuminatedFraction,
                           double brightLimbAngleDegrees)
{
    const double normalizedX = (x - width * 0.5) / std::max(0.0001, width * 0.5);
    const double normalizedY = (y - height * 0.5) / std::max(0.0001, height * 0.5);
    const double angle = brightLimbAngleDegrees * std::numbers::pi / 180.0;
    const double u = normalizedX * std::cos(angle) + normalizedY * std::sin(angle);
    const double v = -normalizedX * std::sin(angle) + normalizedY * std::cos(angle);
    if (u * u + v * v > 1.0) return false;
    const double limb = std::sqrt(std::max(0.0, 1.0 - v * v));
    const double terminator = (1.0 - 2.0 *
        std::clamp(illuminatedFraction, 0.0, 1.0)) * limb;
    return u >= terminator;
}

QPointF illuminatedInteriorDirection(const QImage& source)
{
    if (source.isNull()) return {};
    const auto image = source.convertToFormat(QImage::Format_Grayscale8)
        .scaled(96, 96, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    std::array<int, 256> histogram{};
    for (int y = 0; y < image.height(); ++y) {
        const auto* row = image.constScanLine(y);
        for (int x = 0; x < image.width(); ++x)
            ++histogram[row[x]];
    }
    const auto percentile = [&histogram](int rank) {
        int total = 0;
        for (int level = 0; level < 256; ++level) {
            total += histogram[static_cast<std::size_t>(level)];
            if (total >= rank) return level;
        }
        return 255;
    };
    const int background = percentile(96 * 96 / 20);
    const int highlight = percentile(96 * 96 * 99 / 100);
    const int threshold = std::min(250, background +
        std::max(3, (highlight - background) / 8));
    double weight = 0.0;
    double sumX = 0.0;
    double sumY = 0.0;
    int count = 0;
    for (int y = 0; y < image.height(); ++y) {
        const auto* row = image.constScanLine(y);
        for (int x = 0; x < image.width(); ++x) {
            if (row[x] <= threshold) continue;
            const double contribution = std::min(64, row[x] - threshold);
            weight += contribution;
            sumX += x * contribution;
            sumY += y * contribution;
            ++count;
        }
    }
    if (count < 35 || weight <= 0.0) return {};
    const QPointF direction(
        (sumX / weight - 47.5) / 47.5,
        (sumY / weight - 47.5) / 47.5);
    const double strength = std::max(std::abs(direction.x()),
                                     std::abs(direction.y()));
    return strength >= 0.12 ? direction / strength : QPointF{};
}

} // namespace

MosaicCoverageWidget::MosaicCoverageWidget(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("mosaicFullDiskCoverage"));
    // The coverage map keeps the disc aspect ratio in targetRect(), so the
    // widget itself does not need a square hard minimum.  A 420 px minimum
    // height combined with the controls above made the top-level mosaic
    // window require roughly 904 px and forced it off smaller displays.
    setMinimumSize(320, 240);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

void MosaicCoverageWidget::setPlan(std::vector<MosaicTile> tiles,
                                   double targetWidth, double targetHeight,
                                   double fieldWidth, double fieldHeight)
{
    tiles_ = std::move(tiles);
    targetWidth_ = targetWidth;
    targetHeight_ = targetHeight;
    fieldWidth_ = fieldWidth;
    fieldHeight_ = fieldHeight;
    currentIndex_ = -1;
    update();
}

void MosaicCoverageWidget::setLunarPhaseMask(bool enabled,
                                              double illuminatedFraction,
                                              double brightLimbAngleDegrees)
{
    lunarPhaseMaskEnabled_ = enabled;
    lunarIlluminatedFraction_ = std::clamp(illuminatedFraction, 0.0, 1.0);
    lunarBrightLimbAngleDegrees_ = brightLimbAngleDegrees;
    update();
}

void MosaicCoverageWidget::setReferenceImage(const QImage& image,
                                              const QRectF& sourceRect)
{
    referenceImage_ = image;
    referenceSourceRect_ = sourceRect;
    update();
}

void MosaicCoverageWidget::clearCaptured()
{
    captured_.clear();
    currentIndex_ = -1;
    update();
}

void MosaicCoverageWidget::shiftCaptured(double xDegrees, double yDegrees)
{
    for (auto& captured : captured_) {
        captured.tile.centerX += xDegrees;
        captured.tile.centerY += yDegrees;
    }
    update();
}

void MosaicCoverageWidget::rescaleCapturedAroundTarget(
    double xScale, double yScale)
{
    const double centerX = targetWidth_ * 0.5;
    const double centerY = targetHeight_ * 0.5;
    for (auto& captured : captured_) {
        captured.tile.centerX = centerX +
            (captured.tile.centerX - centerX) * xScale;
        captured.tile.centerY = centerY +
            (captured.tile.centerY - centerY) * yScale;
    }
    update();
}

MosaicCoverageWidget::CapturedTile MosaicCoverageWidget::addCaptured(
    const MosaicTile& tile, const QImage& image, bool featureAlign)
{
    CapturedTile captured{tile, image, {}, 0.0};
    if (featureAlign && !captured_.empty() && !image.isNull()) {
        captured.registrationResidualPixels = estimateResidual(
            tile, image, &captured.registrationScore);
    }
    captured_.push_back(captured);
    update();
    return captured;
}

void MosaicCoverageWidget::setCurrentIndex(int index)
{
    currentIndex_ = index;
    update();
}

const std::vector<MosaicCoverageWidget::CapturedTile>&
MosaicCoverageWidget::capturedTiles() const noexcept
{
    return captured_;
}

QSize MosaicCoverageWidget::sizeHint() const { return {620, 500}; }

QRectF MosaicCoverageWidget::targetRect() const
{
    const double scale = 0.86 * std::min(
        width() / std::max(0.01, targetWidth_),
        height() / std::max(0.01, targetHeight_));
    const QSizeF size(targetWidth_ * scale, targetHeight_ * scale);
    return QRectF(QPointF((width() - size.width()) * 0.5,
                          (height() - size.height()) * 0.5), size);
}

QRectF MosaicCoverageWidget::tileRect(const MosaicTile& tile) const
{
    const auto body = targetRect();
    return QRectF(
        body.left() + tile.centerX / targetWidth_ * body.width() -
            fieldWidth_ / targetWidth_ * body.width() * 0.5,
        body.top() + tile.centerY / targetHeight_ * body.height() -
            fieldHeight_ / targetHeight_ * body.height() * 0.5,
        fieldWidth_ / targetWidth_ * body.width(),
        fieldHeight_ / targetHeight_ * body.height());
}

QPointF MosaicCoverageWidget::estimateResidual(
    const MosaicTile& tile, const QImage& image, double* score) const
{
    Q_UNUSED(tile);
    const auto& previous = captured_.back();
    const QPointF expected(
        (tile.centerX - previous.tile.centerX) / fieldWidth_ * image.width(),
        (tile.centerY - previous.tile.centerY) / fieldHeight_ * image.height());
    const auto registration = registerMosaicTranslation(
        previous.image, image,
        {.expectedDisplacementPixels = expected,
         .tolerancePixels = std::min(image.width(), image.height()) * 0.22});
    if (score) *score = registration.valid ? registration.score : 0.0;
    if (!registration.valid) return {};
    return registration.cameraCenterDisplacementPixels - expected;
}

void MosaicCoverageWidget::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.fillRect(rect(), QColor("#070c11"));
    painter.setRenderHint(QPainter::Antialiasing);
    const auto body = targetRect();
    QPainterPath clip;
    clip.addEllipse(body);
    painter.save();
    painter.setClipPath(clip);
    painter.fillPath(clip, QColor("#17232d"));
    if (!referenceImage_.isNull()) {
        painter.setOpacity(0.48);
        const auto source = referenceSourceRect_.isValid()
            ? referenceSourceRect_.intersected(referenceImage_.rect())
            : QRectF(referenceImage_.rect());
        painter.drawImage(body, referenceImage_, source);
    }
    for (const auto& captured : captured_) {
        auto tile = tileRect(captured.tile);
        if (!captured.image.isNull()) {
            tile.translate(
                -captured.registrationResidualPixels.x() /
                    std::max(1, captured.image.width()) * tile.width(),
                -captured.registrationResidualPixels.y() /
                    std::max(1, captured.image.height()) * tile.height());
            painter.setOpacity(0.86);
            painter.drawImage(tile, captured.image);
        }
    }
    painter.restore();

    painter.setOpacity(1.0);
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(QColor("#69d9ee"), 1.4));
    painter.drawEllipse(body);
    if (lunarPhaseMaskEnabled_) {
        QPolygonF terminator;
        const double angle = lunarBrightLimbAngleDegrees_ *
                             std::numbers::pi / 180.0;
        for (int sample = -80; sample <= 80; ++sample) {
            const double v = sample / 80.0;
            const double u = (1.0 - 2.0 * lunarIlluminatedFraction_) *
                             std::sqrt(std::max(0.0, 1.0 - v * v));
            const double nx = u * std::cos(angle) - v * std::sin(angle);
            const double ny = u * std::sin(angle) + v * std::cos(angle);
            terminator << QPointF(body.center().x() + nx * body.width() * 0.5,
                                  body.center().y() + ny * body.height() * 0.5);
        }
        painter.setPen(QPen(QColor("#b3c7d8"), 1.2, Qt::DashLine));
        painter.drawPolyline(terminator);
    }
    for (std::size_t index = 0; index < tiles_.size(); ++index) {
        const auto tile = tileRect(tiles_[index]);
        const bool current = static_cast<int>(index) == currentIndex_;
        painter.setPen(QPen(current ? QColor("#f2bd4b") :
                            QColor(110, 137, 158, 150),
                            current ? 2.2 : 1.0, Qt::DashLine));
        painter.drawRect(tile);
        painter.drawText(tile.adjusted(4, 3, -3, -3), Qt::AlignLeft | Qt::AlignTop,
                         QString::number(index + 1));
    }
    painter.setPen(QPen(QColor("#52e2a8"), 1.6));
    for (const auto& captured : captured_) painter.drawRect(tileRect(captured.tile));
    painter.setPen(QColor("#c9d6df"));
    painter.drawText(QRectF(10, 8, width() - 20, 24), Qt::AlignLeft,
                     tr("全日/月面覆盖 %1 / %2 块")
                         .arg(captured_.size()).arg(tiles_.size()));
}

MosaicCapturePanel::MosaicCapturePanel(Hooks hooks, QWidget* parent)
    : QWidget(parent), hooks_(std::move(hooks))
{
    setObjectName(QStringLiteral("automaticMosaicPanel"));
    auto* layout = new QVBoxLayout(this);
    auto* notice = new QLabel(
        tr("无需预先把日/月面放在中心。程序会先识别当前轮廓，再用东西、南北小步探测相机方向；每到一块先做特征配准和位置修正，确认重叠后才拍摄，并按覆盖缺口实时决定下一步。开始前请确认太阳滤镜、线缆余量和赤道仪安全范围。"), this);
    notice->setWordWrap(true);
    notice->setStyleSheet(QStringLiteral("color:#ffcf7a;"));
    layout->addWidget(notice);

    auto* settings = new QFormLayout;
    target_ = new QComboBox(this);
    target_->setObjectName(QStringLiteral("mosaicTarget"));
    target_->addItems({tr("太阳全日面"), tr("月球全月面"), tr("自定义圆面")});
    targetWidth_ = new QDoubleSpinBox(this);
    targetHeight_ = new QDoubleSpinBox(this);
    targetWidth_->setObjectName(QStringLiteral("mosaicTargetWidth"));
    targetHeight_->setObjectName(QStringLiteral("mosaicTargetHeight"));
    fieldWidth_ = new QDoubleSpinBox(this);
    fieldHeight_ = new QDoubleSpinBox(this);
    fieldWidth_->setObjectName(QStringLiteral("mosaicFieldWidth"));
    fieldHeight_->setObjectName(QStringLiteral("mosaicFieldHeight"));
    for (auto* control : {targetWidth_, targetHeight_, fieldWidth_, fieldHeight_}) {
        control->setRange(0.001, 20.0);
        control->setDecimals(4);
        control->setSuffix(tr("°"));
    }
    targetWidth_->setValue(0.55);
    targetHeight_->setValue(0.55);
    fieldWidth_->setValue(0.25);
    fieldHeight_->setValue(0.18);
    overlap_ = new QDoubleSpinBox(this);
    overlap_->setRange(5.0, 70.0);
    overlap_->setValue(25.0);
    overlap_->setSuffix(QStringLiteral("%"));
    framesPerTile_ = new QSpinBox(this);
    framesPerTile_->setObjectName(QStringLiteral("mosaicFramesPerTile"));
    framesPerTile_->setRange(1, 1'000'000);
    framesPerTile_->setValue(500);
    framesPerTile_->setSuffix(tr(" 帧/块"));
    settlingSeconds_ = new QDoubleSpinBox(this);
    settlingSeconds_->setObjectName(QStringLiteral("mosaicSettlingSeconds"));
    settlingSeconds_->setRange(0.0, 60.0);
    settlingSeconds_->setValue(1.5);
    settlingSeconds_->setSuffix(tr(" 秒"));
    maximumStepFraction_ = new QDoubleSpinBox(this);
    maximumStepFraction_->setObjectName(QStringLiteral("mosaicMaximumStepFraction"));
    maximumStepFraction_->setRange(10.0, 70.0);
    maximumStepFraction_->setValue(35.0);
    maximumStepFraction_->setSuffix(tr("% 视场"));
    maximumStepFraction_->setToolTip(
        tr("把一次较长移动拆成多个仍有充分重叠的小步，每一步都重新用月面/日面特征确认实际位置"));
    lunarPhasePlanning_ = new QCheckBox(tr("按当前月相裁剪覆盖区"), this);
    lunarPhasePlanning_->setObjectName(QStringLiteral("mosaicLunarPhasePlanning"));
    lunarPhasePlanning_->setChecked(true);
    lunarIllumination_ = new QDoubleSpinBox(this);
    lunarIllumination_->setObjectName(QStringLiteral("mosaicLunarIllumination"));
    lunarIllumination_->setRange(1.0, 100.0);
    lunarIllumination_->setDecimals(1);
    lunarIllumination_->setSuffix(QStringLiteral("%"));
    lunarBrightLimbAngle_ = new QDoubleSpinBox(this);
    lunarBrightLimbAngle_->setObjectName(QStringLiteral("mosaicLunarBrightLimbAngle"));
    lunarBrightLimbAngle_->setRange(-180.0, 180.0);
    lunarBrightLimbAngle_->setDecimals(1);
    lunarBrightLimbAngle_->setSuffix(tr("° 亮面方向"));
    const QDateTime referenceNewMoon(
        QDate(2000, 1, 6), QTime(18, 14), QTimeZone::UTC);
    constexpr double synodicMonthDays = 29.53058867;
    double lunarAge = referenceNewMoon.secsTo(QDateTime::currentDateTimeUtc()) /
                      86400.0;
    lunarAge = std::fmod(lunarAge, synodicMonthDays);
    if (lunarAge < 0.0) lunarAge += synodicMonthDays;
    const double phaseAngle = 2.0 * std::numbers::pi * lunarAge /
                              synodicMonthDays;
    lunarIllumination_->setValue(
        std::clamp((1.0 - std::cos(phaseAngle)) * 50.0, 1.0, 100.0));
    lunarBrightLimbAngle_->setValue(
        lunarAge <= synodicMonthDays * 0.5 ? 0.0 : 180.0);
    lunarPhaseControls_ = new QWidget(this);
    auto* lunarPhaseLayout = new QHBoxLayout(lunarPhaseControls_);
    lunarPhaseLayout->setContentsMargins(0, 0, 0, 0);
    lunarPhaseLayout->addWidget(lunarPhasePlanning_);
    lunarPhaseLayout->addWidget(lunarIllumination_);
    lunarPhaseLayout->addWidget(lunarBrightLimbAngle_);
    lunarPhaseControls_->setVisible(false);
    featureAlignment_ = new QCheckBox(tr("用相邻画面特征精配准覆盖图"), this);
    featureAlignment_->setChecked(true);
    calibrateAxes_ = new QCheckBox(tr("开始时自动标定赤道仪方向/比例（推荐）"), this);
    calibrateAxes_->setObjectName(QStringLiteral("mosaicCalibrateMountAxes"));
    calibrateAxes_->setChecked(true);
    fastAxisMotion_ = new QCheckBox(tr("快速换片：有界轴移动 + 导星精调（推荐）"), this);
    fastAxisMotion_->setObjectName("mosaicFastAxisMotion");
    fastAxisMotion_->setChecked(QSettings{}.value("mosaic/fastAxisMotion", true).toBool());
    fastAxisMotion_->setToolTip(tr("仅赤道式、驱动支持轴移动时使用，最高 8 倍恒星速；每次仍只走小步，接近目标后导星精调。不改导星速度、不使用 GoTo。不支持时自动兼容脉冲。"));
    connect(fastAxisMotion_, &QCheckBox::toggled, this, [](bool enabled) { QSettings{}.setValue("mosaic/fastAxisMotion", enabled); });
    restoreCenter_ = new QCheckBox(tr("成功结束后回到起始指向"), this);
    restoreCenter_->setChecked(false);
    const auto dimensions = [](QDoubleSpinBox* first, QDoubleSpinBox* second,
                               QWidget* parent) {
        auto* row = new QWidget(parent);
        auto* rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(0, 0, 0, 0);
        rowLayout->addWidget(first);
        rowLayout->addWidget(new QLabel(QStringLiteral("×"), row));
        rowLayout->addWidget(second);
        return row;
    };
    auto* autoFov = new QPushButton(tr("从当前相机/ROI读取视场"), this);
    autoFov->setObjectName(QStringLiteral("mosaicAutomaticFov"));
    settings->addRow(tr("目标"), target_);
    settings->addRow(tr("完整圆面宽 × 高"), dimensions(targetWidth_, targetHeight_, this));
    settings->addRow(tr("当前视场宽 × 高"), dimensions(fieldWidth_, fieldHeight_, this));
    settings->addRow(autoFov);
    settings->addRow(tr("相邻块重叠"), overlap_);
    settings->addRow(tr("每块拍摄"), framesPerTile_);
    settings->addRow(tr("移动后稳定"), settlingSeconds_);
    settings->addRow(tr("赤道仪单步上限"), maximumStepFraction_);
    settings->addRow(tr("月相覆盖"), lunarPhaseControls_);
    settings->addRow(featureAlignment_);
    settings->addRow(calibrateAxes_);
    settings->addRow(fastAxisMotion_);
    settings->addRow(restoreCenter_);
    layout->addLayout(settings);

    coverage_ = new MosaicCoverageWidget(this);
    layout->addWidget(coverage_, 1);
    auto* buttons = new QHBoxLayout;
    auto* plan = new QPushButton(tr("重新规划"), this);
    plan->setObjectName(QStringLiteral("mosaicReplan"));
    runButton_ = new QPushButton(tr("开始自动马赛克"), this);
    runButton_->setObjectName(QStringLiteral("mosaicRun"));
    pauseButton_ = new QPushButton(tr("暂停"), this);
    pauseButton_->setEnabled(false);
    stopButton_ = new QPushButton(tr("停止"), this);
    stopButton_->setObjectName(QStringLiteral("mosaicStop"));
    stopButton_->setEnabled(false);
    buttons->addWidget(plan);
    buttons->addWidget(runButton_, 1);
    buttons->addWidget(pauseButton_);
    buttons->addWidget(stopButton_);
    layout->addLayout(buttons);
    auto* manualButtons = new QHBoxLayout;
    auto* useReference = new QPushButton(tr("以当前全日/月面为参考"), this);
    useReference->setObjectName(QStringLiteral("mosaicUseCurrentReference"));
    auto* recordManual = new QPushButton(tr("登记当前手动拼片"), this);
    recordManual->setObjectName(QStringLiteral("mosaicRecordManualTile"));
    auto* clearManual = new QPushButton(tr("清空手动拼接"), this);
    clearManual->setObjectName(QStringLiteral("mosaicClearManualTiles"));
    manualButtons->addWidget(useReference);
    manualButtons->addWidget(recordManual, 1);
    manualButtons->addWidget(clearManual);
    layout->addLayout(manualButtons);
    status_ = new QLabel(tr("待命"), this);
    status_->setObjectName(QStringLiteral("mosaicStatus"));
    status_->setWordWrap(true);
    layout->addWidget(status_);

    connect(plan, &QPushButton::clicked, this, [this] { rebuildPlan(); });
    connect(useReference, &QPushButton::clicked, this,
            [this] { useCurrentFrameAsReference(); });
    connect(recordManual, &QPushButton::clicked, this,
            [this] { recordManualTile(); });
    connect(clearManual, &QPushButton::clicked, this, [this] {
        coverage_->clearCaptured();
        manualPreviousImage_ = {};
        manualSensorOffsetDegrees_ = {};
        manualTileCount_ = 0;
        manualCenterProvisional_ = false;
        status_->setText(tr("手动拼接记录已清空；参考月面仍保留。"));
    });
    connect(autoFov, &QPushButton::clicked, this,
            [this] { refreshAutomaticFieldOfView(); });
    connect(runButton_, &QPushButton::clicked, this, [this] { toggleRun(); });
    connect(pauseButton_, &QPushButton::clicked, this, [this] {
        paused_ = !paused_;
        pauseButton_->setText(paused_ ? tr("继续") : tr("暂停"));
        if (!paused_) runNextTile();
    });
    connect(stopButton_, &QPushButton::clicked, this, [this] {
        stopButton_->setEnabled(false);
        finishRun(tr("自动马赛克已停止；已保留当前覆盖预览。"));
    });
    connect(target_, &QComboBox::currentIndexChanged, this, [this](int index) {
        if (index == 0) {
            targetWidth_->setValue(0.55);
            targetHeight_->setValue(0.55);
        } else if (index == 1) {
            targetWidth_->setValue(0.57);
            targetHeight_->setValue(0.57);
        }
        lunarPhaseControls_->setVisible(index == 1);
        refreshAutomaticFieldOfView();
    });
    connect(lunarPhasePlanning_, &QCheckBox::toggled,
            this, [this] { rebuildPlan(); });
    connect(lunarIllumination_, &QDoubleSpinBox::valueChanged,
            this, [this] { rebuildPlan(); });
    connect(lunarBrightLimbAngle_, &QDoubleSpinBox::valueChanged,
            this, [this] { rebuildPlan(); });
    connect(maximumStepFraction_, &QDoubleSpinBox::valueChanged,
            this, [this](double value) {
                QSettings{}.setValue(QStringLiteral("mosaic/maximumStepFraction"),
                                     value);
            });
    connect(runButton_, &QPushButton::clicked, stopButton_,
            [this] { stopButton_->setEnabled(running_); });
    maximumStepFraction_->setValue(
        std::clamp(QSettings{}.value(
            QStringLiteral("mosaic/maximumStepFraction"), 35.0).toDouble(),
            10.0, 70.0));
    rebuildPlan();
}

void MosaicCapturePanel::refreshAutomaticFieldOfView()
{
    const auto fov = hooks_.currentFieldOfView ? hooks_.currentFieldOfView() : std::nullopt;
    if (!fov || fov->width() <= 0.0 || fov->height() <= 0.0) {
        status_->setText(tr("无法自动读取视场：请在“选项 → 设备”确认全局焦距，并确认当前相机已报告像元尺寸、ROI 和合并像素。"));
        return;
    }
    QSizeF accepted = *fov;
    QString source = hooks_.currentFieldOfViewSource
        ? hooks_.currentFieldOfViewSource()
        : tr("相机像元 × 当前 ROI/bin × 全局焦距");
    if (hooks_.currentObjectGeometry && target_->currentIndex() <= 1) {
        const auto geometry = hooks_.currentObjectGeometry();
        if (geometry && geometry->detected &&
            (!geometry->clipped || geometry->limbFitReliable) &&
            geometry->diameterPixels > 64.0 &&
            geometry->frameSize.width() > 0 && geometry->frameSize.height() > 0) {
            const QSizeF outlineField(
                targetWidth_->value() * geometry->frameSize.width() /
                    geometry->diameterPixels,
                targetHeight_->value() * geometry->frameSize.height() /
                    geometry->diameterPixels);
            const double disagreement = std::max(
                std::abs(outlineField.width() / accepted.width() - 1.0),
                std::abs(outlineField.height() / accepted.height() - 1.0));
            // A complete measured solar/lunar limb is a direct in-session plate
            // scale reference and catches a wrong focal length/reducer value.
            if (disagreement > 0.08) {
                accepted = outlineField;
                source = geometry->clipped
                    ? tr("当前局部月缘/日缘拟合反算（与光学参数相差 %1%）")
                          .arg(disagreement * 100.0, 0, 'f', 0)
                    : tr("当前完整轮廓反算（与光学参数相差 %1%）")
                          .arg(disagreement * 100.0, 0, 'f', 0);
            }
        } else if (geometry && geometry->clipped) {
            source += tr("；当前局部轮廓拟合可信度不足，未用它反算");
        }
    }
    fieldWidth_->setValue(accepted.width());
    fieldHeight_->setValue(accepted.height());
    if (target_->currentIndex() == 1 && hooks_.previewSnapshot &&
        hooks_.currentObjectGeometry) {
        const auto geometry = hooks_.currentObjectGeometry();
        const auto snapshot = hooks_.previewSnapshot();
        if (geometry && geometry->detected && !snapshot.isNull()) {
            bool directionMeasuredFromFrame = false;
            const auto gray = snapshot.convertToFormat(QImage::Format_Grayscale8)
                                  .scaled(128, 128, Qt::IgnoreAspectRatio,
                                          Qt::SmoothTransformation);
            double weight = 0.0;
            double brightX = 0.0;
            double brightY = 0.0;
            const double bodyX = geometry->centerPixels.x() * gray.width() /
                                 std::max(1, geometry->frameSize.width());
            const double bodyY = geometry->centerPixels.y() * gray.height() /
                                 std::max(1, geometry->frameSize.height());
            const double bodyRadius = geometry->diameterPixels * 0.5 *
                0.5 * (gray.width() / static_cast<double>(
                           std::max(1, geometry->frameSize.width())) +
                       gray.height() / static_cast<double>(
                           std::max(1, geometry->frameSize.height())));
            for (int y = 0; y < gray.height(); y += 2) {
                const auto* line = gray.constScanLine(y);
                for (int x = 0; x < gray.width(); x += 2) {
                    if (std::hypot(x - bodyX, y - bodyY) > bodyRadius * 0.96) {
                        continue;
                    }
                    const double value = line[x];
                    const double sampleWeight = value * value;
                    weight += sampleWeight;
                    brightX += x * sampleWeight;
                    brightY += y * sampleWeight;
                }
            }
            if (weight > 0.0) {
                brightX /= weight;
                brightY /= weight;
                // A clipped disc has an off-centre visible aperture, which
                // biases an intensity centroid toward the ROI edge.  Use this
                // direct measurement only for a complete disc; partial frames
                // use their feature/WCS orientation below.
                if (!geometry->clipped &&
                    std::hypot(brightX - bodyX, brightY - bodyY) > 3.0) {
                    const QSignalBlocker blocker(lunarBrightLimbAngle_);
                    lunarBrightLimbAngle_->setValue(
                        std::atan2(brightY - bodyY, brightX - bodyX) *
                        180.0 / std::numbers::pi);
                    source += tr("；月相亮面方向由当前画面识别");
                    directionMeasuredFromFrame = true;
                }
            }
            if (!directionMeasuredFromFrame && geometry->orientationReliable) {
                const bool waxing = std::abs(std::remainder(
                    lunarBrightLimbAngle_->value(), 360.0)) < 90.0;
                double eastWest = geometry->mirrored ? -90.0 : 90.0;
                if (!waxing) eastWest += 180.0;
                const QSignalBlocker blocker(lunarBrightLimbAngle_);
                lunarBrightLimbAngle_->setValue(std::remainder(
                    geometry->northClockwiseDegrees + eastWest, 360.0));
                source += geometry->clipped
                    ? tr("；局部月相方向由月面特征/WCS 朝向换算")
                    : tr("；月相方向由已校准北向换算");
            }
        }
    }
    rebuildPlan();
    status_->setText(tr("已读取视场 %1° × %2°；来源：%3。")
                         .arg(accepted.width(), 0, 'f', 4)
                         .arg(accepted.height(), 0, 'f', 4)
                         .arg(source));
}

void MosaicCapturePanel::rebuildPlan(bool allowWhileRunning)
{
    if (running_ && !allowWhileRunning) return;
    try {
        tiles_ = planEllipticalMosaic(
            targetWidth_->value(), targetHeight_->value(),
            fieldWidth_->value(), fieldHeight_->value(),
            overlap_->value() / 100.0);
        const bool phaseMask = target_->currentIndex() == 1 &&
                               lunarPhasePlanning_->isChecked();
        const double illuminated = lunarIllumination_->value() / 100.0;
        const double phaseAngle = lunarBrightLimbAngle_->value();
        if (phaseMask) {
            std::erase_if(tiles_, [&](const MosaicTile& tile) {
                int illuminatedSamples = 0;
                for (int sampleY = 0; sampleY <= 8; ++sampleY) {
                    for (int sampleX = 0; sampleX <= 8; ++sampleX) {
                        const double x = tile.centerX +
                            (sampleX / 8.0 - 0.5) * fieldWidth_->value();
                        const double y = tile.centerY +
                            (sampleY / 8.0 - 0.5) * fieldHeight_->value();
                        if (insideIlluminatedDisc(
                                x, y, targetWidth_->value(), targetHeight_->value(),
                                illuminated, phaseAngle)) {
                            ++illuminatedSamples;
                        }
                    }
                }
                // Do not schedule an almost empty tile merely because one
                // corner touches the illuminated crescent.
                return illuminatedSamples < 7;
            });
        }
        coverage_->setLunarPhaseMask(phaseMask, illuminated, phaseAngle);
        coverage_->setPlan(tiles_, targetWidth_->value(), targetHeight_->value(),
                           fieldWidth_->value(), fieldHeight_->value());
        if (running_) {
            coveredTiles_.assign(tiles_.size(), false);
            for (const auto& captured : coverage_->capturedTiles())
                updateCoveredTiles(captured.tile);
            approachingTile_ = false;
        }
        status_->setText(phaseMask
            ? tr("候选覆盖区：%1 块；已按 %2% 月相和亮面方向裁剪。执行时将从边缘起步，并在每次配准后重新选择相邻缺口。")
                  .arg(tiles_.size()).arg(lunarIllumination_->value(), 0, 'f', 1)
            : tr("候选覆盖区：%1 块；执行时将从边缘起步，并在每次配准后重新选择相邻缺口。").arg(tiles_.size()));
    } catch (const std::exception& error) {
        tiles_.clear();
        status_->setText(tr("规划失败：%1").arg(QString::fromUtf8(error.what())));
    }
}

void MosaicCapturePanel::adoptVerifiedFieldOfView()
{
    if (!hooks_.currentFieldOfView) return;
    const auto verified = hooks_.currentFieldOfView();
    if (!verified || verified->width() <= 0.0 ||
        verified->height() <= 0.0) return;
    const double oldWidth = fieldWidth_->value();
    const double oldHeight = fieldHeight_->value();
    const double xScale = verified->width() / oldWidth;
    const double yScale = verified->height() / oldHeight;
    if (!std::isfinite(xScale) || !std::isfinite(yScale) ||
        (std::abs(xScale - 1.0) < 0.02 &&
         std::abs(yScale - 1.0) < 0.02)) return;
    // Until reference registration, sensor offsets are in the provisional
    // FOV's degree units.  Rescale *all* sensor-space state together; the
    // actual RA/Dec target offsets remain celestial degrees and are not
    // rescaled.  Existing captures then land at the same pixel-relative
    // places on the newly sized plan.
    bodyCenterFromAnchorDegrees_.setX(bodyCenterFromAnchorDegrees_.x() * xScale);
    bodyCenterFromAnchorDegrees_.setY(bodyCenterFromAnchorDegrees_.y() * yScale);
    lastActualSensorOffsetDegrees_.setX(
        lastActualSensorOffsetDegrees_.x() * xScale);
    lastActualSensorOffsetDegrees_.setY(
        lastActualSensorOffsetDegrees_.y() * yScale);
    currentCommandedSensorOffsetDegrees_.setX(
        currentCommandedSensorOffsetDegrees_.x() * xScale);
    currentCommandedSensorOffsetDegrees_.setY(
        currentCommandedSensorOffsetDegrees_.y() * yScale);
    manualSensorOffsetDegrees_.setX(manualSensorOffsetDegrees_.x() * xScale);
    manualSensorOffsetDegrees_.setY(manualSensorOffsetDegrees_.y() * yScale);
    skyToSensorXX_ *= xScale;
    skyToSensorXY_ *= xScale;
    skyToSensorYX_ *= yScale;
    skyToSensorYY_ *= yScale;
    coverage_->rescaleCapturedAroundTarget(xScale, yScale);
    const QSignalBlocker blockWidth(fieldWidth_);
    const QSignalBlocker blockHeight(fieldHeight_);
    fieldWidth_->setValue(verified->width());
    fieldHeight_->setValue(verified->height());
    rebuildPlan(true);
    status_->setText(tr("参考纹理已校正视场：%1° × %2°；之前拼片和赤道仪方向矩阵已同步换算，覆盖区重新规划。")
        .arg(fieldWidth_->value(), 0, 'f', 4)
        .arg(fieldHeight_->value(), 0, 'f', 4));
}

void MosaicCapturePanel::tryAnchorFromCurrentFrame()
{
    if (!provisionalBodyCenter_ || !hooks_.currentObjectGeometry) return;
    // Texture registration may become possible before the whole limb appears.
    // Try once even on the first tile: an all-interior field has no limb or
    // useful brightness direction, but may contain enough named surface
    // texture to anchor immediately. Subsequent exploration retries are
    // throttled to every second step.
    if (hooks_.refineObjectGeometry &&
        (provisionalExplorationSteps_ == 0 ||
         provisionalExplorationSteps_ % 2 == 0))
        hooks_.refineObjectGeometry();
    const auto geometry = hooks_.currentObjectGeometry();
    if (!geometry || !geometry->detected ||
        (geometry->clipped && !geometry->limbFitReliable) ||
        geometry->frameSize.isEmpty() ||
        !std::isfinite(geometry->centerPixels.x()) ||
        !std::isfinite(geometry->centerPixels.y())) return;
    const QPointF measuredCenterFromAnchor = lastActualSensorOffsetDegrees_ +
        QPointF(
            (geometry->centerPixels.x() - geometry->frameSize.width() * 0.5) *
                fieldWidth_->value() / geometry->frameSize.width(),
            (geometry->centerPixels.y() - geometry->frameSize.height() * 0.5) *
                fieldHeight_->value() / geometry->frameSize.height());
    const QPointF correction = measuredCenterFromAnchor -
        bodyCenterFromAnchorDegrees_;
    bodyCenterFromAnchorDegrees_ = measuredCenterFromAnchor;
    provisionalBodyCenter_ = false;
    coverage_->shiftCaptured(-correction.x(), -correction.y());
    // A validated reference radius supersedes the optical estimate; this
    // rescales every recorded offset and then replans from the current field.
    adoptVerifiedFieldOfView();
    coveredTiles_.assign(tiles_.size(), false);
    for (const auto& captured : coverage_->capturedTiles())
        updateCoveredTiles(captured.tile);
    approachingTile_ = false;
    status_->setText(tr("已用可信月面纹理/坐标取得月心；此前拼片已校正 %1′，后续从当前实际位置补全缺口。")
        .arg(std::hypot(correction.x(), correction.y()) * 60.0, 0, 'f', 2));
}

void MosaicCapturePanel::toggleRun()
{
    if (running_) return;
    rebuildPlan();
    if (tiles_.empty() || !hooks_.begin) return;
    anchorImage_ = hooks_.previewSnapshot ? hooks_.previewSnapshot() : QImage{};
    if (anchorImage_.isNull()) {
        finishRun(tr("无法开始：当前预览还没有可用于轮廓识别和方向标定的画面。"), true);
        return;
    }
    bodyCenterFromAnchorDegrees_ = {};
    provisionalBodyCenter_ = true;
    provisionalInteriorDirection_ = {};
    if (hooks_.currentObjectGeometry) {
        const auto geometry = hooks_.currentObjectGeometry();
        if (geometry && geometry->detected && !geometry->frameSize.isEmpty() &&
            std::isfinite(geometry->centerPixels.x()) &&
            std::isfinite(geometry->centerPixels.y())) {
            provisionalBodyCenter_ = geometry->clipped &&
                !geometry->limbFitReliable;
            bodyCenterFromAnchorDegrees_ = {
                (geometry->centerPixels.x() - geometry->frameSize.width() * 0.5) *
                    fieldWidth_->value() / geometry->frameSize.width(),
                (geometry->centerPixels.y() - geometry->frameSize.height() * 0.5) *
                    fieldHeight_->value() / geometry->frameSize.height(),
            };
            bodyCenterFromAnchorDegrees_.setX(std::clamp(
                bodyCenterFromAnchorDegrees_.x(),
                -targetWidth_->value() * 0.5 - fieldWidth_->value() * 0.5,
                targetWidth_->value() * 0.5 + fieldWidth_->value() * 0.5));
            bodyCenterFromAnchorDegrees_.setY(std::clamp(
                bodyCenterFromAnchorDegrees_.y(),
                -targetHeight_->value() * 0.5 - fieldHeight_->value() * 0.5,
                targetHeight_->value() * 0.5 + fieldHeight_->value() * 0.5));
        }
    }
    if (provisionalBodyCenter_) {
        // A short arc can fit a completely wrong full circle. Place the
        // provisional first tile on the visible side of the background disc,
        // not at that false centre; reference registration will re-anchor it.
        const QPointF inside = illuminatedInteriorDirection(anchorImage_);
        if (!inside.isNull()) {
            bodyCenterFromAnchorDegrees_ = QPointF(
                inside.x() * (targetWidth_->value() * 0.5 -
                    std::min(fieldWidth_->value(), targetWidth_->value()) * 0.25),
                inside.y() * (targetHeight_->value() * 0.5 -
                    std::min(fieldHeight_->value(), targetHeight_->value()) * 0.25));
            provisionalInteriorDirection_ = inside;
        }
    }
    running_ = true;
    paused_ = false;
    nextTile_ = 0;
    currentTileIndex_ = 0;
    coveredTiles_.assign(tiles_.size(), false);
    previousRegistrationImage_ = anchorImage_;
    lastActualSensorOffsetDegrees_ = {};
    currentCommandedSensorOffsetDegrees_ = {};
    currentRequestedSkyOffsetDegrees_ = {};
    axesCalibrated_ = false;
    approachingTile_ = false;
    provisionalExplorationSteps_ = 0;
    stationaryMoveCount_ = 0;
    coverage_->clearCaptured();
    runButton_->setEnabled(false);
    pauseButton_->setEnabled(true);
    status_->setText(provisionalBodyCenter_
        ? tr("局部圆心暂作参考：从当前位置拍第一片，后续按重叠特征小步推进；得到可信圆心后自动校正覆盖图。")
        : tr("正在读取赤道仪中心坐标…"));
    hooks_.begin([this](bool success, const QString& error) {
        if (!running_) return;
        if (!success) {
            finishRun(tr("无法开始自动马赛克：%1").arg(error), true);
            return;
        }
        calibrateMountAxes([this](bool calibrated, const QString& calibrationError) {
            if (!running_) return;
            if (!calibrated) {
                finishRun(tr("方向标定失败，未开始扫掠：%1").arg(calibrationError), true);
                return;
            }
            runNextTile();
        });
    });
}

void MosaicCapturePanel::calibrateMountAxes(
    std::function<void(bool, const QString&)> completion)
{
    if (!calibrateAxes_->isChecked()) {
        axesCalibrated_ = false;
        completion(true, {});
        return;
    }
    if (!hooks_.moveToSkyOffset || !hooks_.previewSnapshot) {
        completion(false, tr("当前赤道仪接口不支持闭环方向标定"));
        return;
    }
    // Probe each axis once, in sequence, and stay at the final position.
    // The older east->origin->north->origin pattern looked like repeated
    // overshoots and wasted four slews before the first mosaic tile.
    struct OneWayCalibration {
        QImage eastImage;
        MosaicTranslationRegistration east;
    };
    const auto probe = std::make_shared<OneWayCalibration>();
    // A stale optical FOV must not turn a 5% probe into a several-arcminute slew.
    const double eastStep = std::clamp(fieldWidth_->value() * 0.05,
                                       0.001, 0.006);
    const double northStep = std::clamp(fieldHeight_->value() * 0.05,
                                        0.001, 0.006);
    const int settle = std::max(
        350, static_cast<int>(settlingSeconds_->value() * 1000.0));
    status_->setText(tr("方向标定：天球东向 5% 视场小步探测…"));
    hooks_.moveToSkyOffset(eastStep, 0.0,
        [this, completion, probe, eastStep, northStep, settle](
            bool moved, const QString& error) {
            if (!running_) return;
            if (!moved) {
                completion(false, tr("东向小步探测失败：%1").arg(error));
                return;
            }
            QTimer::singleShot(settle, this,
                [this, completion, probe, eastStep, northStep, settle] {
                if (!running_) return;
                probe->eastImage = hooks_.previewSnapshot();
                const double expected = eastStep /
                    std::max(0.001, fieldWidth_->value()) * anchorImage_.width();
                probe->east = registerMosaicTranslation(
                    anchorImage_, probe->eastImage,
                    {.expectedMagnitudePixels = expected,
                     .tolerancePixels = std::max(12.0, expected * 0.7)});
                if (!probe->east.valid) {
                    completion(false, tr("东向小步后未识别到可靠重叠特征；停止而不盲动。"));
                    return;
                }
                status_->setText(tr("方向标定：从当前位置再向天球北侧小步探测…"));
                hooks_.moveToSkyOffset(eastStep, northStep,
                    [this, completion, probe, eastStep, northStep, settle](
                        bool movedNorth, const QString& northError) {
                    if (!running_) return;
                    if (!movedNorth) {
                        completion(false, tr("北向小步探测失败：%1")
                                              .arg(northError));
                        return;
                    }
                    QTimer::singleShot(settle, this,
                        [this, completion, probe, eastStep, northStep] {
                        if (!running_) return;
                        const QImage finalImage = hooks_.previewSnapshot();
                        const double expected = northStep /
                            std::max(0.001, fieldHeight_->value()) *
                            probe->eastImage.height();
                        const auto north = registerMosaicTranslation(
                            probe->eastImage, finalImage,
                            {.expectedMagnitudePixels = expected,
                             .tolerancePixels = std::max(12.0, expected * 0.7)});
                        if (!north.valid) {
                            completion(false, tr("北向小步后未识别到可靠重叠特征；停止而不盲动。"));
                            return;
                        }
                        const auto toDegrees = [this](const QPointF& pixels) {
                            return QPointF(
                                pixels.x() * fieldWidth_->value() /
                                    std::max(1, anchorImage_.width()),
                                pixels.y() * fieldHeight_->value() /
                                    std::max(1, anchorImage_.height()));
                        };
                        const auto eastSensor = toDegrees(
                            probe->east.cameraCenterDisplacementPixels);
                        const auto northSensor = toDegrees(
                            north.cameraCenterDisplacementPixels);
                        skyToSensorXX_ = eastSensor.x() / eastStep;
                        skyToSensorYX_ = eastSensor.y() / eastStep;
                        skyToSensorXY_ = northSensor.x() / northStep;
                        skyToSensorYY_ = northSensor.y() / northStep;
                        const double determinant = skyToSensorXX_ *
                            skyToSensorYY_ - skyToSensorXY_ * skyToSensorYX_;
                        if (!std::isfinite(determinant) ||
                            std::abs(determinant) < 0.08) {
                            completion(false, tr("两次小步没有形成可靠的方向矩阵。"));
                            return;
                        }
                        axesCalibrated_ = true;
                        previousRegistrationImage_ = finalImage;
                        lastActualSensorOffsetDegrees_ =
                            eastSensor + northSensor;
                        currentCommandedSensorOffsetDegrees_ =
                            lastActualSensorOffsetDegrees_;
                        currentRequestedSkyOffsetDegrees_ =
                            QPointF(eastStep, northStep);
                        status_->setText(tr("两次 5% 视场小步标定完成；保留当前位置，准备走向最近的边缘拼片。"));
                        completion(true, {});
                    });
                });
            });
        });
    return;
    struct CalibrationState {
        MosaicTranslationRegistration east;
        MosaicTranslationRegistration north;
    };
    const auto state = std::make_shared<CalibrationState>();
    const double eastProbe = std::max(0.003, fieldWidth_->value() * 0.12);
    const double northProbe = std::max(0.003, fieldHeight_->value() * 0.12);
    const int settleMilliseconds = std::max(
        350, static_cast<int>(settlingSeconds_->value() * 1000.0));
    status_->setText(tr("闭环标定 1/2：向天球东侧小步探测…"));
    hooks_.moveToSkyOffset(
        eastProbe, 0.0,
        [this, completion, state, eastProbe, northProbe,
         settleMilliseconds](bool moved, const QString& error) {
            if (!running_) return;
            if (!moved) {
                completion(false, tr("天球东向探测移动失败：%1").arg(error));
                return;
            }
            QTimer::singleShot(
                settleMilliseconds, this,
                [this, completion, state, eastProbe, northProbe,
                 settleMilliseconds] {
                    const double expectedPixels = eastProbe /
                        std::max(0.001, fieldWidth_->value()) * anchorImage_.width();
                    state->east = registerMosaicTranslation(
                        anchorImage_, hooks_.previewSnapshot(),
                        {.expectedMagnitudePixels = expectedPixels,
                         .tolerancePixels = std::min(anchorImage_.width(),
                                                    anchorImage_.height()) * 0.10});
                    status_->setText(tr("闭环标定 2/2：回到起点并向天球北侧小步探测…"));
                    hooks_.moveToSkyOffset(
                        0.0, 0.0,
                        [this, completion, state, eastProbe, northProbe,
                         settleMilliseconds](bool returned, const QString& returnError) {
                            if (!running_) return;
                            if (!returned) {
                                completion(false, tr("标定回到起点失败：%1")
                                                      .arg(returnError));
                                return;
                            }
                            QTimer::singleShot(
                                settleMilliseconds, this,
                                [this, completion, state, eastProbe, northProbe,
                                 settleMilliseconds] {
                                    hooks_.moveToSkyOffset(
                                        0.0, northProbe,
                                        [this, completion, state, eastProbe,
                                         northProbe, settleMilliseconds](
                                            bool movedNorth,
                                            const QString& northError) {
                                            if (!running_) return;
                                            if (!movedNorth) {
                                                completion(false,
                                                    tr("天球北向探测移动失败：%1")
                                                        .arg(northError));
                                                return;
                                            }
                                            QTimer::singleShot(
                                                settleMilliseconds, this,
                                                [this, completion, state,
                                                 eastProbe, northProbe,
                                                 settleMilliseconds] {
                                                    const double expectedPixels =
                                                        northProbe /
                                                        std::max(0.001, fieldHeight_->value()) *
                                                        anchorImage_.height();
                                                    state->north =
                                                        registerMosaicTranslation(
                                                            anchorImage_,
                                                            hooks_.previewSnapshot(),
                                                            {.expectedMagnitudePixels = expectedPixels,
                                                             .tolerancePixels = std::min(
                                                                 anchorImage_.width(),
                                                                 anchorImage_.height()) * 0.10});
                                                    hooks_.moveToSkyOffset(
                                                        0.0, 0.0,
                                                        [this, completion, state,
                                                         eastProbe, northProbe,
                                                         settleMilliseconds](
                                                            bool centered,
                                                            const QString& centerError) {
                                                            if (!centered) {
                                                                completion(false,
                                                                    tr("标定后回到起点失败：%1")
                                                                        .arg(centerError));
                                                                return;
                                                            }
                                                            if (!state->east.valid ||
                                                                !state->north.valid) {
                                                                completion(false,
                                                                    tr("相邻画面特征不足，无法可靠识别赤道仪方向"));
                                                                return;
                                                            }
                                                            const auto toDegrees =
                                                                [this](const QPointF& pixels) {
                                                                    return QPointF(
                                                                        pixels.x() * fieldWidth_->value() /
                                                                            std::max(1, anchorImage_.width()),
                                                                        pixels.y() * fieldHeight_->value() /
                                                                            std::max(1, anchorImage_.height()));
                                                                };
                                                            const auto eastSensor =
                                                                toDegrees(state->east.cameraCenterDisplacementPixels);
                                                            const auto northSensor =
                                                                toDegrees(state->north.cameraCenterDisplacementPixels);
                                                            skyToSensorXX_ = eastSensor.x() / eastProbe;
                                                            skyToSensorYX_ = eastSensor.y() / eastProbe;
                                                            skyToSensorXY_ = northSensor.x() / northProbe;
                                                            skyToSensorYY_ = northSensor.y() / northProbe;
                                                            const double determinant =
                                                                skyToSensorXX_ * skyToSensorYY_ -
                                                                skyToSensorXY_ * skyToSensorYX_;
                                                            if (!std::isfinite(determinant) ||
                                                                std::abs(determinant) < 0.08) {
                                                                completion(false,
                                                                    tr("两次探测没有形成可逆的相机方向矩阵"));
                                                                return;
                                                            }
                                                            axesCalibrated_ = true;
                                                            previousRegistrationImage_ = anchorImage_;
                                                            lastActualSensorOffsetDegrees_ = {};
                                                            status_->setText(
                                                                tr("方向标定完成：东向相关 %1，北向相关 %2；现在从最近的月缘/日缘开始。")
                                                                    .arg(state->east.score, 0, 'f', 3)
                                                                    .arg(state->north.score, 0, 'f', 3));
                                                            QTimer::singleShot(
                                                                settleMilliseconds, this,
                                                                [completion] {
                                                                    completion(true, {});
                                                                });
                                                        });
                                                });
                                        });
                                });
                        });
                });
        });
}

QPointF MosaicCapturePanel::offsetFor(const MosaicTile& tile) const
{
    return {tile.centerX - targetWidth_->value() * 0.5,
            tile.centerY - targetHeight_->value() * 0.5};
}

QPointF MosaicCapturePanel::skyOffsetForSensorOffset(
    const QPointF& sensorOffset) const
{
    if (!axesCalibrated_) return sensorOffset;
    const double determinant = skyToSensorXX_ * skyToSensorYY_ -
                               skyToSensorXY_ * skyToSensorYX_;
    if (std::abs(determinant) < 1.0e-9) return sensorOffset;
    return {
        (skyToSensorYY_ * sensorOffset.x() -
         skyToSensorXY_ * sensorOffset.y()) / determinant,
        (-skyToSensorYX_ * sensorOffset.x() +
         skyToSensorXX_ * sensorOffset.y()) / determinant,
    };
}

void MosaicCapturePanel::boundCurrentSkyStep(double maximumAxisDegrees)
{
    // The image supplies the actual position. Reusing the inverse transform
    // of an absolute grid centre sends the *same* mount target after backlash
    // or lunar drift, even when registration says that centre was missed.
    // Apply the remaining image displacement relative to the last command.
    const QPointF skyDelta = skyOffsetForSensorOffset(
        currentCommandedSensorOffsetDegrees_ - lastActualSensorOffsetDegrees_);
    const double largestAxis = std::max(std::abs(skyDelta.x()),
                                        std::abs(skyDelta.y()));
    if (largestAxis > maximumAxisDegrees) {
        const double fraction = maximumAxisDegrees / largestAxis;
        currentCommandedSensorOffsetDegrees_ =
            lastActualSensorOffsetDegrees_ +
            (currentCommandedSensorOffsetDegrees_ -
             lastActualSensorOffsetDegrees_) * fraction;
        currentRequestedSkyOffsetDegrees_ += skyDelta * fraction;
        transitStep_ = true;
    } else {
        currentRequestedSkyOffsetDegrees_ += skyDelta;
    }
}

std::size_t MosaicCapturePanel::chooseNextMissingTile() const
{
    if (tiles_.empty()) return tiles_.size();
    std::size_t best = tiles_.size();
    double bestScore = std::numeric_limits<double>::infinity();
    double maximumRadius = 0.0;
    for (std::size_t index = 0; index < tiles_.size(); ++index) {
        if (index < coveredTiles_.size() && coveredTiles_[index]) continue;
        const auto offset = offsetFor(tiles_[index]);
        maximumRadius = std::max(maximumRadius, std::hypot(
            offset.x() / std::max(0.001, targetWidth_->value()),
            offset.y() / std::max(0.001, targetHeight_->value())));
    }
    for (std::size_t index = 0; index < tiles_.size(); ++index) {
        if (index < coveredTiles_.size() && coveredTiles_[index]) continue;
        const auto bodyOffset = offsetFor(tiles_[index]);
        const QPointF requested = bodyCenterFromAnchorDegrees_ + bodyOffset;
        const double distance = std::hypot(
            requested.x() - lastActualSensorOffsetDegrees_.x(),
            requested.y() - lastActualSensorOffsetDegrees_.y());
        const double radius = std::hypot(
            bodyOffset.x() / std::max(0.001, targetWidth_->value()),
            bodyOffset.y() / std::max(0.001, targetHeight_->value()));
        // On the first step, select the nearest tile on the outside frontier.
        // Later, stay local while giving uncovered outer gaps a small priority.
        const bool first = nextTile_ == 0;
        const QPointF currentFromBody =
            lastActualSensorOffsetDegrees_ - bodyCenterFromAnchorDegrees_;
        const double currentRadius = std::hypot(
            currentFromBody.x() / std::max(0.001, targetWidth_->value()),
            currentFromBody.y() / std::max(0.001, targetHeight_->value()));
        if (first && currentRadius < 0.25 &&
            radius + 0.12 < maximumRadius) continue;
        const double score = distance - radius *
            std::min(fieldWidth_->value(), fieldHeight_->value()) * 0.10;
        if (score < bestScore) {
            best = index;
            bestScore = score;
        }
    }
    return best;
}

void MosaicCapturePanel::updateCoveredTiles(const MosaicTile& actualTile)
{
    // A well-registered frame can also close a nearby planned gap. This is how
    // the traversal recovers from backlash or a non-rectangular previous step
    // instead of insisting on every originally drawn grid centre.
    for (std::size_t index = 0; index < tiles_.size(); ++index) {
        if (coveredTiles_[index]) continue;
        const double normalizedX = std::abs(
            tiles_[index].centerX - actualTile.centerX) /
            std::max(0.001, fieldWidth_->value());
        const double normalizedY = std::abs(
            tiles_[index].centerY - actualTile.centerY) /
            std::max(0.001, fieldHeight_->value());
        if (normalizedX <= 0.18 && normalizedY <= 0.18) {
            coveredTiles_[index] = true;
        }
    }
}

void MosaicCapturePanel::runNextTile()
{
    if (!running_ || paused_) return;
    // A thin crescent supplies a direction, not a trustworthy centre. Explore
    // toward visible texture instead of pursuing a possibly wrong fixed grid.
    if (provisionalBodyCenter_ && nextTile_ > 0) {
        if (provisionalExplorationSteps_ >= 24) {
            finishRun(tr("已经完成 24 次小步探索，仍未取得可信月心；已保留拼片，停止继续移动。"), true);
            return;
        }
        const QPointF observed = illuminatedInteriorDirection(
            previousRegistrationImage_);
        if (!observed.isNull()) provisionalInteriorDirection_ = observed;
        if (provisionalInteriorDirection_.isNull()) {
            finishRun(tr("当前画面不足以判断月面内侧方向；已保留首片，未进行盲目移动。"), true);
            return;
        }
        const double fraction = maximumStepFraction_->value() / 100.0;
        // Unknown optical scale: limit each axis to 0.9 arcmin even if the
        // configured FOV is many times larger than the real sensor FOV.
        const double stepX = std::min(fieldWidth_->value() * fraction, 0.015);
        const double stepY = std::min(fieldHeight_->value() * fraction, 0.015);
        currentCommandedSensorOffsetDegrees_ =
            lastActualSensorOffsetDegrees_ + QPointF(
                provisionalInteriorDirection_.x() * stepX,
                provisionalInteriorDirection_.y() * stepY);
        boundCurrentSkyStep(0.015);
        currentTileIndex_ = std::min(currentTileIndex_, tiles_.size() - 1);
        transitStep_ = true;
        ++provisionalExplorationSteps_;
        status_->setText(tr("月心未定：向可见月面内侧第 %1 次小步探索；单轴不超过 0.9′，到位后验证相邻纹理。")
            .arg(provisionalExplorationSteps_));
        if (!hooks_.moveToSkyOffset) {
            finishRun(tr("赤道仪没有可用的小步移动接口。"), true);
            return;
        }
        hooks_.moveToSkyOffset(currentRequestedSkyOffsetDegrees_.x(),
                              currentRequestedSkyOffsetDegrees_.y(),
            [this](bool success, const QString& error) {
                if (!running_) return;
                if (!success) {
                    finishRun(tr("月面探索移动失败：%1").arg(error), true);
                    return;
                }
                QTimer::singleShot(std::max(250, static_cast<int>(
                    settlingSeconds_->value() * 1000.0)), this, [this] {
                    if (running_ && !paused_) verifyAndCaptureCurrentTile();
                });
            });
        return;
    }
    if (!approachingTile_) {
        currentTileIndex_ = chooseNextMissingTile();
        approachingTile_ = true;
        Logger::instance().write(LogLevel::Info, "mosaic.plan",
            QStringLiteral("select capture=%1 candidate=%2 missing=%3 actual=%4,%5")
                .arg(nextTile_ + 1).arg(currentTileIndex_)
                .arg(std::count(coveredTiles_.begin(), coveredTiles_.end(), false))
                .arg(lastActualSensorOffsetDegrees_.x(), 0, 'f', 7)
                .arg(lastActualSensorOffsetDegrees_.y(), 0, 'f', 7).toStdString());
    }
    if (currentTileIndex_ >= tiles_.size()) {
        approachingTile_ = false;
        finishRun(tr("自动马赛克完成：覆盖图没有检测到剩余缺块，共拍摄 %1 块。")
                      .arg(nextTile_));
        return;
    }
    const auto tile = tiles_[currentTileIndex_];
    const auto offset = bodyCenterFromAnchorDegrees_ + offsetFor(tile);
    const int displayIndex = static_cast<int>(nextTile_ + 1);
    coverage_->setCurrentIndex(static_cast<int>(currentTileIndex_));
    if (provisionalBodyCenter_ && nextTile_ == 0) {
        // A short visible limb does not locate the whole disc accurately.
        // Record the actual starting field before trusting the provisional
        // background circle or asking the mount to seek a distant grid tile.
        transitStep_ = false;
        currentCommandedSensorOffsetDegrees_ = lastActualSensorOffsetDegrees_;
        // The mount is still at the two calibration pulse targets. Keep that
        // *issued* sky position rather than recomputing it from a noisy
        // partial-limb registration matrix; the next hard step limit is
        // measured from the true command endpoint.
        if (!axesCalibrated_)
            currentRequestedSkyOffsetDegrees_ =
                skyOffsetForSensorOffset(lastActualSensorOffsetDegrees_);
        status_->setText(tr("圆心暂未精确定位：先在当前位置拍摄首片，不移动赤道仪；随后用相邻纹理和小步移动扩展。"));
        QTimer::singleShot(std::max(250, static_cast<int>(
            settlingSeconds_->value() * 1000.0)), this, [this] {
            if (running_ && !paused_) verifyAndCaptureCurrentTile();
        });
        return;
    }
    const auto missing = static_cast<int>(std::count(coveredTiles_.begin(),
                                                     coveredTiles_.end(), false));
    const QPointF delta = offset - lastActualSensorOffsetDegrees_;
    // Preserve at least 30-90% overlap on every transit step.  In particular,
    // do not jump a whole planned tile: real mounts can have backlash and a
    // long first slew made the old closed loop lose lunar features at once.
    const double stepFraction = maximumStepFraction_->value() / 100.0;
    const double safeX = std::max(0.001, fieldWidth_->value() * stepFraction);
    const double safeY = std::max(0.001, fieldHeight_->value() * stepFraction);
    const int transitSegments = std::max(1, static_cast<int>(std::ceil(std::max(
        std::abs(delta.x()) / safeX, std::abs(delta.y()) / safeY))));
    transitStep_ = transitSegments > 1;
    currentCommandedSensorOffsetDegrees_ = transitStep_
        ? lastActualSensorOffsetDegrees_ + delta / transitSegments
        : offset;
    status_->setText(transitStep_
        ? tr("正在用重叠特征走向第 %1 块的边缘起点（还需约 %2 步）；本步 X %3° / Y %4°…")
              .arg(displayIndex).arg(transitSegments)
              .arg(currentCommandedSensorOffsetDegrees_.x(), 0, 'f', 4)
              .arg(currentCommandedSensorOffsetDegrees_.y(), 0, 'f', 4)
        : tr("第 %1 块（剩余 %2 个覆盖缺口）：移动到 X %3° / Y %4°…")
                         .arg(displayIndex).arg(missing)
                         .arg(offset.x(), 0, 'f', 4).arg(offset.y(), 0, 'f', 4));
    boundCurrentSkyStep(0.015);
    const auto completion = [this, displayIndex](bool success, const QString& error) {
            if (!running_) return;
            if (!success) {
                finishRun(tr("第 %1 块移动失败：%2").arg(displayIndex).arg(error), true);
                return;
            }
            status_->setText(tr("第 %1/%2 块：等待稳定…")
                                 .arg(displayIndex).arg(tiles_.size()));
            QTimer::singleShot(static_cast<int>(settlingSeconds_->value() * 1000.0),
                               this, [this] {
                if (!running_ || paused_) return;
                verifyAndCaptureCurrentTile();
            });
        };
    if (axesCalibrated_ && hooks_.moveToSkyOffset) {
        hooks_.moveToSkyOffset(currentRequestedSkyOffsetDegrees_.x(),
                               currentRequestedSkyOffsetDegrees_.y(), completion);
    } else if (hooks_.moveToOffset) {
        hooks_.moveToOffset(displayIndex,
                            currentRequestedSkyOffsetDegrees_.x(),
                            currentRequestedSkyOffsetDegrees_.y(), completion);
    } else {
        finishRun(tr("赤道仪没有可用的移动接口"), true);
    }
}

void MosaicCapturePanel::verifyAndCaptureCurrentTile()
{
    if (!running_ || paused_ || currentTileIndex_ >= tiles_.size()) return;
    const int displayIndex = static_cast<int>(nextTile_ + 1);
    const auto image = hooks_.previewSnapshot ? hooks_.previewSnapshot() : QImage{};
    if (image.isNull()) {
        finishRun(tr("第 %1 块移动后没有取得预览画面，未拍摄。")
                      .arg(displayIndex), true);
        return;
    }
    const auto desired = currentCommandedSensorOffsetDegrees_;
    QPointF actual = desired;
    MosaicTranslationRegistration registration;
    const bool stationaryFirstTile = provisionalBodyCenter_ && nextTile_ == 0 &&
        std::hypot(desired.x() - lastActualSensorOffsetDegrees_.x(),
                   desired.y() - lastActualSensorOffsetDegrees_.y()) < 1.0e-8;
    if (stationaryFirstTile) {
        registration.valid = true;
        registration.score = 1.0;
    } else if (featureAlignment_->isChecked()) {
        const QPointF expectedMovement = desired - lastActualSensorOffsetDegrees_;
        const QPointF expectedPixels(
            expectedMovement.x() / std::max(0.001, fieldWidth_->value()) *
                previousRegistrationImage_.width(),
            expectedMovement.y() / std::max(0.001, fieldHeight_->value()) *
                previousRegistrationImage_.height());
        registration = registerMosaicTranslation(
            previousRegistrationImage_, image,
            {.expectedDisplacementPixels = expectedPixels,
             .tolerancePixels = std::min(previousRegistrationImage_.width(),
                                        previousRegistrationImage_.height()) * 0.16});
        if (!registration.valid) {
            finishRun(tr("第 %1 块与上一块的配准不可靠（相关 %2、前景重叠 %3、位移 %4/%5 px，预期 %6/%7 px）；为避免继续拍空场，已安全停止并保留缺口。")
                          .arg(displayIndex).arg(registration.score, 0, 'f', 3)
                          .arg(registration.overlap, 0, 'f', 3)
                          .arg(registration.cameraCenterDisplacementPixels.x(), 0, 'f', 1)
                          .arg(registration.cameraCenterDisplacementPixels.y(), 0, 'f', 1)
                          .arg(expectedPixels.x(), 0, 'f', 1)
                          .arg(expectedPixels.y(), 0, 'f', 1), true);
            return;
        }
        const QPointF movement(
            registration.cameraCenterDisplacementPixels.x() * fieldWidth_->value() /
                std::max(1, previousRegistrationImage_.width()),
            registration.cameraCenterDisplacementPixels.y() * fieldHeight_->value() /
                std::max(1, previousRegistrationImage_.height()));
        actual = lastActualSensorOffsetDegrees_ + movement;
        const double requestedPixels = std::hypot(expectedPixels.x(), expectedPixels.y());
        const double movedPixels = std::hypot(
            registration.cameraCenterDisplacementPixels.x(),
            registration.cameraCenterDisplacementPixels.y());
        stationaryMoveCount_ = requestedPixels > 4.0 &&
            movedPixels < std::max(1.0, requestedPixels * 0.05)
            ? stationaryMoveCount_ + 1 : 0;
        if (stationaryMoveCount_ >= 3) {
            finishRun(tr("连续移动指令后画面仍没有可测位移；已停止重复拍摄，请检查赤道仪运动与预览更新。"), true);
            return;
        }
    }
    // Do not chase a mathematically exact grid centre. An imperfect mount
    // scale, backlash or a partial limb can make this alternating correction
    // oscillate. The registered actual position is authoritative: record that
    // field and choose the next missing neighbour from the revised map.

    const bool missedCaptureCentre = !stationaryFirstTile &&
        (std::abs(actual.x() - desired.x()) > fieldWidth_->value() * 0.16 ||
         std::abs(actual.y() - desired.y()) > fieldHeight_->value() * 0.16);
    Logger::instance().write(LogLevel::Info, "mosaic.registration",
        QStringLiteral("capture=%1 candidate=%2 desired=%3,%4 actual=%5,%6 command=%7,%8 score=%9 transit=%10 missed=%11")
            .arg(displayIndex).arg(currentTileIndex_)
            .arg(desired.x(), 0, 'f', 7).arg(desired.y(), 0, 'f', 7)
            .arg(actual.x(), 0, 'f', 7).arg(actual.y(), 0, 'f', 7)
            .arg(currentRequestedSkyOffsetDegrees_.x(), 0, 'f', 7)
            .arg(currentRequestedSkyOffsetDegrees_.y(), 0, 'f', 7)
            .arg(registration.score, 0, 'f', 4).arg(transitStep_)
            .arg(missedCaptureCentre).toStdString());
    if (transitStep_ || missedCaptureCentre) {
        previousRegistrationImage_ = image;
        lastActualSensorOffsetDegrees_ = actual;
        tryAnchorFromCurrentFrame();
        status_->setText(tr("过渡步配准成功（相关 %1）；已按实际位置重新计算下一步，尚未拍摄。")
                             .arg(registration.score, 0, 'f', 3));
        QTimer::singleShot(0, this, [this] { runNextTile(); });
        return;
    }

    pendingRegistrationImage_ = image;
    pendingRegistrationScore_ = registration.valid ? registration.score : 1.0;
    const QPointF acceptedActual = actual;
    status_->setText(tr("第 %1 块已配准（相关 %2），现在拍摄 %3 帧…")
                         .arg(displayIndex)
                         .arg(pendingRegistrationScore_, 0, 'f', 3)
                         .arg(framesPerTile_->value()));
    hooks_.captureFrames(
        displayIndex, framesPerTile_->value(),
        [this, displayIndex, acceptedActual](bool captured,
                                             const QString& captureError) {
            if (!running_) return;
            if (!captured) {
                finishRun(tr("第 %1 块拍摄失败：%2")
                              .arg(displayIndex).arg(captureError), true);
                return;
            }
            QImage recordedImage = hooks_.previewSnapshot
                ? hooks_.previewSnapshot() : pendingRegistrationImage_;
            if (recordedImage.isNull()) recordedImage = pendingRegistrationImage_;
            QPointF recordedActual = acceptedActual;
            // A recording can last tens of seconds. The endpoint image and
            // its coordinates must describe the same instant; otherwise each
            // tile silently loses the drift during recording and the planner
            // repeatedly selects an already photographed gap.
            if (featureAlignment_->isChecked()) {
                const auto drift = registerMosaicTranslation(
                    pendingRegistrationImage_, recordedImage);
                if (drift.valid) {
                    recordedActual += QPointF(
                        drift.cameraCenterDisplacementPixels.x() * fieldWidth_->value() /
                            std::max(1, pendingRegistrationImage_.width()),
                        drift.cameraCenterDisplacementPixels.y() * fieldHeight_->value() /
                            std::max(1, pendingRegistrationImage_.height()));
                } else {
                    recordedImage = pendingRegistrationImage_;
                }
            }
            MosaicTile actualTile = tiles_[currentTileIndex_];
            actualTile.centerX = targetWidth_->value() * 0.5 +
                recordedActual.x() - bodyCenterFromAnchorDegrees_.x();
            actualTile.centerY = targetHeight_->value() * 0.5 +
                recordedActual.y() - bodyCenterFromAnchorDegrees_.y();
            static_cast<void>(coverage_->addCaptured(actualTile, recordedImage, false));
            updateCoveredTiles(actualTile);
            previousRegistrationImage_ = recordedImage;
            lastActualSensorOffsetDegrees_ = recordedActual;
            ++nextTile_;
            approachingTile_ = false;
            tryAnchorFromCurrentFrame();
            const auto missing = std::count(coveredTiles_.begin(),
                                            coveredTiles_.end(), false);
            Logger::instance().write(LogLevel::Info, "mosaic.capture",
                QStringLiteral("capture=%1 candidate=%2 actual=%3,%4 missing=%5")
                    .arg(displayIndex).arg(currentTileIndex_)
                    .arg(recordedActual.x(), 0, 'f', 7)
                    .arg(recordedActual.y(), 0, 'f', 7).arg(missing).toStdString());
            status_->setText(tr("第 %1 块完成；实际位置已写入覆盖图，相关 %2，剩余缺口 %3。")
                                 .arg(displayIndex)
                                 .arg(pendingRegistrationScore_, 0, 'f', 3)
                                 .arg(missing));
            QTimer::singleShot(0, this, [this] { runNextTile(); });
        });
}

void MosaicCapturePanel::useCurrentFrameAsReference()
{
    if (!hooks_.previewSnapshot || !hooks_.currentObjectGeometry) {
        status_->setText(tr("当前没有可用的预览或圆面轮廓。"));
        return;
    }
    const auto image = hooks_.previewSnapshot();
    const auto geometry = hooks_.currentObjectGeometry();
    if (image.isNull() || !geometry || !geometry->detected ||
        geometry->diameterPixels < 32.0) {
        status_->setText(tr("尚未识别到可用的日/月面参考图。"));
        return;
    }
    if (geometry->clipped) {
        status_->setText(tr("参考底图需要完整圆面；当前为局部日/月面。仍可直接登记手动拼片。"));
        return;
    }
    const double radius = geometry->diameterPixels * 0.5;
    const QRectF source(geometry->centerPixels.x() - radius,
                        geometry->centerPixels.y() - radius,
                        geometry->diameterPixels, geometry->diameterPixels);
    coverage_->setReferenceImage(image, source);
    status_->setText(tr("已把当前完整圆面设为半透明参考底图；后续可逐片登记并直观看到漏区。"));
}

void MosaicCapturePanel::recordManualTile()
{
    if (running_) {
        status_->setText(tr("自动马赛克运行中不能同时登记手动拼片。"));
        return;
    }
    if (!hooks_.previewSnapshot) return;
    const auto image = hooks_.previewSnapshot();
    if (image.isNull()) {
        status_->setText(tr("当前没有可登记的预览画面。"));
        return;
    }

    double registrationScore = 1.0;
    if (manualPreviousImage_.isNull()) {
        manualSensorOffsetDegrees_ = {};
        manualCenterProvisional_ = true;
        if (hooks_.currentObjectGeometry) {
            const auto geometry = hooks_.currentObjectGeometry();
            if (geometry && geometry->detected && !geometry->frameSize.isEmpty() &&
                (!geometry->clipped || geometry->limbFitReliable)) {
                // Mosaic coordinates describe the camera centre relative to
                // the body centre, hence the opposite sign to the detected
                // body-centre displacement in the sensor.
                manualSensorOffsetDegrees_ = {
                    (geometry->frameSize.width() * 0.5 -
                     geometry->centerPixels.x()) * fieldWidth_->value() /
                        geometry->frameSize.width(),
                    (geometry->frameSize.height() * 0.5 -
                     geometry->centerPixels.y()) * fieldHeight_->value() /
                        geometry->frameSize.height(),
                };
                manualCenterProvisional_ = false;
            }
        }
        if (manualCenterProvisional_) {
            const QPointF inside = illuminatedInteriorDirection(image);
            if (!inside.isNull()) {
                manualSensorOffsetDegrees_ = QPointF(
                    -inside.x() * (targetWidth_->value() * 0.5 -
                        std::min(fieldWidth_->value(), targetWidth_->value()) * 0.25),
                    -inside.y() * (targetHeight_->value() * 0.5 -
                        std::min(fieldHeight_->value(), targetHeight_->value()) * 0.25));
            }
        }
    } else {
        const auto registration = registerMosaicTranslation(
            manualPreviousImage_, image);
        registrationScore = registration.score;
        if (!registration.valid) {
            status_->setText(
                tr("手动拼片与上一片没有足够的重叠特征（相关 %1），未登记；请退回一些再试。")
                    .arg(registration.score, 0, 'f', 3));
            return;
        }
        manualSensorOffsetDegrees_ += QPointF(
            registration.cameraCenterDisplacementPixels.x() *
                fieldWidth_->value() / std::max(1, image.width()),
            registration.cameraCenterDisplacementPixels.y() *
                fieldHeight_->value() / std::max(1, image.height()));
    }

    if (manualCenterProvisional_ && manualTileCount_ > 0 &&
        hooks_.currentObjectGeometry) {
        if (hooks_.refineObjectGeometry) hooks_.refineObjectGeometry();
        const auto geometry = hooks_.currentObjectGeometry();
        if (geometry && geometry->detected && !geometry->frameSize.isEmpty() &&
            (!geometry->clipped || geometry->limbFitReliable)) {
            const QPointF measuredOffset(
                (geometry->frameSize.width() * 0.5 -
                 geometry->centerPixels.x()) * fieldWidth_->value() /
                    geometry->frameSize.width(),
                (geometry->frameSize.height() * 0.5 -
                 geometry->centerPixels.y()) * fieldHeight_->value() /
                    geometry->frameSize.height());
            const QPointF correction = measuredOffset - manualSensorOffsetDegrees_;
            manualSensorOffsetDegrees_ = measuredOffset;
            coverage_->shiftCaptured(correction.x(), correction.y());
            manualCenterProvisional_ = false;
            adoptVerifiedFieldOfView();
        }
    }

    MosaicTile tile;
    tile.row = 0;
    tile.column = static_cast<std::uint32_t>(manualTileCount_);
    tile.centerX = targetWidth_->value() * 0.5 + manualSensorOffsetDegrees_.x();
    tile.centerY = targetHeight_->value() * 0.5 + manualSensorOffsetDegrees_.y();
    static_cast<void>(coverage_->addCaptured(tile, image, false));
    manualPreviousImage_ = image;
    ++manualTileCount_;
    status_->setText(
        tr("已登记手动拼片 %1：位置 X %2° / Y %3°，相邻相关 %4。%5")
            .arg(manualTileCount_)
            .arg(manualSensorOffsetDegrees_.x(), 0, 'f', 4)
            .arg(manualSensorOffsetDegrees_.y(), 0, 'f', 4)
            .arg(registrationScore, 0, 'f', 3)
            .arg(manualCenterProvisional_
                ? tr("圆心暂未定位；已按相邻纹理累积位移，取得可靠月心后会整体贴回背景圆。")
                : tr("覆盖图中的空白即待补区域。")));
}

bool MosaicCapturePanel::fastAxisMotionEnabled() const { return fastAxisMotion_->isChecked(); }

void MosaicCapturePanel::finishRun(const QString& message, bool error)
{
    const bool wasRunning = running_;
    const bool shouldRestore = !error && restoreCenter_->isChecked();
    approachingTile_ = false;
    running_ = false;
    if (wasRunning && hooks_.stopMotion) hooks_.stopMotion();
    paused_ = false;
    runButton_->setEnabled(true);
    pauseButton_->setEnabled(false);
    stopButton_->setEnabled(false);
    pauseButton_->setText(tr("暂停"));
    coverage_->setCurrentIndex(-1);
    status_->setText(message);
    status_->setStyleSheet(error ? QStringLiteral("color:#ff7070;") : QString{});
    if (shouldRestore && hooks_.restoreCenter) hooks_.restoreCenter();
}

} // namespace planetcapture::ui
