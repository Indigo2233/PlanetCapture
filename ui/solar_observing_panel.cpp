#include "solar_observing_panel.hpp"

#include "collapsible_section.hpp"
#include "multi_handle_slider.hpp"
#include "solar_color_panel.hpp"

#include "planetcapture/core/logging.hpp"

#include <QCheckBox>
#include <QAbstractItemView>
#include <QColor>
#include <QComboBox>
#include <QDateTime>
#include <QDateTimeEdit>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QLabel>
#include <QLineF>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPainter>
#include <QPen>
#include <QPixmap>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTimer>
#include <QUrlQuery>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>

namespace planetcapture::ui {
namespace {

constexpr int kCalibrationCanvasSize = 224;
constexpr double kCalibrationSolarMargin = 1.12;

struct ReferenceSolarGeometry {
    QPointF center;
    double radius{};
    double limbScore{};
    bool detected{};
};

ReferenceSolarGeometry detectReferenceSolarGeometry(
    const QImage& source, const QPointF& expectedCenter, double expectedRadius)
{
    if (source.isNull()) return {};
    const auto gray = source.convertToFormat(QImage::Format_Grayscale8).scaled(
        288, 288, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    if (gray.width() < 48 || gray.height() < 48) return {};
    const double scaleX = gray.width() / static_cast<double>(source.width());
    const double scaleY = gray.height() / static_cast<double>(source.height());
    QPointF expected(expectedCenter.x() * scaleX, expectedCenter.y() * scaleY);
    if (!std::isfinite(expected.x()) || !std::isfinite(expected.y()) ||
        !gray.rect().contains(expected.toPoint())) {
        expected = QPointF(gray.width() * 0.5, gray.height() * 0.5);
    }
    double expectedSmallRadius = expectedRadius * (scaleX + scaleY) * 0.5;
    if (!std::isfinite(expectedSmallRadius) || expectedSmallRadius < 10.0) {
        expectedSmallRadius = std::min(gray.width(), gray.height()) * 0.39;
    }
    expectedSmallRadius = std::clamp(
        expectedSmallRadius, 10.0, std::min(gray.width(), gray.height()) * 0.49);

    const auto sample = [&gray](double x, double y) -> double {
        const int ix = static_cast<int>(std::lround(x));
        const int iy = static_cast<int>(std::lround(y));
        if (ix < 0 || iy < 0 || ix >= gray.width() || iy >= gray.height()) {
            return std::numeric_limits<double>::quiet_NaN();
        }
        return gray.constScanLine(iy)[ix];
    };
    const auto limbScore = [&](const QPointF& center, double radius) {
        double sum = 0.0;
        int samples = 0;
        constexpr int angularSamples = 96;
        const double offset = std::clamp(radius * 0.025, 1.5, 4.0);
        for (int index = 0; index < angularSamples; ++index) {
            const double angle = 2.0 * std::numbers::pi * index / angularSamples;
            const double cosine = std::cos(angle);
            const double sine = std::sin(angle);
            const double inside = sample(center.x() + (radius - offset) * cosine,
                                         center.y() + (radius - offset) * sine);
            const double outside = sample(center.x() + (radius + offset) * cosine,
                                          center.y() + (radius + offset) * sine);
            if (!std::isfinite(inside) || !std::isfinite(outside)) continue;
            sum += std::abs(inside - outside);
            ++samples;
        }
        if (samples < angularSamples * 3 / 4) return -1.0;
        const double radiusPenalty = 1.0 + 0.22 *
            std::abs(radius - expectedSmallRadius) / expectedSmallRadius;
        return (sum / samples) / radiusPenalty;
    };

    QPointF bestCenter = expected;
    double bestRadius = expectedSmallRadius;
    double bestScore = -1.0;
    const double searchExtent = std::clamp(
        expectedSmallRadius * 0.28, 10.0,
        std::min(gray.width(), gray.height()) * 0.17);
    for (double y = expected.y() - searchExtent;
         y <= expected.y() + searchExtent; y += 3.0) {
        for (double x = expected.x() - searchExtent;
             x <= expected.x() + searchExtent; x += 3.0) {
            for (double radius = expectedSmallRadius * 0.72;
                 radius <= expectedSmallRadius * 1.28; radius += 2.5) {
                const double score = limbScore(QPointF(x, y), radius);
                if (score > bestScore) {
                    bestScore = score;
                    bestCenter = QPointF(x, y);
                    bestRadius = radius;
                }
            }
        }
    }
    const QPointF coarseCenter = bestCenter;
    const double coarseRadius = bestRadius;
    for (double y = coarseCenter.y() - 3.0; y <= coarseCenter.y() + 3.0; y += 1.0) {
        for (double x = coarseCenter.x() - 3.0; x <= coarseCenter.x() + 3.0; x += 1.0) {
            for (double radius = coarseRadius - 3.0;
                 radius <= coarseRadius + 3.0; radius += 1.0) {
                const double score = limbScore(QPointF(x, y), radius);
                if (score > bestScore) {
                    bestScore = score;
                    bestCenter = QPointF(x, y);
                    bestRadius = radius;
                }
            }
        }
    }
    const double radiusScale = 2.0 / (scaleX + scaleY);
    return {
        QPointF(bestCenter.x() / scaleX, bestCenter.y() / scaleY),
        bestRadius * radiusScale,
        bestScore,
        bestScore >= 2.0,
    };
}

double normalizeDegrees(double value)
{
    value = std::fmod(value, 360.0);
    return value < 0.0 ? value + 360.0 : value;
}

double signedDegrees(double value)
{
    value = normalizeDegrees(value);
    return value > 180.0 ? value - 360.0 : value;
}

double midtonesTransfer(double midtones, double value)
{
    value = std::clamp(value, 0.0, 1.0);
    midtones = std::clamp(midtones, 0.0001, 0.9999);
    if (value <= 0.0 || value >= 1.0) return value;
    const double denominator = ((2.0 * midtones - 1.0) * value) - midtones;
    if (std::abs(denominator) < 1.0e-12) return value;
    return std::clamp(((midtones - 1.0) * value) / denominator, 0.0, 1.0);
}

QImage stretchedReference(const QImage& source, double shadows,
                          double midtones, double highlights)
{
    if (source.isNull()) return {};
    const auto input = source.convertToFormat(QImage::Format_ARGB32);
    QImage output(input.size(), QImage::Format_ARGB32);
    std::array<int, 256> lookup{};
    for (int value = 0; value < 256; ++value) {
        const double clipped = std::clamp(
            (value / 255.0 - shadows) / std::max(0.001, highlights - shadows),
            0.0, 1.0);
        lookup[static_cast<std::size_t>(value)] = static_cast<int>(std::lround(
            midtonesTransfer(midtones, clipped) * 255.0));
    }
    for (int y = 0; y < input.height(); ++y) {
        const auto* sourceLine = reinterpret_cast<const QRgb*>(input.constScanLine(y));
        auto* outputLine = reinterpret_cast<QRgb*>(output.scanLine(y));
        for (int x = 0; x < input.width(); ++x) {
            const auto pixel = sourceLine[x];
            outputLine[x] = qRgba(
                lookup[static_cast<std::size_t>(qRed(pixel))],
                lookup[static_cast<std::size_t>(qGreen(pixel))],
                lookup[static_cast<std::size_t>(qBlue(pixel))], qAlpha(pixel));
        }
    }
    return output;
}

QNetworkRequest serviceRequest(const QUrl& url)
{
    QNetworkRequest request(url);
    request.setTransferTimeout(20'000);
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("PlanetCapture solar-observing/0.4"));
    return request;
}

QString firstText(const QJsonObject& object, const QStringList& keys)
{
    for (const auto& key : keys) {
        const auto value = object.value(key);
        if (value.isString() && !value.toString().trimmed().isEmpty()) {
            return value.toString().trimmed();
        }
        if (value.isDouble()) {
            return QString::number(value.toDouble());
        }
    }
    return {};
}

} // namespace

SolarObservingPanel::SolarObservingPanel(PreviewWidget* preview, QWidget* parent)
    : QWidget(parent), preview_(preview), network_(new QNetworkAccessManager(this))
{
    setObjectName(QStringLiteral("solarObservingPanel"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 8, 8, 8);
    layout->setSpacing(8);
    colorPanel_ = new SolarColorPanel(this);
    colorPanel_->setHandler([this](bool enabled,const SolarColorLut& colors){preview_->setSolarColorization(enabled,colors);});
    layout->addWidget(colorPanel_);

    auto* safety = new QLabel(
        tr("太阳观测安全：必须在望远镜物镜端使用合格太阳滤镜。网络图像与软件标注不能代替目视防护。"),
        this);
    safety->setObjectName(QStringLiteral("solarSafetyNotice"));
    safety->setWordWrap(true);
    safety->setStyleSheet(QStringLiteral(
        "QLabel { color:#ffcf7a; background:#392609; border:1px solid #7c5618; "
        "padding:6px; border-radius:3px; }"));
    layout->addWidget(safety);

    auto* overlayGroup = new QGroupBox(tr("日面坐标与标记"), this);
    overlayGroup->setObjectName(QStringLiteral("solarOverlayPanel"));
    auto* overlayLayout = new QVBoxLayout(overlayGroup);
    overlayEnabled_ = new QCheckBox(tr("在主预览中启用太阳信息层"), overlayGroup);
    overlayEnabled_->setObjectName(QStringLiteral("solarOverlayEnabled"));
    overlayEnabled_->setChecked(true);
    gridEnabled_ = new QCheckBox(tr("Stonyhurst 经纬网格"), overlayGroup);
    gridEnabled_->setObjectName(QStringLiteral("solarGridEnabled"));
    gridEnabled_->setChecked(true);
    axisEnabled_ = new QCheckBox(tr("太阳自转轴与南北方向"), overlayGroup);
    axisEnabled_->setObjectName(QStringLiteral("solarAxisEnabled"));
    axisEnabled_->setChecked(true);
    coordinateLabelsEnabled_ = new QCheckBox(tr("经纬度标签"), overlayGroup);
    coordinateLabelsEnabled_->setChecked(true);
    regionsEnabled_ = new QCheckBox(tr("NOAA 活动区"), overlayGroup);
    regionsEnabled_->setObjectName(QStringLiteral("solarRegionsEnabled"));
    regionsEnabled_->setChecked(true);
    flaresEnabled_ = new QCheckBox(tr("耀斑位置与等级"), overlayGroup);
    flaresEnabled_->setObjectName(QStringLiteral("solarFlaresEnabled"));
    flaresEnabled_->setChecked(true);
    flaresEnabled_->setToolTip(
        tr("仅控制 NOAA/SUVI 已确认并返回坐标的耀斑标记"));
    realtimeBrightRegionEnabled_ = new QCheckBox(
        tr("GOES 超阈值亮区（画面推测位置）"), overlayGroup);
    realtimeBrightRegionEnabled_->setObjectName(
        QStringLiteral("solarRealtimeBrightRegionEnabled"));
    realtimeBrightRegionEnabled_->setChecked(true);
    realtimeBrightRegionEnabled_->setToolTip(
        tr("GOES 软 X 射线超过阈值、但官方位置尚未发布时，从当前日面寻找最显著亮区；标签会明确注明为画面推测位置。"));
    prominencesEnabled_ = new QCheckBox(tr("日珥候选标记"), overlayGroup);
    prominencesEnabled_->setObjectName(QStringLiteral("solarProminencesEnabled"));
    prominencesEnabled_->setChecked(true);
    prominenceEruptionsEnabled_ = new QCheckBox(
        tr("日珥爆发标记"), overlayGroup);
    prominenceEruptionsEnabled_->setObjectName(
        QStringLiteral("solarProminenceEruptionsEnabled"));
    prominenceEruptionsEnabled_->setChecked(true);
    auto* flags = new QWidget(overlayGroup);
    auto* flagsLayout = new QHBoxLayout(flags);
    flagsLayout->setContentsMargins(0, 0, 0, 0);
    flagsLayout->addWidget(gridEnabled_);
    flagsLayout->addWidget(axisEnabled_);
    flagsLayout->addWidget(coordinateLabelsEnabled_);
    flagsLayout->addStretch();
    auto* activityFlags = new QWidget(overlayGroup);
    auto* activityFlagsLayout = new QHBoxLayout(activityFlags);
    activityFlagsLayout->setContentsMargins(0, 0, 0, 0);
    activityFlagsLayout->addWidget(regionsEnabled_);
    activityFlagsLayout->addWidget(flaresEnabled_);
    activityFlagsLayout->addStretch();
    auto* realtimeFlags = new QWidget(overlayGroup);
    auto* realtimeFlagsLayout = new QHBoxLayout(realtimeFlags);
    realtimeFlagsLayout->setContentsMargins(0, 0, 0, 0);
    realtimeFlagsLayout->addWidget(realtimeBrightRegionEnabled_);
    realtimeFlagsLayout->addWidget(prominencesEnabled_);
    realtimeFlagsLayout->addWidget(prominenceEruptionsEnabled_);
    realtimeFlagsLayout->addStretch();
    auto* realtimeDetectionForm = new QFormLayout;
    realtimeFlareThreshold_ = new QComboBox(overlayGroup);
    realtimeFlareThreshold_->setObjectName(QStringLiteral("solarRealtimeFlareThreshold"));
    realtimeFlareThreshold_->addItem(QStringLiteral("A1.0"), 1.0e-8);
    realtimeFlareThreshold_->addItem(QStringLiteral("B1.0"), 1.0e-7);
    realtimeFlareThreshold_->addItem(QStringLiteral("C1.0"), 1.0e-6);
    realtimeFlareThreshold_->addItem(QStringLiteral("M1.0"), 1.0e-5);
    realtimeFlareThreshold_->addItem(QStringLiteral("X1.0"), 1.0e-4);
    realtimeFlareThreshold_->setCurrentIndex(2);
    realtimeBrightSigma_ = new QDoubleSpinBox(overlayGroup);
    realtimeBrightSigma_->setObjectName(QStringLiteral("solarRealtimeBrightSigma"));
    realtimeBrightSigma_->setRange(1.0, 10.0);
    realtimeBrightSigma_->setDecimals(1);
    realtimeBrightSigma_->setValue(3.0);
    realtimeBrightSigma_->setSuffix(QStringLiteral(" σ"));
    prominenceSigma_ = new QDoubleSpinBox(overlayGroup);
    prominenceSigma_->setObjectName(QStringLiteral("solarProminenceSigma"));
    prominenceSigma_->setRange(1.5, 12.0);
    prominenceSigma_->setDecimals(1);
    prominenceSigma_->setValue(3.5);
    prominenceSigma_->setSuffix(QStringLiteral(" σ"));
    prominenceEruptionGrowth_ = new QSpinBox(overlayGroup);
    prominenceEruptionGrowth_->setObjectName(
        QStringLiteral("solarProminenceEruptionGrowth"));
    prominenceEruptionGrowth_->setRange(10, 300);
    prominenceEruptionGrowth_->setValue(35);
    prominenceEruptionGrowth_->setSuffix(QStringLiteral("%"));
    realtimeDetectionForm->addRow(tr("GOES 触发阈值"), realtimeFlareThreshold_);
    realtimeDetectionForm->addRow(tr("日面亮区显著度"), realtimeBrightSigma_);
    realtimeDetectionForm->addRow(tr("日珥检测显著度"), prominenceSigma_);
    realtimeDetectionForm->addRow(tr("爆发相对基线增长"), prominenceEruptionGrowth_);
    overlayLayout->addWidget(overlayEnabled_);
    overlayLayout->addWidget(flags);
    overlayLayout->addWidget(activityFlags);
    overlayLayout->addWidget(realtimeFlags);
    overlayLayout->addLayout(realtimeDetectionForm);

    auto* ephemerisForm = new QFormLayout;
    northAngle_ = new QDoubleSpinBox(overlayGroup);
    northAngle_->setObjectName(QStringLiteral("solarNorthAngle"));
    northAngle_->setRange(-180.0, 180.0);
    northAngle_->setDecimals(2);
    northAngle_->setSuffix(tr("° 顺时针"));
    northAngle_->setToolTip(tr("太阳北方向相对于画面正上方的顺时针角度"));
    mirrorEast_ = new QCheckBox(tr("本地图像左右镜像"), overlayGroup);
    mirrorEast_->setObjectName(QStringLiteral("solarMirrorEast"));
    b0Control_ = new QDoubleSpinBox(overlayGroup);
    b0Control_->setObjectName(QStringLiteral("solarB0"));
    b0Control_->setRange(-8.0, 8.0);
    b0Control_->setDecimals(3);
    b0Control_->setSuffix(QStringLiteral("°"));
    l0Control_ = new QDoubleSpinBox(overlayGroup);
    l0Control_->setObjectName(QStringLiteral("solarL0"));
    l0Control_->setRange(0.0, 360.0);
    l0Control_->setDecimals(3);
    l0Control_->setSuffix(QStringLiteral("°"));
    ephemerisStatus_ = new QLabel(overlayGroup);
    ephemerisStatus_->setObjectName(QStringLiteral("solarEphemerisStatus"));
    ephemerisStatus_->setWordWrap(true);
    ephemerisForm->addRow(tr("北向角"), northAngle_);
    ephemerisForm->addRow(QString(), mirrorEast_);
    ephemerisForm->addRow(tr("B0 观测者纬度"), b0Control_);
    ephemerisForm->addRow(tr("L0 中央经线"), l0Control_);
    ephemerisForm->addRow(ephemerisStatus_);
    overlayLayout->addLayout(ephemerisForm);
    layout->addWidget(new CollapsibleSection(
        tr("日面坐标、活动标记与实时检测"), overlayGroup,
        QStringLiteral("solarOverlaySection"),
        QStringLiteral("solar/sections/overlayExpanded"), true, this));

    auto* referenceGroup = new QGroupBox(tr("官方多波段参考图与北向配准"), this);
    referenceGroup->setObjectName(QStringLiteral("solarReferencePanel"));
    auto* referenceLayout = new QVBoxLayout(referenceGroup);
    auto* referenceForm = new QFormLayout;
    referenceSource_ = new QComboBox(referenceGroup);
    referenceSource_->setObjectName(QStringLiteral("solarReferenceSource"));
    const auto addSource = [this](const QString& name, int sourceId, bool fullDisk = true) {
        referenceSource_->addItem(name, sourceId);
        referenceSource_->setItemData(referenceSource_->count() - 1, fullDisk,
                                      Qt::UserRole + 1);
    };
    addSource(tr("GONG Hα 6563 Å（北向配准推荐）"), 94);
    addSource(tr("SDO AIA 94 Å"), 8);
    addSource(tr("SDO AIA 131 Å"), 9);
    addSource(tr("SDO AIA 171 Å"), 10);
    addSource(tr("SDO AIA 193 Å"), 11);
    addSource(tr("SDO AIA 211 Å"), 12);
    addSource(tr("SDO AIA 304 Å"), 13);
    addSource(tr("SDO AIA 335 Å"), 14);
    addSource(tr("SDO HMI 连续谱"), 18);
    addSource(tr("SDO HMI 磁图"), 19);
    addSource(tr("SOHO EIT 195 Å"), 1);
    addSource(tr("SOHO EIT 304 Å"), 3);
    addSource(tr("SOHO LASCO C2（日冕仪对照）"), 4, false);
    addSource(tr("SOHO LASCO C3（日冕仪对照）"), 5, false);
    addSource(tr("GOES SUVI 94 Å"), 2000);
    addSource(tr("GOES SUVI 131 Å"), 2001);
    addSource(tr("GOES SUVI 171 Å"), 2002);
    addSource(tr("GOES SUVI 195 Å"), 2003);
    addSource(tr("GOES SUVI 284 Å"), 2004);
    addSource(tr("GOES SUVI 304 Å"), 2005);
    referenceTime_ = new QDateTimeEdit(QDateTime::currentDateTimeUtc(), referenceGroup);
    referenceTime_->setObjectName(QStringLiteral("solarReferenceTime"));
    referenceTime_->setDisplayFormat(QStringLiteral("yyyy-MM-dd HH:mm:ss 'UTC'"));
    referenceTime_->setTimeZone(QTimeZone::UTC);
    referenceTime_->setCalendarPopup(true);
    observationTimeStatus_ = new QLabel(referenceGroup);
    observationTimeStatus_->setObjectName(QStringLiteral("solarObservationTimeStatus"));
    observationTimeStatus_->setWordWrap(true);
    fetchReferenceButton_ = new QPushButton(tr("获取最接近时刻的图像"), referenceGroup);
    fetchReferenceButton_->setObjectName(QStringLiteral("fetchSolarReference"));
    referenceForm->addRow(tr("数据源"), referenceSource_);
    referenceForm->addRow(tr("观测时刻"), referenceTime_);
    referenceForm->addRow(tr("画面时间依据"), observationTimeStatus_);
    referenceForm->addRow(fetchReferenceButton_);
    referenceLayout->addLayout(referenceForm);
    referencePreview_ = new QLabel(tr("尚未获取参考图"), referenceGroup);
    referencePreview_->setObjectName(QStringLiteral("solarReferencePreview"));
    referencePreview_->setAlignment(Qt::AlignCenter);
    referencePreview_->setMinimumSize(240, 180);
    referencePreview_->setStyleSheet(QStringLiteral(
        "QLabel { background:#070b10; border:1px solid #26394b; color:#6f8091; }"));
    referenceLayout->addWidget(referencePreview_);
    referenceStatus_ = new QLabel(
        tr("数据来自 Helioviewer 官方 API；叠加保留完整画幅和日面外结构。全日面或具有足够活动区/日珥特征的局部日面都可用于北向配准。"),
        referenceGroup);
    referenceStatus_->setObjectName(QStringLiteral("solarReferenceStatus"));
    referenceStatus_->setWordWrap(true);
    referenceLayout->addWidget(referenceStatus_);
    auto* overlayReferenceRow = new QWidget(referenceGroup);
    auto* overlayReferenceLayout = new QHBoxLayout(overlayReferenceRow);
    overlayReferenceLayout->setContentsMargins(0, 0, 0, 0);
    referenceOverlayEnabled_ = new QCheckBox(tr("叠加到主预览"), overlayReferenceRow);
    referenceOverlayEnabled_->setObjectName(QStringLiteral("solarReferenceOverlay"));
    calibrationMatchesEnabled_ = new QCheckBox(tr("显示特征匹配点"), overlayReferenceRow);
    calibrationMatchesEnabled_->setObjectName(
        QStringLiteral("solarCalibrationMatchesEnabled"));
    calibrationMatchesEnabled_->setChecked(true);
    referenceOpacity_ = new QSpinBox(overlayReferenceRow);
    referenceOpacity_->setRange(0, 100);
    referenceOpacity_->setValue(35);
    referenceOpacity_->setSuffix(QStringLiteral("%"));
    estimateNorthButton_ = new QPushButton(tr("与当前画面配准并估算北向"), overlayReferenceRow);
    estimateNorthButton_->setObjectName(QStringLiteral("estimateSolarNorth"));
    overlayReferenceLayout->addWidget(referenceOverlayEnabled_);
    overlayReferenceLayout->addWidget(referenceOpacity_);
    overlayReferenceLayout->addWidget(calibrationMatchesEnabled_);
    overlayReferenceLayout->addStretch();
    overlayReferenceLayout->addWidget(estimateNorthButton_);
    referenceLayout->addWidget(overlayReferenceRow);
    auto* referenceStretchRow = new QWidget(referenceGroup);
    auto* referenceStretchLayout = new QHBoxLayout(referenceStretchRow);
    referenceStretchLayout->setContentsMargins(0, 0, 0, 0);
    referenceStretchLayout->addWidget(new QLabel(tr("亮度"), referenceStretchRow));
    referenceStretch_ = new MultiHandleSlider(referenceStretchRow);
    referenceStretch_->setObjectName(QStringLiteral("solarReferenceLinkedStretch"));
    referenceStretchLayout->addWidget(referenceStretch_, 1);
    auto* zoomReferenceStretch = new QPushButton(tr("放大范围"), referenceStretchRow);
    zoomReferenceStretch->setObjectName(QStringLiteral("zoomSolarReferenceStretch"));
    auto* resetReferenceStretchRange = new QPushButton(tr("重置范围"), referenceStretchRow);
    resetReferenceStretchRange->setObjectName(
        QStringLiteral("resetSolarReferenceStretchRange"));
    auto* resetReferenceStretch = new QPushButton(tr("线性"), referenceStretchRow);
    resetReferenceStretch->setObjectName(QStringLiteral("resetSolarReferenceStretch"));
    referenceStretchLayout->addWidget(zoomReferenceStretch);
    referenceStretchLayout->addWidget(resetReferenceStretchRange);
    referenceStretchLayout->addWidget(resetReferenceStretch);
    referenceLayout->addWidget(referenceStretchRow);
    orientationStatus_ = new QLabel(
        tr("先匹配谱斑、暗丝/黑子与日珥锚点，再用全日面结构相关精修；绿色圆为本地图特征，紫色叉为参考图映射位置。"),
        referenceGroup);
    orientationStatus_->setObjectName(QStringLiteral("solarOrientationStatus"));
    orientationStatus_->setWordWrap(true);
    referenceLayout->addWidget(orientationStatus_);
    layout->addWidget(new CollapsibleSection(
        tr("官方多波段参考图与北向配准"), referenceGroup,
        QStringLiteral("solarReferenceSection"),
        QStringLiteral("solar/sections/referenceExpanded"), true, this));

    auto* activityGroup = new QGroupBox(tr("空间天气、耀斑与活动区"), this);
    activityGroup->setObjectName(QStringLiteral("solarActivityPanel"));
    auto* activityLayout = new QVBoxLayout(activityGroup);
    refreshActivityButton_ = new QPushButton(
        tr("刷新 NOAA GOES X 射线 / SUVI 定位 / 活动区"), activityGroup);
    refreshActivityButton_->setObjectName(QStringLiteral("refreshSolarActivity"));
    flareStatus_ = new QLabel(tr("耀斑：尚未获取"), activityGroup);
    flareStatus_->setObjectName(QStringLiteral("solarFlareStatus"));
    goesRealtimeStatus_ = new QLabel(tr("GOES 实时软 X 射线：尚未获取"), activityGroup);
    goesRealtimeStatus_->setObjectName(QStringLiteral("solarGoesRealtimeStatus"));
    goesRealtimeStatus_->setWordWrap(true);
    activityStatus_ = new QLabel(tr("活动区：尚未获取"), activityGroup);
    activityStatus_->setObjectName(QStringLiteral("solarActivityStatus"));
    activityStatus_->setWordWrap(true);
    featureTable_ = new QTableWidget(0, 4, activityGroup);
    featureTable_->setObjectName(QStringLiteral("solarFeatureTable"));
    featureTable_->setHorizontalHeaderLabels(
        {tr("类型/编号"), tr("纬度"), tr("中央经距"), tr("信息")});
    featureTable_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    featureTable_->horizontalHeader()->setStretchLastSection(true);
    featureTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    featureTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    featureTable_->setMaximumHeight(190);
    activityLayout->addWidget(refreshActivityButton_);
    activityLayout->addWidget(flareStatus_);
    activityLayout->addWidget(goesRealtimeStatus_);
    activityLayout->addWidget(activityStatus_);
    activityLayout->addWidget(featureTable_);
    layout->addWidget(new CollapsibleSection(
        tr("空间天气、耀斑与活动区"), activityGroup,
        QStringLiteral("solarActivitySection"),
        QStringLiteral("solar/sections/activityExpanded"), true, this));
    layout->addStretch();

    const auto overlayChanged = [this] { applyOverlay(); };
    for (auto* checkbox : {overlayEnabled_, gridEnabled_, axisEnabled_,
                           coordinateLabelsEnabled_, regionsEnabled_, flaresEnabled_,
                           realtimeBrightRegionEnabled_, prominencesEnabled_,
                           prominenceEruptionsEnabled_,
                           referenceOverlayEnabled_, calibrationMatchesEnabled_, mirrorEast_}) {
        connect(checkbox, &QCheckBox::toggled, this,
                [overlayChanged](bool) { overlayChanged(); });
    }
    connect(northAngle_, &QDoubleSpinBox::valueChanged, this,
            [overlayChanged](double) { overlayChanged(); });
    connect(b0Control_, &QDoubleSpinBox::valueChanged, this,
            [overlayChanged](double) { overlayChanged(); });
    connect(l0Control_, &QDoubleSpinBox::valueChanged, this,
            [overlayChanged](double) { overlayChanged(); });
    connect(referenceOpacity_, &QSpinBox::valueChanged, this,
             [overlayChanged](int) { overlayChanged(); });
    referenceStretch_->setChangeHandler(
        [overlayChanged](double, double, double) { overlayChanged(); });
    connect(zoomReferenceStretch, &QPushButton::clicked, this,
            [this] { referenceStretch_->zoomToHandles(); });
    connect(resetReferenceStretchRange, &QPushButton::clicked, this,
            [this] { referenceStretch_->resetVisibleRange(); });
    connect(resetReferenceStretch, &QPushButton::clicked, this, [this] {
        referenceStretch_->resetVisibleRange();
        referenceStretch_->setValues(0.0, 0.5, 1.0);
    });
    connect(realtimeFlareThreshold_, &QComboBox::currentIndexChanged, this,
            [overlayChanged](int) { overlayChanged(); });
    connect(realtimeBrightSigma_, &QDoubleSpinBox::valueChanged, this,
            [overlayChanged](double) { overlayChanged(); });
    connect(prominenceSigma_, &QDoubleSpinBox::valueChanged, this,
            [overlayChanged](double) { overlayChanged(); });
    connect(prominenceEruptionGrowth_, &QSpinBox::valueChanged, this,
            [overlayChanged](int) { overlayChanged(); });
    connect(fetchReferenceButton_, &QPushButton::clicked,
            this, [this] { fetchReferenceImage(); });
    connect(refreshActivityButton_, &QPushButton::clicked,
            this, [this] { fetchSpaceWeather(); });
    connect(estimateNorthButton_, &QPushButton::clicked,
            this, [this] { estimateSolarNorth(); });
    connect(referenceTime_, &QDateTimeEdit::dateTimeChanged,
            this, [this](const QDateTime&) { updateEphemeris(); });

    QSettings settings;
    northAngle_->setValue(settings.value(
        QStringLiteral("solar/northClockwiseDegrees"), 0.0).toDouble());
    mirrorEast_->setChecked(settings.value(
        QStringLiteral("solar/mirrorEast"), false).toBool());
    regionsEnabled_->setChecked(settings.value(
        QStringLiteral("solar/showActiveRegions"), true).toBool());
    flaresEnabled_->setChecked(settings.value(
        QStringLiteral("solar/showConfirmedFlares"), true).toBool());
    realtimeBrightRegionEnabled_->setChecked(settings.value(
        QStringLiteral("solar/showRealtimeBrightRegion"), true).toBool());
    prominencesEnabled_->setChecked(settings.value(
        QStringLiteral("solar/showProminences"), true).toBool());
    prominenceEruptionsEnabled_->setChecked(settings.value(
        QStringLiteral("solar/showProminenceEruptions"), true).toBool());
    realtimeFlareThreshold_->setCurrentIndex(std::clamp(settings.value(
        QStringLiteral("solar/realtimeFlareThresholdIndex"), 2).toInt(), 0, 4));
    realtimeBrightSigma_->setValue(settings.value(
        QStringLiteral("solar/realtimeBrightSigma"), 3.0).toDouble());
    prominenceSigma_->setValue(settings.value(
        QStringLiteral("solar/prominenceSigma"), 3.5).toDouble());
    prominenceEruptionGrowth_->setValue(settings.value(
        QStringLiteral("solar/prominenceEruptionGrowthPercent"), 35).toInt());
    referenceStretch_->setValues(
        settings.value(QStringLiteral("solar/referenceStretchShadows"), 0.0).toDouble(),
        settings.value(QStringLiteral("solar/referenceStretchMidtones"), 0.5).toDouble(),
        settings.value(QStringLiteral("solar/referenceStretchHighlights"), 1.0).toDouble(),
        false);
    goesRefreshTimer_ = new QTimer(this);
    goesRefreshTimer_->setInterval(60'000);
    connect(goesRefreshTimer_, &QTimer::timeout, this,
            [this] { fetchGoesRealtime(); });
    goesRefreshTimer_->start();
    QTimer::singleShot(8'000, this, [this] { fetchGoesRealtime(); });
    useLiveObservationTime();
    updateEphemeris();
    applyOverlay();
}

void SolarObservingPanel::setObservationTime(
    const QDateTime& utc, const QString& sourceLabel)
{
    if (!utc.isValid()) {
        return;
    }
    observationTimeUtc_ = utc.toUTC();
    observationTimeSource_ = sourceLabel;
    observationTimePinned_ = true;
    {
        const QSignalBlocker blocker(referenceTime_);
        referenceTime_->setDateTime(observationTimeUtc_);
    }
    // A previously downloaded image is no longer valid for the new local
    // frame time.  Keep it visible only after the user explicitly fetches it.
    referenceDisk_ = {};
    referenceCalibrationImage_ = {};
    referenceImageCenter_ = {};
    referenceImageRadius_ = 0.0;
    referenceImageGeometryDetected_ = false;
    referenceMetadata_ = {};
    calibrationMatches_.clear();
    referenceRegistrationValid_ = false;
    referenceOverlayEnabled_->setChecked(false);
    referencePreview_->setPixmap(QPixmap{});
    referencePreview_->setText(tr("画面时间已更新，请重新获取同一时刻参考图"));
    referenceStatus_->setText(
        tr("已从%1同步观测时刻；北向配准将拒绝时间差过大的参考图。")
            .arg(sourceLabel));
    orientationStatus_->setText(
        tr("请获取同一时刻、同波段的全日面参考图后再校准北向。"));
    updateObservationTimeStatus();
    updateEphemeris();
    applyOverlay();
    const auto logMessage =
        tr("observation_time=%1 source=%2 action=synchronized")
            .arg(observationTimeUtc_.toString(Qt::ISODateWithMs), sourceLabel)
            .toStdString();
    Logger::instance().write(LogLevel::Info, "solar.orientation", logMessage);
}

void SolarObservingPanel::useLiveObservationTime()
{
    observationTimeUtc_ = QDateTime::currentDateTimeUtc();
    observationTimeSource_ = tr("实时画面时钟");
    observationTimePinned_ = false;
    {
        const QSignalBlocker blocker(referenceTime_);
        referenceTime_->setDateTime(observationTimeUtc_);
    }
    updateObservationTimeStatus();
}

void SolarObservingPanel::setSolarTargetActive(bool active)
{
    if (solarTargetActive_ == active) return;
    solarTargetActive_ = active;
    colorPanel_->setSolarTargetActive(active);
    applyOverlay();
}

void SolarObservingPanel::applyOverlay()
{
    SolarOverlayState state;
    state.enabled = solarTargetActive_ && overlayEnabled_->isChecked();
    state.showGrid = gridEnabled_->isChecked();
    state.showRotationAxis = axisEnabled_->isChecked();
    state.showCoordinateLabels = coordinateLabelsEnabled_->isChecked();
    state.showActiveRegions = regionsEnabled_->isChecked();
    state.showFlares = flaresEnabled_->isChecked();
    state.showRealtimeBrightRegion = realtimeBrightRegionEnabled_->isChecked();
    state.showProminences = prominencesEnabled_->isChecked();
    state.showProminenceEruptions = prominenceEruptionsEnabled_->isChecked();
    state.goesThresholdExceeded = currentGoesFlux_ >=
        realtimeFlareThreshold_->currentData().toDouble();
    state.goesFluxClass = currentGoesClass_;
    state.goesFluxWattsPerSquareMeter = currentGoesFlux_;
    state.realtimeBrightSigma = realtimeBrightSigma_->value();
    state.prominenceSigma = prominenceSigma_->value();
    state.prominenceEruptionGrowthPercent = prominenceEruptionGrowth_->value();
    state.showCalibrationMatches = calibrationMatchesEnabled_->isChecked();
    state.northClockwiseDegrees = northAngle_->value();
    state.mirrorEast = mirrorEast_->isChecked();
    state.observerLatitudeB0Degrees = b0Control_->value();
    state.centralMeridianL0Degrees = l0Control_->value();
    state.referenceDiskImage = stretchedReference(
        referenceDisk_, referenceStretch_->shadows(), referenceStretch_->midtones(),
        referenceStretch_->highlights());
    state.referenceSolarCenterPixels = referenceImageCenter_;
    state.referenceSolarRadiusPixels = referenceImageRadius_;
    state.referenceSolarGeometryDetected = referenceImageGeometryDetected_;
    state.referenceLabel = referenceMetadata_.name;
    state.referenceOverlayEnabled = referenceOverlayEnabled_->isChecked() &&
        !referenceDisk_.isNull() && referenceImageRadius_ > 0.0;
    state.referenceOpacity = referenceOpacity_->value() / 100.0;
    state.referenceRegistrationValid = referenceRegistrationValid_;
    state.referenceToLocalClockwiseDegrees = referenceToLocalDegrees_;
    state.referenceRegistrationMirrored = referenceRegistrationMirrored_;
    state.referenceSourceNorthClockwiseDegrees = referenceMetadata_.rotationDegrees;
    state.features = regionFeatures_;
    state.calibrationMatches = calibrationMatches_;
    if (flareFeature_) {
        state.features.push_back(*flareFeature_);
    }
    preview_->setSolarOverlay(state);
    QSettings settings;
    settings.setValue(QStringLiteral("solar/northClockwiseDegrees"), northAngle_->value());
    settings.setValue(QStringLiteral("solar/mirrorEast"), mirrorEast_->isChecked());
    settings.setValue(QStringLiteral("solar/showActiveRegions"), regionsEnabled_->isChecked());
    settings.setValue(QStringLiteral("solar/showConfirmedFlares"), flaresEnabled_->isChecked());
    settings.setValue(QStringLiteral("solar/showRealtimeBrightRegion"),
                      realtimeBrightRegionEnabled_->isChecked());
    settings.setValue(QStringLiteral("solar/showProminences"), prominencesEnabled_->isChecked());
    settings.setValue(QStringLiteral("solar/showProminenceEruptions"),
                      prominenceEruptionsEnabled_->isChecked());
    settings.setValue(QStringLiteral("solar/realtimeFlareThresholdIndex"),
                      realtimeFlareThreshold_->currentIndex());
    settings.setValue(QStringLiteral("solar/realtimeBrightSigma"),
                      realtimeBrightSigma_->value());
    settings.setValue(QStringLiteral("solar/prominenceSigma"), prominenceSigma_->value());
    settings.setValue(QStringLiteral("solar/prominenceEruptionGrowthPercent"),
                      prominenceEruptionGrowth_->value());
    settings.setValue(QStringLiteral("solar/referenceStretchShadows"),
                      referenceStretch_->shadows());
    settings.setValue(QStringLiteral("solar/referenceStretchMidtones"),
                      referenceStretch_->midtones());
    settings.setValue(QStringLiteral("solar/referenceStretchHighlights"),
                      referenceStretch_->highlights());
}

SolarObservingPanel::SolarEphemeris SolarObservingPanel::ephemerisAt(
    const QDateTime& utc)
{
    const double jd = utc.toUTC().toMSecsSinceEpoch() / 86'400'000.0 + 2'440'587.5;
    const double t = (jd - 2'451'545.0) / 36'525.0;
    const auto radians = [](double degrees) {
        return degrees * std::numbers::pi / 180.0;
    };
    const auto degrees = [](double value) {
        return value * 180.0 / std::numbers::pi;
    };
    const double meanLongitude = normalizeDegrees(
        280.46646 + 36'000.76983 * t + 0.0003032 * t * t);
    const double anomaly = normalizeDegrees(
        357.52911 + 35'999.05029 * t - 0.0001537 * t * t);
    const double center =
        (1.914602 - 0.004817 * t - 0.000014 * t * t) * std::sin(radians(anomaly)) +
        (0.019993 - 0.000101 * t) * std::sin(radians(2.0 * anomaly)) +
        0.000289 * std::sin(radians(3.0 * anomaly));
    const double omega = 125.04 - 1934.136 * t;
    const double apparentLongitude = meanLongitude + center - 0.00569 -
        0.00478 * std::sin(radians(omega));
    const double obliquity = 23.439291 - 0.0130042 * t +
        0.00256 * std::cos(radians(omega));
    constexpr double inclination = 7.25;
    const double ascendingNode = 73.6667 +
        1.3958333 * (jd - 2'396'758.0) / 36'525.0;
    const double longitudeFromNode = radians(apparentLongitude - ascendingNode);
    SolarEphemeris result;
    result.b0Degrees = degrees(std::asin(
        std::sin(longitudeFromNode) * std::sin(radians(inclination))));
    const double x = std::atan(-std::cos(longitudeFromNode) *
                               std::tan(radians(inclination)));
    const double y = std::atan(-std::cos(radians(apparentLongitude)) *
                               std::tan(radians(obliquity)));
    result.pAngleDegrees = signedDegrees(degrees(x + y));
    const double eta = std::atan2(
        -std::sin(longitudeFromNode) * std::cos(radians(inclination)),
        -std::cos(longitudeFromNode));
    const double theta = (jd - 2'398'220.0) * 360.0 / 25.38;
    result.l0Degrees = normalizeDegrees(degrees(eta) - theta);
    return result;
}

void SolarObservingPanel::updateEphemeris()
{
    const auto ephemeris = ephemerisAt(referenceTime_->dateTime().toUTC());
    b0Control_->setValue(ephemeris.b0Degrees);
    l0Control_->setValue(ephemeris.l0Degrees);
    ephemerisStatus_->setText(
        tr("时刻几何（近似）：P=%1°，B0=%2°，Carrington L0=%3°。参考图头信息可覆盖方向。")
            .arg(ephemeris.pAngleDegrees, 0, 'f', 2)
            .arg(ephemeris.b0Degrees, 0, 'f', 2)
            .arg(ephemeris.l0Degrees, 0, 'f', 2));
    applyOverlay();
}

void SolarObservingPanel::updateObservationTimeStatus()
{
    if (!observationTimeStatus_) {
        return;
    }
    const auto observation = observationTimePinned_
        ? observationTimeUtc_ : QDateTime::currentDateTimeUtc();
    observationTimeStatus_->setText(
        tr("%1 · %2")
            .arg(observation.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss 'UTC'")),
                 observationTimeSource_));
}

QDateTime SolarObservingPanel::parseReferenceUtc(const QString& value)
{
    auto normalized = value.trimmed();
    if (normalized.isEmpty()) {
        return {};
    }
    if (!normalized.contains(QLatin1Char('T'))) {
        normalized.replace(QLatin1Char(' '), QLatin1Char('T'));
    }
    if (!normalized.endsWith(QLatin1Char('Z')) &&
        !normalized.contains(QRegularExpression(
            QStringLiteral("[+-]\\d{2}:?\\d{2}$")))) {
        normalized.append(QLatin1Char('Z'));
    }
    return QDateTime::fromString(normalized, Qt::ISODate).toUTC();
}

void SolarObservingPanel::fetchReferenceImage()
{
    if (!observationTimePinned_) {
        useLiveObservationTime();
    }
    setNetworkBusy(true, tr("正在查询最接近观测时刻的官方图像…"));
    QUrl url(QStringLiteral("https://api.helioviewer.org/v2/getClosestImage/"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("date"),
                       referenceTime_->dateTime().toUTC().toString(Qt::ISODate));
    query.addQueryItem(QStringLiteral("sourceId"),
                       QString::number(referenceSource_->currentData().toInt()));
    url.setQuery(query);
    auto* reply = network_->get(serviceRequest(url));
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        const auto payload = reply->readAll();
        const auto error = reply->error();
        const auto errorText = reply->errorString();
        reply->deleteLater();
        if (error != QNetworkReply::NoError) {
            setNetworkBusy(false, tr("参考图查询失败：%1").arg(errorText));
            return;
        }
        QJsonParseError parseError;
        const auto document = QJsonDocument::fromJson(payload, &parseError);
        if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
            setNetworkBusy(false, tr("参考图服务返回了无法识别的数据"));
            return;
        }
        const auto object = document.object();
        ReferenceMetadata metadata;
        const auto idValue = object.value(QStringLiteral("id"));
        metadata.id = idValue.isString()
            ? idValue.toString() : QString::number(idValue.toDouble(), 'f', 0);
        metadata.date = object.value(QStringLiteral("date")).toString();
        metadata.name = object.value(QStringLiteral("name")).toString(
            referenceSource_->currentText());
        metadata.width = object.value(QStringLiteral("width")).toDouble();
        metadata.height = object.value(QStringLiteral("height")).toDouble();
        metadata.referencePixelX = object.value(QStringLiteral("refPixelX")).toDouble(
            metadata.width * 0.5);
        metadata.referencePixelY = object.value(QStringLiteral("refPixelY")).toDouble(
            metadata.height * 0.5);
        metadata.solarRadiusPixels = object.value(QStringLiteral("rsun")).toDouble();
        metadata.rotationDegrees = object.value(QStringLiteral("rotation")).toDouble();
        metadata.actualTimeUtc = parseReferenceUtc(metadata.date);
        metadata.fullDisk = referenceSource_->currentData(Qt::UserRole + 1).toBool();
        if (metadata.id.isEmpty()) {
            setNetworkBusy(false, tr("参考图服务没有返回图像编号"));
            return;
        }
        if (const auto b0 = jsonNumber(object,
                {QStringLiteral("HGLT_OBS"), QStringLiteral("SOLAR_B0"),
                 QStringLiteral("hglt_obs")})) {
            b0Control_->setValue(*b0);
        }
        if (const auto l0 = jsonNumber(object,
                {QStringLiteral("CRLN_OBS"), QStringLiteral("carringtonLongitude"),
                 QStringLiteral("crln_obs")})) {
            l0Control_->setValue(normalizeDegrees(*l0));
        }
        downloadReferenceImage(metadata);
    });
}

void SolarObservingPanel::downloadReferenceImage(const ReferenceMetadata& metadata)
{
    QUrl url(QStringLiteral("https://api.helioviewer.org/v2/downloadImage/"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("id"), metadata.id);
    query.addQueryItem(QStringLiteral("width"), QStringLiteral("1024"));
    query.addQueryItem(QStringLiteral("type"), QStringLiteral("png"));
    url.setQuery(query);
    auto* reply = network_->get(serviceRequest(url));
    connect(reply, &QNetworkReply::finished, this, [this, reply, metadata] {
        const auto payload = reply->readAll();
        const auto error = reply->error();
        const auto errorText = reply->errorString();
        reply->deleteLater();
        QImage downloaded;
        if (error != QNetworkReply::NoError || !downloaded.loadFromData(payload)) {
            setNetworkBusy(false, tr("参考图下载失败：%1").arg(errorText));
            return;
        }
        referenceMetadata_ = metadata;
        calibrationMatches_.clear();
        referenceRegistrationValid_ = false;
        const double scaleX = metadata.width > 0.0
            ? downloaded.width() / metadata.width : 1.0;
        const double scaleY = metadata.height > 0.0
            ? downloaded.height() / metadata.height : scaleX;
        const double metadataCenterX = metadata.referencePixelX > 0.0
            ? metadata.referencePixelX * scaleX : downloaded.width() * 0.5;
        const double metadataCenterY = metadata.referencePixelY > 0.0
            ? metadata.referencePixelY * scaleY : downloaded.height() * 0.5;
        double metadataRadius = metadata.solarRadiusPixels > 0.0
            ? metadata.solarRadiusPixels * (scaleX + scaleY) * 0.5
            : std::min(downloaded.width(), downloaded.height()) * 0.45;
        metadataRadius = std::clamp(metadataRadius, 8.0,
            std::min(downloaded.width(), downloaded.height()) * 0.5);

        referenceImageCenter_ = QPointF(metadataCenterX, metadataCenterY);
        referenceImageRadius_ = metadataRadius;
        referenceImageGeometryDetected_ = false;
        if (metadata.fullDisk) {
            const auto detected = detectReferenceSolarGeometry(
                downloaded, referenceImageCenter_, referenceImageRadius_);
            if (detected.detected) {
                referenceImageCenter_ = detected.center;
                referenceImageRadius_ = detected.radius;
                referenceImageGeometryDetected_ = true;
            }
            referenceCalibrationImage_ = normalizedSolarImage(
                downloaded, referenceImageCenter_, referenceImageRadius_);
        } else {
            referenceCalibrationImage_ = {};
        }
        // Preserve the complete source frame. The preview maps its detected or
        // metadata solar centre/radius onto the local solar disc, so off-disc
        // corona and eruptions remain visible and SUVI need not be centred in
        // the downloaded bitmap.
        referenceDisk_ = downloaded;
        referencePreview_->setPixmap(QPixmap::fromImage(downloaded).scaled(
            referencePreview_->size(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
        referenceStatus_->setText(
            tr("%1 · %2 · 图像 %3 × %4%5%6")
                .arg(metadata.name, metadata.date)
                .arg(downloaded.width()).arg(downloaded.height())
                .arg(metadata.fullDisk
                    ? (referenceImageGeometryDetected_
                        ? tr("；已按实测日面圆心居中，可叠加并用于北向配准")
                        : tr("；按元数据日面圆心对齐，可叠加并用于北向配准"))
                    : tr("；按元数据太阳位置叠加完整日冕画幅，不用于北向配准"))
                .arg(metadata.actualTimeUtc.isValid()
                    ? tr("；与画面相差 %1 分钟").arg(
                          std::abs(observationTimeUtc_.secsTo(
                              metadata.actualTimeUtc)) / 60.0, 0, 'f', 1)
                    : tr("；参考图未返回可识别 UTC")));
        setNetworkBusy(false);
        applyOverlay();
    });
}

void SolarObservingPanel::fetchSpaceWeather()
{
    regionFeatures_.clear();
    flareFeature_.reset();
    latestSuviFlareFeature_.reset();
    latestSuviFlareTime_.clear();
    latestFlareClass_.clear();
    latestFlareTime_.clear();
    pendingSpaceWeatherRequests_ = 4;
    refreshActivityButton_->setEnabled(false);
    activityStatus_->setText(tr("正在读取 NOAA 实时空间天气数据…"));
    const auto request = [this](const QString& url,
                                void (SolarObservingPanel::*parser)(const QByteArray&)) {
        auto* reply = network_->get(serviceRequest(QUrl(url)));
        connect(reply, &QNetworkReply::finished, this, [this, reply, parser] {
            const auto payload = reply->readAll();
            if (reply->error() == QNetworkReply::NoError) {
                (this->*parser)(payload);
            } else {
                activityStatus_->setText(
                    tr("部分空间天气数据读取失败：%1").arg(reply->errorString()));
            }
            reply->deleteLater();
            --pendingSpaceWeatherRequests_;
            if (pendingSpaceWeatherRequests_ == 0) {
                refreshActivityButton_->setEnabled(true);
                updateFeatureTable();
                applyOverlay();
            }
        });
    };
    request(QStringLiteral(
        "https://services.swpc.noaa.gov/json/goes/primary/xray-flares-latest.json"),
        &SolarObservingPanel::parseXrayFlares);
    request(QStringLiteral(
        "https://services.swpc.noaa.gov/json/goes/primary/xrays-6-hour.json"),
        &SolarObservingPanel::parseGoesRealtime);
    request(QStringLiteral(
        "https://services.swpc.noaa.gov/json/goes/primary/suvi-flares-latest.json"),
        &SolarObservingPanel::parseSuviFlares);
    request(QStringLiteral(
        "https://services.swpc.noaa.gov/json/solar_regions.json"),
        &SolarObservingPanel::parseSolarRegions);
}

QString SolarObservingPanel::goesClass(double fluxWattsPerSquareMeter)
{
    if (!std::isfinite(fluxWattsPerSquareMeter) || fluxWattsPerSquareMeter <= 0.0) {
        return QStringLiteral("—");
    }
    struct ClassBoundary { double base; char name; };
    constexpr ClassBoundary boundaries[] = {
        {1.0e-4, 'X'}, {1.0e-5, 'M'}, {1.0e-6, 'C'},
        {1.0e-7, 'B'}, {1.0e-8, 'A'},
    };
    for (const auto& boundary : boundaries) {
        if (fluxWattsPerSquareMeter >= boundary.base) {
            return QStringLiteral("%1%2")
                .arg(QChar::fromLatin1(boundary.name))
                .arg(fluxWattsPerSquareMeter / boundary.base, 0, 'f', 1);
        }
    }
    return QStringLiteral("A%1").arg(
        fluxWattsPerSquareMeter / 1.0e-8, 0, 'f', 2);
}

void SolarObservingPanel::fetchGoesRealtime()
{
    auto* reply = network_->get(serviceRequest(QUrl(QStringLiteral(
        "https://services.swpc.noaa.gov/json/goes/primary/xrays-6-hour.json"))));
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        const auto payload = reply->readAll();
        if (reply->error() == QNetworkReply::NoError) {
            parseGoesRealtime(payload);
        } else {
            goesRealtimeStatus_->setText(
                tr("GOES 实时软 X 射线读取失败：%1；保留上次有效值。")
                    .arg(reply->errorString()));
            goesRealtimeStatus_->setStyleSheet(QStringLiteral("color:#f2bd4b;"));
        }
        reply->deleteLater();
    });
}

void SolarObservingPanel::parseGoesRealtime(const QByteArray& payload)
{
    const auto document = QJsonDocument::fromJson(payload);
    if (!document.isArray()) return;
    QJsonObject newest;
    QString newestTime;
    for (const auto& value : document.array()) {
        const auto object = value.toObject();
        if (object.value(QStringLiteral("energy")).toString() !=
            QStringLiteral("0.1-0.8nm")) {
            continue;
        }
        const auto time = object.value(QStringLiteral("time_tag")).toString();
        const auto fluxValue = object.value(QStringLiteral("flux"));
        if (time >= newestTime && fluxValue.isDouble() &&
            std::isfinite(fluxValue.toDouble()) && fluxValue.toDouble() > 0.0) {
            newestTime = time;
            newest = object;
        }
    }
    if (newest.isEmpty()) return;
    currentGoesFlux_ = newest.value(QStringLiteral("flux")).toDouble();
    currentGoesTime_ = newestTime;
    currentGoesClass_ = goesClass(currentGoesFlux_);
    const double threshold = realtimeFlareThreshold_->currentData().toDouble();
    const bool triggered = currentGoesFlux_ >= threshold;
    goesRealtimeStatus_->setText(
        tr("GOES 0.1–0.8 nm：%1（%2 W/m²）· %3 · 触发阈值 %4：%5")
            .arg(currentGoesClass_)
            .arg(currentGoesFlux_, 0, 'e', 3)
            .arg(currentGoesTime_)
            .arg(realtimeFlareThreshold_->currentText())
            .arg(triggered ? tr("已超过，启用画面亮区临时定位")
                           : tr("未超过")));
    goesRealtimeStatus_->setStyleSheet(triggered
        ? QStringLiteral("color:#ff74d4;") : QStringLiteral("color:#49d5c5;"));
    applyOverlay();
}

void SolarObservingPanel::parseXrayFlares(const QByteArray& payload)
{
    const auto document = QJsonDocument::fromJson(payload);
    if (!document.isArray() || document.array().isEmpty()) {
        return;
    }
    QJsonObject newest;
    QString newestTime;
    for (const auto& value : document.array()) {
        const auto object = value.toObject();
        const auto time = firstText(object,
            {QStringLiteral("time_tag"), QStringLiteral("max_time"),
             QStringLiteral("begin_time")});
        if (time > newestTime) {
            newestTime = time;
            newest = object;
        }
    }
    latestFlareTime_ = firstText(newest,
        {QStringLiteral("max_time"), QStringLiteral("time_tag"),
         QStringLiteral("begin_time")});
    latestFlareClass_ = firstText(newest,
        {QStringLiteral("max_class"), QStringLiteral("current_class"),
         QStringLiteral("begin_class")});
    if (latestFlareClass_.isEmpty()) latestFlareClass_ = tr("未分级");
    reconcileFlareLocation();
    updateFeatureTable();
    applyOverlay();
}

void SolarObservingPanel::parseSuviFlares(const QByteArray& payload)
{
    const auto document = QJsonDocument::fromJson(payload);
    if (!document.isArray() || document.array().isEmpty()) {
        return;
    }
    QJsonObject newest;
    QString newestTime;
    for (const auto& value : document.array()) {
        const auto object = value.toObject();
        const auto time = object.value(QStringLiteral("time_tag")).toString();
        if (time > newestTime) {
            newestTime = time;
            newest = object;
        }
    }
    auto locations = newest.value(QStringLiteral("flloc_stonyhurst")).toObject();
    QJsonObject location;
    for (const auto& wavelength : {QStringLiteral("131"), QStringLiteral("94")}) {
        const auto candidate = locations.value(wavelength).toObject();
        if (!candidate.isEmpty()) {
            location = candidate;
            break;
        }
    }
    if (location.isEmpty()) {
        location = locations;
    }
    const auto latitude = jsonNumber(location,
        {QStringLiteral("lat"), QStringLiteral("latitude")});
    const auto longitude = jsonNumber(location,
        {QStringLiteral("lon"), QStringLiteral("longitude")});
    if (latitude && longitude) {
        latestSuviFlareFeature_ = SolarFeatureMarker{
            tr("耀斑 %1").arg(latestFlareClass_.isEmpty()
                                  ? QStringLiteral("GOES") : latestFlareClass_),
            *latitude, *longitude, true};
        latestSuviFlareTime_ = newestTime;
    }
    reconcileFlareLocation();
}

void SolarObservingPanel::reconcileFlareLocation()
{
    // XRS reports the flare class/time, while SUVI reports a location.  These
    // feeds are independent and can be days apart.  Never attach the newest
    // available SUVI coordinate to an unrelated current XRS flare.
    flareFeature_.reset();
    const auto xrayTime = parseReferenceUtc(latestFlareTime_);
    const auto suviTime = parseReferenceUtc(latestSuviFlareTime_);
    constexpr qint64 maximumSeparationSeconds = 30 * 60;
    const bool matched = latestSuviFlareFeature_ && xrayTime.isValid() &&
        suviTime.isValid() &&
        std::abs(xrayTime.secsTo(suviTime)) <= maximumSeparationSeconds;
    if (matched) {
        flareFeature_ = latestSuviFlareFeature_;
        flareFeature_->label = tr("耀斑 %1").arg(
            latestFlareClass_.isEmpty() ? QStringLiteral("GOES")
                                        : latestFlareClass_);
        flareStatus_->setText(
            tr("GOES X 射线耀斑：%1 · %2；SUVI 定位 %3（同一事件）")
                .arg(latestFlareClass_, latestFlareTime_, latestSuviFlareTime_));
        return;
    }
    if (latestFlareClass_.isEmpty()) {
        flareStatus_->setText(tr("耀斑：尚未获取"));
        return;
    }
    if (xrayTime.isValid() && suviTime.isValid()) {
        const double separationMinutes =
            std::abs(xrayTime.secsTo(suviTime)) / 60.0;
        flareStatus_->setText(
            tr("GOES X 射线耀斑：%1 · %2；SUVI 位置相差 %3 分钟，已拒绝旧位置，改用画面实时亮区")
                .arg(latestFlareClass_, latestFlareTime_)
                .arg(separationMinutes, 0, 'f', 0));
    } else {
        flareStatus_->setText(
            tr("GOES X 射线耀斑：%1 · %2；暂无同一事件的 SUVI 定位，改用画面实时亮区")
                .arg(latestFlareClass_, latestFlareTime_));
    }
}

std::optional<std::pair<double, double>> SolarObservingPanel::regionCoordinates(
    const QJsonObject& object)
{
    const auto latitude = jsonNumber(object,
        {QStringLiteral("latitude"), QStringLiteral("lat"),
         QStringLiteral("region_latitude")});
    const auto longitude = jsonNumber(object,
        {QStringLiteral("longitude"), QStringLiteral("lon"),
         QStringLiteral("region_longitude"), QStringLiteral("cmd")});
    if (latitude && longitude) {
        // NOAA's numeric region longitude is east-positive, while the
        // preview projection uses west-positive central-meridian distance.
        return std::pair<double, double>{*latitude, -*longitude};
    }
    const auto location = firstText(object,
        {QStringLiteral("location"), QStringLiteral("location_stonyhurst")});
    static const QRegularExpression expression(
        QStringLiteral("([NS])\\s*(\\d+(?:\\.\\d+)?)\\s*([EW])\\s*(\\d+(?:\\.\\d+)?)"),
        QRegularExpression::CaseInsensitiveOption);
    const auto match = expression.match(location);
    if (!match.hasMatch()) {
        return std::nullopt;
    }
    double parsedLatitude = match.captured(2).toDouble();
    double parsedLongitude = match.captured(4).toDouble();
    if (match.captured(1).compare(QStringLiteral("S"), Qt::CaseInsensitive) == 0) {
        parsedLatitude = -parsedLatitude;
    }
    // Convert NOAA's displayed east/west location to the preview's
    // west-positive central-meridian convention.
    if (match.captured(3).compare(QStringLiteral("W"), Qt::CaseInsensitive) != 0) {
        parsedLongitude = -parsedLongitude;
    }
    return std::pair<double, double>{parsedLatitude, parsedLongitude};
}

void SolarObservingPanel::parseSolarRegions(const QByteArray& payload)
{
    const auto document = QJsonDocument::fromJson(payload);
    if (!document.isArray()) {
        return;
    }
    QString latestDate;
    for (const auto& value : document.array()) {
        const auto object = value.toObject();
        const auto date = firstText(object,
            {QStringLiteral("observed_date"), QStringLiteral("date"),
             QStringLiteral("time_tag")});
        if (date > latestDate) latestDate = date;
    }
    for (const auto& value : document.array()) {
        const auto object = value.toObject();
        const auto date = firstText(object,
            {QStringLiteral("observed_date"), QStringLiteral("date"),
             QStringLiteral("time_tag")});
        if (!latestDate.isEmpty() && date != latestDate) {
            continue;
        }
        const auto coordinates = regionCoordinates(object);
        if (!coordinates || std::abs(coordinates->second) > 90.0) {
            continue;
        }
        const auto number = firstText(object,
            {QStringLiteral("region"), QStringLiteral("region_number"),
             QStringLiteral("noaa_region")});
        const auto magneticClass = firstText(object,
            {QStringLiteral("mag_class"), QStringLiteral("magnetic_class"),
             QStringLiteral("classification")});
        const auto label = number.isEmpty()
            ? tr("活动区")
            : tr("AR %1%2").arg(number,
                magneticClass.isEmpty() ? QString() : QStringLiteral(" · ") + magneticClass);
        regionFeatures_.push_back({label, coordinates->first,
                                   coordinates->second, false});
        if (regionFeatures_.size() >= 30) break;
    }
    activityStatus_->setText(
        tr("NOAA 活动区：%1 个可见标记 · 数据日期 %2")
            .arg(regionFeatures_.size()).arg(latestDate));
}

std::optional<double> SolarObservingPanel::jsonNumber(
    const QJsonValue& value, const QStringList& candidateKeys)
{
    if (value.isObject()) {
        const auto object = value.toObject();
        for (const auto& key : candidateKeys) {
            const auto candidate = object.value(key);
            if (candidate.isDouble()) return candidate.toDouble();
            if (candidate.isString()) {
                bool ok = false;
                const auto number = candidate.toString().toDouble(&ok);
                if (ok) return number;
            }
        }
        for (auto iterator = object.begin(); iterator != object.end(); ++iterator) {
            if (const auto nested = jsonNumber(iterator.value(), candidateKeys)) {
                return nested;
            }
        }
    } else if (value.isArray()) {
        for (const auto& nestedValue : value.toArray()) {
            if (const auto nested = jsonNumber(nestedValue, candidateKeys)) {
                return nested;
            }
        }
    }
    return std::nullopt;
}

std::optional<QString> SolarObservingPanel::jsonString(
    const QJsonValue& value, const QStringList& candidateKeys)
{
    if (value.isObject()) {
        const auto object = value.toObject();
        for (const auto& key : candidateKeys) {
            const auto candidate = object.value(key);
            if (candidate.isString()) return candidate.toString();
        }
        for (auto iterator = object.begin(); iterator != object.end(); ++iterator) {
            if (const auto nested = jsonString(iterator.value(), candidateKeys)) {
                return nested;
            }
        }
    }
    return std::nullopt;
}

QImage SolarObservingPanel::normalizedSolarImage(
    const QImage& source, const QPointF& center, double radius)
{
    if (source.isNull() || radius < 8.0) return {};
    // Keep pixels outside the source frame transparent.  Filling them black
    // made a partial disc look like a strong rectangular solar feature and
    // forced orientation matching toward the ROI boundary.
    QImage normalized(kCalibrationCanvasSize, kCalibrationCanvasSize,
                      QImage::Format_ARGB32);
    normalized.fill(Qt::transparent);
    QPainter painter(&normalized);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    const double halfExtent = radius * kCalibrationSolarMargin;
    painter.drawImage(
        QRectF(0, 0, kCalibrationCanvasSize, kCalibrationCanvasSize),
        source.convertToFormat(QImage::Format_ARGB32),
        QRectF(center.x() - halfExtent, center.y() - halfExtent,
               halfExtent * 2.0, halfExtent * 2.0));
    return normalized;
}

SolarObservingPanel::CalibrationMap SolarObservingPanel::calibrationFeatureMap(
    const QImage& image)
{
    constexpr int size = 176;
    const auto rgba = image.convertToFormat(QImage::Format_ARGB32).scaled(
        size, size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    CalibrationMap result;
    result.size = size;
    result.values.assign(static_cast<std::size_t>(size * size), 0.0F);
    result.signedContrast.assign(static_cast<std::size_t>(size * size), 0.0F);
    result.gray.assign(static_cast<std::size_t>(size * size), 0.0F);
    result.valid.assign(static_cast<std::size_t>(size * size), 0U);

    // Use an edge/high-pass representation rather than absolute intensity.
    // Ground H-alpha images frequently differ from survey products in gamma,
    // limb darkening, tuning and even contrast polarity; gradients retain the
    // asymmetric active-region structure needed for orientation.
    std::vector<double> integral(
        static_cast<std::size_t>((size + 1) * (size + 1)), 0.0);
    std::vector<int> countIntegral(
        static_cast<std::size_t>((size + 1) * (size + 1)), 0);
    int validCount = 0;
    for (int y = 0; y < size; ++y) {
        double rowSum = 0.0;
        int rowCount = 0;
        const auto* row = reinterpret_cast<const QRgb*>(rgba.constScanLine(y));
        for (int x = 0; x < size; ++x) {
            const auto index = static_cast<std::size_t>(y * size + x);
            const bool valid = qAlpha(row[x]) >= 96;
            const double value = valid ? qGray(row[x]) : 0.0;
            result.valid[index] = valid ? 1U : 0U;
            result.gray[index] = static_cast<float>(value / 255.0);
            if (valid) {
                rowSum += value;
                ++rowCount;
                ++validCount;
            }
            integral[static_cast<std::size_t>((y + 1) * (size + 1) + x + 1)] =
                integral[static_cast<std::size_t>(y * (size + 1) + x + 1)] + rowSum;
            countIntegral[static_cast<std::size_t>((y + 1) * (size + 1) + x + 1)] =
                countIntegral[static_cast<std::size_t>(y * (size + 1) + x + 1)] +
                rowCount;
        }
    }
    result.validFraction = validCount / static_cast<double>(size * size);
    const auto localMean = [&](int x, int y) -> std::optional<double> {
        constexpr int radius = 5;
        const int left = std::max(0, x - radius);
        const int right = std::min(size - 1, x + radius);
        const int top = std::max(0, y - radius);
        const int bottom = std::min(size - 1, y + radius);
        const int stride = size + 1;
        const double sum =
            integral[static_cast<std::size_t>((bottom + 1) * stride + right + 1)] -
            integral[static_cast<std::size_t>(top * stride + right + 1)] -
            integral[static_cast<std::size_t>((bottom + 1) * stride + left)] +
            integral[static_cast<std::size_t>(top * stride + left)];
        const int count =
            countIntegral[static_cast<std::size_t>((bottom + 1) * stride + right + 1)] -
            countIntegral[static_cast<std::size_t>(top * stride + right + 1)] -
            countIntegral[static_cast<std::size_t>((bottom + 1) * stride + left)] +
            countIntegral[static_cast<std::size_t>(top * stride + left)];
        const int area = (right - left + 1) * (bottom - top + 1);
        if (count < area * 0.55) return std::nullopt;
        return sum / static_cast<double>(count);
    };
    for (int y = 1; y + 1 < size; ++y) {
        for (int x = 1; x + 1 < size; ++x) {
            const auto index = static_cast<std::size_t>(y * size + x);
            const auto leftIndex = static_cast<std::size_t>(y * size + x - 1);
            const auto rightIndex = static_cast<std::size_t>(y * size + x + 1);
            const auto upIndex = static_cast<std::size_t>((y - 1) * size + x);
            const auto downIndex = static_cast<std::size_t>((y + 1) * size + x);
            if (!result.valid[index] || !result.valid[leftIndex] ||
                !result.valid[rightIndex] || !result.valid[upIndex] ||
                !result.valid[downIndex]) continue;
            const auto mean = localMean(x, y);
            if (!mean) continue;
            const double center = result.gray[index] * 255.0;
            const double gx = (result.gray[rightIndex] - result.gray[leftIndex]) * 255.0;
            const double gy = (result.gray[downIndex] - result.gray[upIndex]) * 255.0;
            const double laplacian = 4.0 * center -
                (result.gray[leftIndex] + result.gray[rightIndex] +
                 result.gray[upIndex] + result.gray[downIndex]) * 255.0;
            const double highPass = std::abs(center - *mean);
            const double feature = std::log1p(
                std::hypot(gx, gy) + 0.45 * std::abs(laplacian) + 0.30 * highPass);
            result.values[index] = static_cast<float>(feature);
            result.signedContrast[index] =
                static_cast<float>((center - *mean) / 255.0);
        }
    }
    return result;
}

std::vector<SolarObservingPanel::CalibrationAnchor>
SolarObservingPanel::calibrationAnchors(const CalibrationMap& map)
{
    std::vector<CalibrationAnchor> anchors;
    if (map.size < 32 || map.values.size() != map.signedContrast.size() ||
        map.values.size() != map.gray.size() ||
        map.values.size() != map.valid.size()) {
        return anchors;
    }
    const int size = map.size;
    const double center = size * 0.5 - 0.5;
    const double diskRadius = size / (2.0 * kCalibrationSolarMargin);
    const auto indexOf = [size](int x, int y) {
        return static_cast<std::size_t>(y * size + x);
    };
    struct Candidate {
        int x{};
        int y{};
        double response{};
        int kind{};
    };
    std::vector<double> responseDistribution;
    responseDistribution.reserve(static_cast<std::size_t>(size * size / 2));
    for (int y = 3; y + 3 < size; ++y) {
        for (int x = 3; x + 3 < size; ++x) {
            const double nx = (x - center) / diskRadius;
            const double ny = (y - center) / diskRadius;
            const double radiusSquared = nx * nx + ny * ny;
            if (radiusSquared >= 0.88 * 0.88 || radiusSquared <= 0.10 * 0.10) continue;
            if (!map.valid[indexOf(x, y)]) continue;
            responseDistribution.push_back(map.values[indexOf(x, y)]);
        }
    }
    if (!responseDistribution.empty()) {
        std::ranges::sort(responseDistribution);
        const auto thresholdIndex = static_cast<std::size_t>(std::floor(
            0.88 * static_cast<double>(responseDistribution.size() - 1)));
        const double threshold = std::max(0.12, responseDistribution[thresholdIndex]);
        std::vector<Candidate> candidates;
        for (int y = 4; y + 4 < size; ++y) {
            for (int x = 4; x + 4 < size; ++x) {
                const double nx = (x - center) / diskRadius;
                const double ny = (y - center) / diskRadius;
                const double radiusSquared = nx * nx + ny * ny;
                if (radiusSquared >= 0.88 * 0.88 || radiusSquared <= 0.10 * 0.10) continue;
                const auto index = indexOf(x, y);
                if (!map.valid[index]) continue;
                const double response = map.values[index];
                const double contrast = map.signedContrast[index];
                if (response < threshold || std::abs(contrast) < 0.006) continue;
                bool localMaximum = true;
                for (int oy = -3; oy <= 3 && localMaximum; ++oy) {
                    for (int ox = -3; ox <= 3; ++ox) {
                        if ((ox != 0 || oy != 0) &&
                            map.values[indexOf(x + ox, y + oy)] > response) {
                            localMaximum = false;
                            break;
                        }
                    }
                }
                if (localMaximum) {
                    candidates.push_back({x, y, response, contrast >= 0.0 ? 1 : -1});
                }
            }
        }
        std::ranges::sort(candidates, std::greater{}, &Candidate::response);
        const double maximumResponse = candidates.empty() ? 1.0 : candidates.front().response;
        int brightCount = 0;
        int darkCount = 0;
        for (const auto& candidate : candidates) {
            if ((candidate.kind > 0 && brightCount >= 18) ||
                (candidate.kind < 0 && darkCount >= 18)) {
                continue;
            }
            const QPointF point((candidate.x - center) / diskRadius,
                                (candidate.y - center) / diskRadius);
            const bool separated = std::ranges::all_of(anchors, [&](const auto& anchor) {
                const auto delta = anchor.normalizedPosition - point;
                return delta.x() * delta.x() + delta.y() * delta.y() >= 0.085 * 0.085;
            });
            if (!separated) continue;
            anchors.push_back({point,
                std::clamp(candidate.response / maximumResponse, 0.05, 1.0),
                candidate.kind});
            if (candidate.kind > 0) ++brightCount;
            else ++darkCount;
            if (anchors.size() >= 30) break;
        }
    }

    // Prominences are detected as angular peaks just outside the fitted limb.
    // Subtracting the median annulus response prevents the normal chromospheric
    // ring or a small radius error from becoming a false landmark everywhere.
    constexpr int angularBins = 180;
    std::vector<double> limbProfile(angularBins, 0.0);
    for (int bin = 0; bin < angularBins; ++bin) {
        const double angle = 2.0 * std::numbers::pi * bin / angularBins;
        double maximum = 0.0;
        for (double radius = 1.015; radius <= 1.105; radius += 0.012) {
            const int x = static_cast<int>(std::lround(center +
                std::cos(angle) * radius * diskRadius));
            const int y = static_cast<int>(std::lround(center +
                std::sin(angle) * radius * diskRadius));
            if (x >= 0 && x < size && y >= 0 && y < size) {
                if (!map.valid[indexOf(x, y)]) continue;
                maximum = std::max(maximum, static_cast<double>(map.gray[indexOf(x, y)]));
            }
        }
        limbProfile[bin] = maximum;
    }
    std::vector<double> smoothed(angularBins, 0.0);
    for (int bin = 0; bin < angularBins; ++bin) {
        for (int offset = -2; offset <= 2; ++offset) {
            smoothed[bin] += limbProfile[(bin + offset + angularBins) % angularBins];
        }
        smoothed[bin] /= 5.0;
    }
    auto sortedProfile = smoothed;
    std::ranges::sort(sortedProfile);
    const double baseline = sortedProfile[sortedProfile.size() / 2];
    std::vector<double> deviations;
    deviations.reserve(sortedProfile.size());
    for (const double value : smoothed) deviations.push_back(std::abs(value - baseline));
    std::ranges::sort(deviations);
    const double mad = deviations[deviations.size() / 2];
    const double prominenceThreshold = baseline + std::max(0.025, mad * 3.5);
    struct LimbCandidate {
        int bin{};
        double response{};
    };
    std::vector<LimbCandidate> limbCandidates;
    for (int bin = 0; bin < angularBins; ++bin) {
        if (smoothed[bin] < prominenceThreshold) continue;
        bool localMaximum = true;
        for (int offset = -4; offset <= 4; ++offset) {
            if (offset != 0 &&
                smoothed[(bin + offset + angularBins) % angularBins] > smoothed[bin]) {
                localMaximum = false;
                break;
            }
        }
        if (localMaximum) limbCandidates.push_back({bin, smoothed[bin] - baseline});
    }
    std::ranges::sort(limbCandidates, std::greater{}, &LimbCandidate::response);
    const double maximumLimbResponse = limbCandidates.empty()
        ? 1.0 : limbCandidates.front().response;
    int prominenceCount = 0;
    for (const auto& candidate : limbCandidates) {
        const double angle = 2.0 * std::numbers::pi * candidate.bin / angularBins;
        const QPointF point(std::cos(angle) * 1.035, std::sin(angle) * 1.035);
        const bool separated = std::ranges::all_of(anchors, [&](const auto& anchor) {
            if (anchor.kind != 2) return true;
            const auto delta = anchor.normalizedPosition - point;
            return delta.x() * delta.x() + delta.y() * delta.y() >= 0.14 * 0.14;
        });
        if (!separated) continue;
        anchors.push_back({point,
            std::clamp(candidate.response / maximumLimbResponse, 0.05, 1.0), 2});
        if (++prominenceCount >= 8) break;
    }
    return anchors;
}

double SolarObservingPanel::rotationCorrelation(
    const CalibrationMap& local, const CalibrationMap& reference,
    double degreesValue, bool mirrored)
{
    if (local.size < 16 || reference.size != local.size ||
        local.values.size() != reference.values.size() ||
        local.valid.size() != local.values.size() ||
        reference.valid.size() != reference.values.size()) {
        return -1.0;
    }
    const int size = local.size;
    const double diskRadius = size / (2.0 * kCalibrationSolarMargin);
    const double angle = degreesValue * std::numbers::pi / 180.0;
    const double cosine = std::cos(angle);
    const double sine = std::sin(angle);
    double sumLocal = 0.0;
    double sumReference = 0.0;
    double sumLocalSquared = 0.0;
    double sumReferenceSquared = 0.0;
    double sumProduct = 0.0;
    int count = 0;
    const auto sampleReference = [&](double x, double y) -> std::optional<double> {
        if (x < 0.0 || y < 0.0 || x >= size - 1.0 || y >= size - 1.0) {
            return std::nullopt;
        }
        const int x0 = std::clamp(static_cast<int>(std::floor(x)), 0, size - 2);
        const int y0 = std::clamp(static_cast<int>(std::floor(y)), 0, size - 2);
        const double fx = std::clamp(x - x0, 0.0, 1.0);
        const double fy = std::clamp(y - y0, 0.0, 1.0);
        const auto at = [&](int px, int py) {
            return static_cast<double>(reference.values[
                static_cast<std::size_t>(py * size + px)]);
        };
        const auto validAt = [&](int px, int py) {
            return reference.valid[static_cast<std::size_t>(py * size + px)] != 0U;
        };
        if (!validAt(x0, y0) || !validAt(x0 + 1, y0) ||
            !validAt(x0, y0 + 1) || !validAt(x0 + 1, y0 + 1)) {
            return std::nullopt;
        }
        return (1.0 - fy) * ((1.0 - fx) * at(x0, y0) + fx * at(x0 + 1, y0)) +
            fy * ((1.0 - fx) * at(x0, y0 + 1) + fx * at(x0 + 1, y0 + 1));
    };
    for (int y = 3; y < size - 3; ++y) {
        for (int x = 3; x < size - 3; ++x) {
            const double normalizedX = (x + 0.5 - size * 0.5) / diskRadius;
            const double normalizedY = (y + 0.5 - size * 0.5) / diskRadius;
            const double radiusSquared = normalizedX * normalizedX +
                                         normalizedY * normalizedY;
            // Exclude the symmetric limb and the mostly featureless center.
            if (radiusSquared > 0.86 * 0.86 || radiusSquared < 0.07 * 0.07) continue;
            const auto localIndex = static_cast<std::size_t>(y * size + x);
            if (!local.valid[localIndex]) continue;
            double referenceX = cosine * normalizedX + sine * normalizedY;
            const double referenceY = -sine * normalizedX + cosine * normalizedY;
            if (mirrored) referenceX = -referenceX;
            const double rx = referenceX * diskRadius + size * 0.5 - 0.5;
            const double ry = referenceY * diskRadius + size * 0.5 - 0.5;
            const auto b = sampleReference(rx, ry);
            if (!b) continue;
            const double a = local.values[localIndex];
            sumLocal += a;
            sumReference += *b;
            sumLocalSquared += a * a;
            sumReferenceSquared += *b * *b;
            sumProduct += a * *b;
            ++count;
        }
    }
    const int requiredSamples = local.validFraction < 0.70 ? 45 : 100;
    if (count < requiredSamples) return -1.0;
    const double covariance = sumProduct - sumLocal * sumReference / count;
    const double varianceLocal = sumLocalSquared - sumLocal * sumLocal / count;
    const double varianceReference = sumReferenceSquared -
                                     sumReference * sumReference / count;
    const double denominator = std::sqrt(std::max(0.0,
        varianceLocal * varianceReference));
    return denominator > 1.0e-9 ? covariance / denominator : -1.0;
}

SolarObservingPanel::CalibrationResult SolarObservingPanel::estimateRotation(
    const QImage& local, const QImage& reference)
{
    const auto localFeatures = calibrationFeatureMap(local);
    const auto referenceFeatures = calibrationFeatureMap(reference);
    const auto localAnchors = calibrationAnchors(localFeatures);
    const auto referenceAnchors = calibrationAnchors(referenceFeatures);
    CalibrationResult result;
    result.partialFrame = localFeatures.validFraction < 0.78;
    result.localAnchorCount = static_cast<int>(localAnchors.size());
    result.referenceAnchorCount = static_cast<int>(referenceAnchors.size());

    struct Pairing {
        std::size_t localIndex{};
        std::size_t referenceIndex{};
        double distance{};
        QPointF predicted;
    };
    struct Registration {
        double angle{};
        double score{-std::numeric_limits<double>::infinity()};
        double residual{std::numeric_limits<double>::infinity()};
        double coverage{};
        bool mirrored{};
        std::vector<Pairing> pairs;
    };
    const auto transform = [](const QPointF& point, double degreesValue, bool mirrored) {
        const double angle = degreesValue * std::numbers::pi / 180.0;
        const double cosine = std::cos(angle);
        const double sine = std::sin(angle);
        const double x = mirrored ? -point.x() : point.x();
        return QPointF(cosine * x - sine * point.y(),
                       sine * x + cosine * point.y());
    };
    const auto pairAt = [&](double angle, bool mirrored) {
        Registration registration;
        registration.angle = signedDegrees(angle);
        registration.mirrored = mirrored;
        struct PossiblePair {
            std::size_t localIndex{};
            std::size_t referenceIndex{};
            double distance{};
            QPointF predicted;
        };
        std::vector<PossiblePair> possible;
        for (std::size_t referenceIndex = 0;
             referenceIndex < referenceAnchors.size(); ++referenceIndex) {
            const auto& referenceAnchor = referenceAnchors[referenceIndex];
            const auto predicted = transform(referenceAnchor.normalizedPosition,
                                             registration.angle, mirrored);
            for (std::size_t localIndex = 0;
                 localIndex < localAnchors.size(); ++localIndex) {
                const auto& localAnchor = localAnchors[localIndex];
                if (localAnchor.kind != referenceAnchor.kind) continue;
                const auto delta = localAnchor.normalizedPosition - predicted;
                const double distance = std::hypot(delta.x(), delta.y());
                const double tolerance = localAnchor.kind == 2 ? 0.12 : 0.10;
                if (distance <= tolerance) {
                    possible.push_back({localIndex, referenceIndex, distance, predicted});
                }
            }
        }
        std::ranges::sort(possible, std::less{}, &PossiblePair::distance);
        std::vector<bool> usedLocal(localAnchors.size(), false);
        std::vector<bool> usedReference(referenceAnchors.size(), false);
        double weightedSquaredError = 0.0;
        double totalWeight = 0.0;
        double support = 0.0;
        for (const auto& candidate : possible) {
            if (usedLocal[candidate.localIndex] ||
                usedReference[candidate.referenceIndex]) {
                continue;
            }
            usedLocal[candidate.localIndex] = true;
            usedReference[candidate.referenceIndex] = true;
            registration.pairs.push_back({candidate.localIndex,
                candidate.referenceIndex, candidate.distance, candidate.predicted});
            const auto& localAnchor = localAnchors[candidate.localIndex];
            const auto& referenceAnchor = referenceAnchors[candidate.referenceIndex];
            const double weight = 0.35 + std::min(localAnchor.strength,
                                                  referenceAnchor.strength);
            weightedSquaredError += candidate.distance * candidate.distance * weight;
            totalWeight += weight;
            support += weight + (localAnchor.kind == 2 ? 0.20 : 0.0);
        }
        if (!registration.pairs.empty()) {
            registration.residual = std::sqrt(weightedSquaredError /
                                              std::max(1.0e-9, totalWeight));
        }
        for (std::size_t first = 0; first < registration.pairs.size(); ++first) {
            const auto& a = localAnchors[registration.pairs[first].localIndex].
                normalizedPosition;
            for (std::size_t second = first + 1;
                 second < registration.pairs.size(); ++second) {
                const auto& b = localAnchors[registration.pairs[second].localIndex].
                    normalizedPosition;
                registration.coverage = std::max(registration.coverage,
                                                  std::hypot(a.x() - b.x(),
                                                             a.y() - b.y()));
            }
        }
        registration.score = registration.pairs.size() * 1.8 + support +
            registration.coverage * 0.8 - registration.residual * 12.0;
        return registration;
    };

    std::vector<Registration> registrations;
    for (const bool mirrored : {false, true}) {
        for (const auto& localAnchor : localAnchors) {
            const double localRadius = std::hypot(localAnchor.normalizedPosition.x(),
                                                  localAnchor.normalizedPosition.y());
            for (const auto& referenceAnchor : referenceAnchors) {
                if (localAnchor.kind != referenceAnchor.kind) continue;
                const double referenceRadius = std::hypot(
                    referenceAnchor.normalizedPosition.x(),
                    referenceAnchor.normalizedPosition.y());
                const double radialTolerance = localAnchor.kind == 2 ? 0.10 : 0.14;
                if (std::abs(localRadius - referenceRadius) > radialTolerance) continue;
                const QPointF reflected(
                    mirrored ? -referenceAnchor.normalizedPosition.x()
                             : referenceAnchor.normalizedPosition.x(),
                    referenceAnchor.normalizedPosition.y());
                const double angle = signedDegrees(
                    (std::atan2(localAnchor.normalizedPosition.y(),
                                localAnchor.normalizedPosition.x()) -
                     std::atan2(reflected.y(), reflected.x())) *
                    180.0 / std::numbers::pi);
                registrations.push_back(pairAt(angle, mirrored));
            }
        }
    }
    std::ranges::sort(registrations, [](const Registration& left,
                                        const Registration& right) {
        if (left.score != right.score) return left.score > right.score;
        return left.residual < right.residual;
    });

    Registration bestRegistration;
    Registration runnerRegistration;
    if (!registrations.empty()) {
        bestRegistration = registrations.front();
        // Refine the rotation from all of the provisional one-to-one matches.
        double sumSine = 0.0;
        double sumCosine = 0.0;
        for (const auto& pairing : bestRegistration.pairs) {
            const auto& localAnchor = localAnchors[pairing.localIndex];
            auto referencePoint = referenceAnchors[pairing.referenceIndex].normalizedPosition;
            if (bestRegistration.mirrored) referencePoint.setX(-referencePoint.x());
            const double delta = std::atan2(localAnchor.normalizedPosition.y(),
                                            localAnchor.normalizedPosition.x()) -
                                 std::atan2(referencePoint.y(), referencePoint.x());
            const double weight = 0.35 + std::min(
                localAnchor.strength,
                referenceAnchors[pairing.referenceIndex].strength);
            sumSine += std::sin(delta) * weight;
            sumCosine += std::cos(delta) * weight;
        }
        if (std::abs(sumSine) + std::abs(sumCosine) > 1.0e-9) {
            bestRegistration = pairAt(
                std::atan2(sumSine, sumCosine) * 180.0 / std::numbers::pi,
                bestRegistration.mirrored);
        }
        runnerRegistration.score = -std::numeric_limits<double>::infinity();
        for (const auto& candidate : registrations) {
            const double separation = std::abs(signedDegrees(
                candidate.angle - bestRegistration.angle));
            if ((candidate.mirrored != bestRegistration.mirrored ||
                 separation >= 12.0) && candidate.score > runnerRegistration.score) {
                runnerRegistration = candidate;
            }
        }
    }
    const int matchedProminences = static_cast<int>(std::ranges::count_if(
        bestRegistration.pairs, [&](const Pairing& pairing) {
            return localAnchors[pairing.localIndex].kind == 2;
        }));
    const int matchedInterior = static_cast<int>(bestRegistration.pairs.size()) -
                                matchedProminences;
    result.matchedAnchorCount = static_cast<int>(bestRegistration.pairs.size());
    result.matchedProminenceCount = matchedProminences;
    result.anchorResidual = std::isfinite(bestRegistration.residual)
        ? bestRegistration.residual : 1.0;
    result.anchorUniqueness = std::isfinite(runnerRegistration.score)
        ? bestRegistration.score - runnerRegistration.score
        : bestRegistration.score;
    const double requiredCoverage = result.partialFrame ? 0.16 : 0.35;
    const double requiredResidual = result.partialFrame ? 0.070 : 0.085;
    const double requiredUniqueness = result.partialFrame ? 0.42 : 0.30;
    const bool anchorRegistrationReliable =
        result.matchedAnchorCount >= 3 &&
        (matchedInterior >= 3 ||
         (matchedInterior >= 2 && matchedProminences >= 1)) &&
        bestRegistration.coverage >= requiredCoverage &&
        result.anchorResidual <= requiredResidual &&
        result.anchorUniqueness >= requiredUniqueness;
    result.usedAnchors = anchorRegistrationReliable;

    if (anchorRegistrationReliable) {
        result.angleDegrees = bestRegistration.angle;
        result.mirrored = bestRegistration.mirrored;
        result.score = rotationCorrelation(localFeatures, referenceFeatures,
                                           result.angleDegrees, result.mirrored);
        // Landmark centroids can move by a few pixels after a mirrored frame is
        // resampled.  On a small or partially visible disc that translates to
        // slightly more than three degrees, so keep the refinement local but
        // do not let a good solution stick to the old +/-3 degree boundary.
        for (int step = -30; step <= 30; ++step) {
            const double candidate = bestRegistration.angle + step * 0.20;
            const double score = rotationCorrelation(localFeatures, referenceFeatures,
                                                     candidate, result.mirrored);
            if (score > result.score) {
                result.score = score;
                result.angleDegrees = candidate;
            }
        }
        auto finalPairing = pairAt(result.angleDegrees, result.mirrored);
        std::ranges::sort(finalPairing.pairs, std::less{}, &Pairing::distance);
        int brightNumber = 0;
        int darkNumber = 0;
        int prominenceNumber = 0;
        for (const auto& pairing : finalPairing.pairs) {
            const auto& localAnchor = localAnchors[pairing.localIndex];
            const QString label = localAnchor.kind == 2
                ? QStringLiteral("P%1").arg(++prominenceNumber)
                : localAnchor.kind > 0
                    ? QStringLiteral("B%1").arg(++brightNumber)
                    : QStringLiteral("D%1").arg(++darkNumber);
            result.matches.push_back({localAnchor.normalizedPosition,
                transform(referenceAnchors[pairing.referenceIndex].normalizedPosition,
                          result.angleDegrees, result.mirrored),
                label, localAnchor.kind == 2});
            if (result.matches.size() >= 12) break;
        }
    }

    struct CorrelationCandidate {
        double angle{};
        double score{-1.0};
        bool mirrored{};
    };
    std::vector<CorrelationCandidate> coarse;
    CorrelationCandidate globalBest;
    for (const bool mirrored : {false, true}) {
        for (int angle = -180; angle < 180; angle += 3) {
            const double score = rotationCorrelation(
                localFeatures, referenceFeatures, angle, mirrored);
            coarse.push_back({static_cast<double>(angle), score, mirrored});
            if (score > globalBest.score) {
                globalBest = {static_cast<double>(angle), score, mirrored};
            }
        }
    }
    if (!anchorRegistrationReliable) {
        result.angleDegrees = globalBest.angle;
        result.score = globalBest.score;
        result.mirrored = globalBest.mirrored;
        for (int step = -15; step <= 15; ++step) {
            const double candidate = globalBest.angle + step * 0.20;
            const double score = rotationCorrelation(
                localFeatures, referenceFeatures, candidate, result.mirrored);
            if (score > result.score) {
                result.score = score;
                result.angleDegrees = candidate;
            }
        }
    }
    result.runnerUpScore = -1.0;
    for (const auto& candidate : coarse) {
        const double separation = std::abs(signedDegrees(
            candidate.angle - result.angleDegrees));
        if (candidate.mirrored != result.mirrored || separation >= 15.0) {
            result.runnerUpScore = std::max(result.runnerUpScore, candidate.score);
        }
    }
    result.ambiguityMargin = result.score - result.runnerUpScore;
    // Whole-disc correlation is retained only as a local sub-degree refinement.
    // It may prefer a false large-area texture peak, so automatic application
    // requires geometrically consistent, spatially distributed anchors.
    result.accepted = anchorRegistrationReliable && result.score >= 0.05;
    result.angleDegrees = signedDegrees(result.angleDegrees);
    return result;
}

void SolarObservingPanel::estimateSolarNorth()
{
    if (referenceDisk_.isNull() || referenceCalibrationImage_.isNull() ||
        !referenceMetadata_.fullDisk) {
        orientationStatus_->setText(tr("请先获取 GONG Hα 或其他全日面参考图。"));
        return;
    }
    if (!preview_->hasDetectedDisk()) {
        orientationStatus_->setText(
            tr("当前画面尚未检测到可靠日面或局部日缘；请先调整轮廓阈值，使拟合稳定。"));
        return;
    }
    const auto source = preview_->sourceImageSnapshot();
    const auto center = preview_->detectedDiskCenter();
    const double radius = preview_->detectedDiskDiameter() * 0.5;
    if (radius < 16.0) {
        orientationStatus_->setText(tr("检测到的太阳轮廓太小，无法可靠配准。"));
        return;
    }
    const auto localDisk = normalizedSolarImage(source, center, radius);
    const auto observation = observationTimePinned_
        ? observationTimeUtc_ : referenceTime_->dateTime().toUTC();
    const auto referenceUtc = referenceMetadata_.actualTimeUtc.isValid()
        ? referenceMetadata_.actualTimeUtc
        : parseReferenceUtc(referenceMetadata_.date);
    const double timeDifferenceMinutes = referenceUtc.isValid()
        ? std::abs(observation.secsTo(referenceUtc)) / 60.0
        : 0.0;
    if (referenceUtc.isValid() && timeDifferenceMinutes > 180.0) {
        orientationStatus_->setText(
            tr("没有应用校准：参考图与画面相差 %1 分钟。请重新获取画面时刻附近的参考图。")
                .arg(timeDifferenceMinutes, 0, 'f', 1));
        const auto logMessage =
            tr("result=rejected reason=time_delta delta_minutes=%1 observation=%2 reference=%3")
                .arg(timeDifferenceMinutes, 0, 'f', 1)
                .arg(observation.toString(Qt::ISODateWithMs),
                     referenceUtc.toString(Qt::ISODateWithMs))
                .toStdString();
        Logger::instance().write(LogLevel::Warning, "solar.orientation", logMessage);
        return;
    }

    const auto result = estimateRotation(localDisk, referenceCalibrationImage_);
    const double finalAngle = signedDegrees(
        result.angleDegrees + referenceMetadata_.rotationDegrees);
    calibrationMatches_ = result.matches;
    if (result.accepted) {
        northAngle_->setValue(finalAngle);
        mirrorEast_->setChecked(result.mirrored);
        referenceToLocalDegrees_ = result.angleDegrees;
        referenceRegistrationMirrored_ = result.mirrored;
        referenceRegistrationValid_ = true;
        orientationStatus_->setText(
            tr("%1北向配准完成：%2° 顺时针，匹配 %3 个特征锚点（日珥 %4），位置残差 %5，锚点唯一性 %6，结构相关 %7，%8。绿色圆与紫色叉应基本重合。")
                .arg(result.partialFrame ? tr("局部日面") : tr("全日面"))
                .arg(finalAngle, 0, 'f', 2)
                .arg(result.matchedAnchorCount)
                .arg(result.matchedProminenceCount)
                .arg(result.anchorResidual, 0, 'f', 3)
                .arg(result.anchorUniqueness, 0, 'f', 2)
                .arg(result.score, 0, 'f', 3)
                .arg(result.mirrored ? tr("左右镜像") : tr("未镜像")));
    } else {
        orientationStatus_->setText(
            tr("没有覆盖当前北向：本地图识别 %1 个锚点、参考图 %2 个，仅形成 %3 个可靠匹配（日珥 %4），位置残差 %5、锚点唯一性 %6。整盘相关候选 %7°（相关 %8）不再单独作为校准依据，请更换清晰帧或手动校正。")
                .arg(result.localAnchorCount)
                .arg(result.referenceAnchorCount)
                .arg(result.matchedAnchorCount)
                .arg(result.matchedProminenceCount)
                .arg(result.anchorResidual, 0, 'f', 3)
                .arg(result.anchorUniqueness, 0, 'f', 2)
                .arg(finalAngle, 0, 'f', 2)
                .arg(result.score, 0, 'f', 3));
    }
    const auto logMessage =
        tr("result=%1 candidate_degrees=%2 applied_degrees=%3 score=%4 runner_up=%5 margin=%6 mirrored=%7 delta_minutes=%8 source=%9 local_anchors=%10 reference_anchors=%11 matched_anchors=%12 matched_prominences=%13 anchor_residual=%14 anchor_uniqueness=%15")
            .arg(result.accepted ? QStringLiteral("accepted") : QStringLiteral("rejected"))
            .arg(result.angleDegrees, 0, 'f', 2)
            .arg(finalAngle, 0, 'f', 2)
            .arg(result.score, 0, 'f', 4)
            .arg(result.runnerUpScore, 0, 'f', 4)
            .arg(result.ambiguityMargin, 0, 'f', 4)
            .arg(result.mirrored ? QStringLiteral("true") : QStringLiteral("false"))
            .arg(timeDifferenceMinutes, 0, 'f', 1)
            .arg(referenceMetadata_.name)
            .arg(result.localAnchorCount)
            .arg(result.referenceAnchorCount)
            .arg(result.matchedAnchorCount)
            .arg(result.matchedProminenceCount)
            .arg(result.anchorResidual, 0, 'f', 4)
            .arg(result.anchorUniqueness, 0, 'f', 3)
            .toStdString();
    Logger::instance().write(
        result.accepted ? LogLevel::Info : LogLevel::Warning,
        "solar.orientation", logMessage);
    applyOverlay();
}

bool SolarObservingPanel::calibrationSelfTest() const
{
    constexpr int size = 220;
    QImage reference(size, size, QImage::Format_Grayscale8);
    reference.fill(5);
    {
        QPainter painter(&reference);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(155, 155, 155));
        painter.drawEllipse(QRectF(10, 10, 200, 200));
        painter.setBrush(QColor(20, 20, 20));
        painter.drawEllipse(QPointF(74, 63), 16, 9);
        painter.drawEllipse(QPointF(151, 116), 9, 20);
        painter.setBrush(QColor(235, 235, 235));
        painter.drawEllipse(QPointF(128, 56), 7, 6);
        painter.drawRect(QRectF(58, 139, 36, 8));
        painter.setPen(QPen(QColor(35, 35, 35), 4));
        painter.drawArc(QRectF(88, 78, 78, 91), 35 * 16, 128 * 16);
    }
    const auto transformed = [&reference](double angleDegrees, bool mirrored) {
        QImage local(reference.size(), QImage::Format_Grayscale8);
        local.fill(5);
        QPainter painter(&local);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.translate(reference.width() * 0.5, reference.height() * 0.5);
        painter.rotate(angleDegrees);
        if (mirrored) painter.scale(-1.0, 1.0);
        painter.translate(-reference.width() * 0.5, -reference.height() * 0.5);
        painter.drawImage(0, 0, reference);
        return local;
    };
    const auto rotated = estimateRotation(transformed(37.0, false), reference);
    const auto mirrored = estimateRotation(transformed(-52.0, true), reference);
    QImage featureless(size, size, QImage::Format_Grayscale8);
    featureless.fill(128);
    const auto rejected = estimateRotation(featureless, featureless);
    QImage offCenterReference(320, 260, QImage::Format_Grayscale8);
    offCenterReference.fill(3);
    {
        QPainter painter(&offCenterReference);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(175, 175, 175));
        painter.drawEllipse(QPointF(126.0, 143.0), 91.0, 91.0);
        painter.setBrush(QColor(235, 235, 235));
        painter.drawEllipse(QPointF(98.0, 121.0), 8.0, 5.0);
    }
    const auto offCenterGeometry = detectReferenceSolarGeometry(
        offCenterReference, QPointF(160.0, 130.0), 96.0);
    const bool referenceCenteringValid = offCenterGeometry.detected &&
        QLineF(offCenterGeometry.center, QPointF(126.0, 143.0)).length() <= 4.0 &&
        std::abs(offCenterGeometry.radius - 91.0) <= 4.0;
    const auto numericEast = regionCoordinates(QJsonObject{
        {QStringLiteral("latitude"), 12.0},
        {QStringLiteral("longitude"), 25.0},
    });
    const auto labeledWest = regionCoordinates(QJsonObject{
        {QStringLiteral("location"), QStringLiteral("N12W25")},
    });
    const auto labeledEast = regionCoordinates(QJsonObject{
        {QStringLiteral("location"), QStringLiteral("S08E14")},
    });
    const bool longitudeConventionValid = numericEast && labeledWest && labeledEast &&
        std::abs(numericEast->first - 12.0) < 0.01 &&
        std::abs(numericEast->second + 25.0) < 0.01 &&
        std::abs(labeledWest->second - 25.0) < 0.01 &&
        std::abs(labeledEast->first + 8.0) < 0.01 &&
        std::abs(labeledEast->second + 14.0) < 0.01;
    const auto diagnostic = QStringLiteral(
        "rotated_angle=%1 accepted=%2 anchors=%3/%4/%5 residual=%6 unique=%7 "
        "mirrored_angle=%8 accepted=%9 mirror=%10 anchors=%11/%12/%13 residual=%14 unique=%15 "
        "featureless_accepted=%16 longitude_convention=%17 reference_centering=%18 "
        "reference_center=(%19,%20) radius=%21 limb_score=%22")
        .arg(rotated.angleDegrees, 0, 'f', 2)
        .arg(rotated.accepted).arg(rotated.localAnchorCount)
        .arg(rotated.referenceAnchorCount).arg(rotated.matchedAnchorCount)
        .arg(rotated.anchorResidual, 0, 'f', 3)
        .arg(rotated.anchorUniqueness, 0, 'f', 3)
        .arg(mirrored.angleDegrees, 0, 'f', 2)
        .arg(mirrored.accepted).arg(mirrored.mirrored)
        .arg(mirrored.localAnchorCount).arg(mirrored.referenceAnchorCount)
        .arg(mirrored.matchedAnchorCount)
        .arg(mirrored.anchorResidual, 0, 'f', 3)
        .arg(mirrored.anchorUniqueness, 0, 'f', 3)
        .arg(rejected.accepted)
        .arg(longitudeConventionValid)
        .arg(referenceCenteringValid)
        .arg(offCenterGeometry.center.x(), 0, 'f', 1)
        .arg(offCenterGeometry.center.y(), 0, 'f', 1)
        .arg(offCenterGeometry.radius, 0, 'f', 1)
        .arg(offCenterGeometry.limbScore, 0, 'f', 2)
        .toStdString();
    const_cast<SolarObservingPanel*>(this)->setProperty(
        "calibrationSelfTestDetails", QString::fromStdString(diagnostic));
    Logger::instance().write(LogLevel::Info, "solar.orientation.selftest", diagnostic);
    return rotated.accepted && !rotated.mirrored &&
        std::abs(signedDegrees(rotated.angleDegrees - 37.0)) <= 1.0 &&
        mirrored.accepted && mirrored.mirrored &&
        std::abs(signedDegrees(mirrored.angleDegrees + 52.0)) <= 2.0 &&
        !rejected.accepted && longitudeConventionValid && referenceCenteringValid;
}

void SolarObservingPanel::updateFeatureTable()
{
    featureTable_->setRowCount(0);
    const auto addRow = [this](const SolarFeatureMarker& feature, const QString& detail) {
        const int row = featureTable_->rowCount();
        featureTable_->insertRow(row);
        featureTable_->setItem(row, 0, new QTableWidgetItem(feature.label));
        featureTable_->setItem(row, 1, new QTableWidgetItem(
            QStringLiteral("%1°").arg(feature.latitudeDegrees, 0, 'f', 1)));
        featureTable_->setItem(row, 2, new QTableWidgetItem(
            QStringLiteral("%1°").arg(feature.longitudeDegrees, 0, 'f', 1)));
        featureTable_->setItem(row, 3, new QTableWidgetItem(detail));
    };
    if (flareFeature_) {
        addRow(*flareFeature_, latestFlareTime_);
    }
    for (const auto& feature : regionFeatures_) {
        addRow(feature, tr("NOAA Solar Region Summary"));
    }
    if (pendingSpaceWeatherRequests_ == 0 && regionFeatures_.empty()) {
        activityStatus_->setText(activityStatus_->text() +
            tr("；当前数据中没有可投影到可见日面的活动区。"));
    }
}

void SolarObservingPanel::setNetworkBusy(bool busy, const QString& message)
{
    fetchReferenceButton_->setEnabled(!busy);
    referenceSource_->setEnabled(!busy);
    referenceTime_->setEnabled(!busy);
    if (!message.isEmpty()) referenceStatus_->setText(message);
}

void SolarObservingPanel::applySmokeData()
{
    QImage reference(256, 256, QImage::Format_RGB32);
    reference.fill(QColor(20, 8, 2));
    QPainter painter(&reference);
    painter.setBrush(QColor(222, 78, 30));
    painter.setPen(QPen(QColor(255, 174, 70), 3));
    painter.drawEllipse(QRectF(12, 12, 232, 232));
    painter.setBrush(QColor(65, 18, 10));
    painter.drawEllipse(QPointF(165, 95), 9, 5);
    painter.end();
    referenceDisk_ = reference;
    referenceCalibrationImage_ = normalizedSolarImage(
        reference, QPointF(128.0, 128.0), 116.0);
    referenceImageCenter_ = QPointF(128.0, 128.0);
    referenceImageRadius_ = 116.0;
    referenceImageGeometryDetected_ = true;
    referenceMetadata_.name = QStringLiteral("GONG Hα smoke reference");
    referenceMetadata_.date = QStringLiteral("2026-09-06T00:00:00Z");
    referenceMetadata_.fullDisk = true;
    referenceMetadata_.rotationDegrees = 13.0;
    regionFeatures_ = {
        {QStringLiteral("AR 14567 · βγ"), 18.0, -26.0, false},
        {QStringLiteral("AR 14570 · β"), -12.0, 35.0, false},
    };
    latestFlareClass_ = QStringLiteral("M2.4");
    latestFlareTime_ = QStringLiteral("2026-09-06T00:12:00Z");
    currentGoesFlux_ = 2.4e-5;
    currentGoesClass_ = goesClass(currentGoesFlux_);
    currentGoesTime_ = QStringLiteral("2026-09-06T00:12:00Z");
    flareFeature_ = SolarFeatureMarker{
        QStringLiteral("耀斑 M2.4"), 17.5, -25.0, true};
    referencePreview_->setPixmap(QPixmap::fromImage(reference).scaled(
        referencePreview_->size(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
    referenceStatus_->setText(QStringLiteral("离线测试参考图已载入"));
    flareStatus_->setText(QStringLiteral("GOES X 射线耀斑：M2.4 · 离线测试"));
    goesRealtimeStatus_->setText(
        QStringLiteral("GOES 0.1–0.8 nm：M2.4（2.400e-05 W/m²）· 离线测试"));
    activityStatus_->setText(QStringLiteral("NOAA 活动区：2 个离线测试标记"));
    updateFeatureTable();
    applyOverlay();
}

} // namespace planetcapture::ui
