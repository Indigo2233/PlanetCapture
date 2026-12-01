#include "preview_widget.hpp"
#include "lunar_feature_catalog.hpp"
#include "lunar_reference_registration.hpp"

#include <QContextMenuEvent>
#include <QDateTime>
#include <QTimeZone>
#include <QLabel>
#include <QLineF>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPaintEvent>
#include <QPixmap>
#include <QPolygonF>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QWidgetAction>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numbers>
#include <utility>

namespace planetcapture::ui {
// Scale the annotation coordinate system rather than changing the camera
// image. Existing fixed-size labels/backgrounds grow together, while all
// image-projected positions stay fixed. Compensate pens so line weight remains
// independent of text size, including cosmetic guide / tuning pens.
class PreviewScenePainter final : public QPainter {
public:
    explicit PreviewScenePainter(QPaintDevice* device, double textScale = 1.0,
                                 double strokeScale = 1.0)
        : QPainter(device), textScale_(textScale), strokeScale_(strokeScale) {
        setPen(QPen{});
    }
    using QPainter::setPen;
    void setPen(const QPen& original) {
        QPen styled = original;
        if (styled.style() != Qt::NoPen) {
            const bool cosmetic = styled.isCosmetic();
            styled.setWidthF(std::max(.01, original.widthF() > 0 ? original.widthF() : 1.0) *
                strokeScale_ / (cosmetic ? 1.0 : textScale_));
            if (cosmetic) styled.setCosmetic(true);
        }
        QPainter::setPen(styled);
    }
private:
    double textScale_, strokeScale_;
};
namespace {

enum class BayerColor { Red, Green, Blue };

BayerColor bayerColorAt(BayerPattern pattern, int x, int y)
{
    const bool evenX = x % 2 == 0;
    const bool evenY = y % 2 == 0;
    switch (pattern) {
    case BayerPattern::Rggb:
        if (evenY) return evenX ? BayerColor::Red : BayerColor::Green;
        return evenX ? BayerColor::Green : BayerColor::Blue;
    case BayerPattern::Grbg:
        if (evenY) return evenX ? BayerColor::Green : BayerColor::Red;
        return evenX ? BayerColor::Blue : BayerColor::Green;
    case BayerPattern::Gbrg:
        if (evenY) return evenX ? BayerColor::Green : BayerColor::Blue;
        return evenX ? BayerColor::Red : BayerColor::Green;
    case BayerPattern::Bggr:
        if (evenY) return evenX ? BayerColor::Blue : BayerColor::Green;
        return evenX ? BayerColor::Green : BayerColor::Red;
    case BayerPattern::None:
        return BayerColor::Green;
    }
    return BayerColor::Green;
}

QImage debayerPreview(const Frame& frame)
{
    const int width = static_cast<int>(frame.descriptor.width);
    const int height = static_cast<int>(frame.descriptor.height);
    const auto* source = reinterpret_cast<const std::uint8_t*>(frame.data->data());
    const bool sixteen = frame.descriptor.pixelFormat == PixelFormat::Raw16;
    const auto levelAt = [&](int x, int y) {
        const auto offset = static_cast<std::size_t>(y) * frame.descriptor.strideBytes +
                            static_cast<std::size_t>(x) * (sixteen ? 2U : 1U);
        return source[offset + (sixteen ? 1U : 0U)];
    };

    QImage result(width, height, QImage::Format_RGB888);
    for (int blockY = 0; blockY < height; blockY += 2) {
        for (int blockX = 0; blockX < width; blockX += 2) {
            int red = 0, green = 0, blue = 0;
            int redCount = 0, greenCount = 0, blueCount = 0;
            for (int dy = 0; dy < 2 && blockY + dy < height; ++dy) {
                for (int dx = 0; dx < 2 && blockX + dx < width; ++dx) {
                    const int value = levelAt(blockX + dx, blockY + dy);
                    switch (bayerColorAt(frame.descriptor.bayerPattern, blockX + dx, blockY + dy)) {
                    case BayerColor::Red: red += value; ++redCount; break;
                    case BayerColor::Green: green += value; ++greenCount; break;
                    case BayerColor::Blue: blue += value; ++blueCount; break;
                    }
                }
            }
            const int fallback = levelAt(blockX, blockY);
            red = redCount == 0 ? fallback : red / redCount;
            green = greenCount == 0 ? fallback : green / greenCount;
            blue = blueCount == 0 ? fallback : blue / blueCount;
            for (int dy = 0; dy < 2 && blockY + dy < height; ++dy) {
                auto* destination = result.scanLine(blockY + dy);
                for (int dx = 0; dx < 2 && blockX + dx < width; ++dx) {
                    const auto offset = static_cast<std::size_t>(blockX + dx) * 3U;
                    destination[offset] = static_cast<uchar>(red);
                    destination[offset + 1U] = static_cast<uchar>(green);
                    destination[offset + 2U] = static_cast<uchar>(blue);
                }
            }
        }
    }
    return result;
}

bool isSaturated(const Frame& frame, std::uint32_t x, std::uint32_t y)
{
    const auto* source = reinterpret_cast<const std::uint8_t*>(frame.data->data());
    const auto row = static_cast<std::size_t>(y) * frame.descriptor.strideBytes;
    switch (frame.descriptor.pixelFormat) {
    case PixelFormat::Mono8:
    case PixelFormat::Raw8:
        return source[row + x] >= 254U;
    case PixelFormat::Mono16:
    case PixelFormat::Raw16: {
        const auto offset = row + static_cast<std::size_t>(x) * 2U;
        const auto value = static_cast<std::uint16_t>(source[offset]) |
                           (static_cast<std::uint16_t>(source[offset + 1U]) << 8U);
        return value >= 65'278U;
    }
    case PixelFormat::Rgb24:
    case PixelFormat::Bgr24: {
        const auto offset = row + static_cast<std::size_t>(x) * 3U;
        return std::max({source[offset], source[offset + 1U], source[offset + 2U]}) >= 254U;
    }
    }
    return false;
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

std::array<uchar, 3> falseColor(PreviewWidget::ColorMapMode mode, int luma)
{
    const double value = std::clamp(luma / 255.0, 0.0, 1.0);
    const auto byte = [](double normalized) {
        return static_cast<uchar>(std::lround(std::clamp(normalized, 0.0, 1.0) * 255.0));
    };
    switch (mode) {
    case PreviewWidget::ColorMapMode::SolarHydrogenAlpha:
        return {byte(std::pow(value, 0.78) * 1.10),
                byte(std::pow(value, 1.10) * 0.56),
                byte(std::pow(value, 1.35) * 0.24)};
    case PreviewWidget::ColorMapMode::SolarCalcium:
        return {byte(std::pow(value, 0.9) * 0.74),
                byte(std::pow(value, 1.2) * 0.38),
                byte(std::pow(value, 0.76) * 1.12)};
    case PreviewWidget::ColorMapMode::LunarNeutral:
        return {byte(value * 1.03), byte(value), byte(value * 0.96)};
    case PreviewWidget::ColorMapMode::Thermal: {
        const double red = std::clamp(1.5 - std::abs(4.0 * value - 3.0), 0.0, 1.0);
        const double green = std::clamp(1.5 - std::abs(4.0 * value - 2.0), 0.0, 1.0);
        const double blue = std::clamp(1.5 - std::abs(4.0 * value - 1.0), 0.0, 1.0);
        return {byte(red), byte(green), byte(blue)};
    }
    case PreviewWidget::ColorMapMode::Negative:
        return {static_cast<uchar>(255 - luma), static_cast<uchar>(255 - luma),
                static_cast<uchar>(255 - luma)};
    case PreviewWidget::ColorMapMode::Natural:
        break;
    }
    return {static_cast<uchar>(luma), static_cast<uchar>(luma),
            static_cast<uchar>(luma)};
}

void applyPreviewSharpening(QImage& image, double amount, int radius)
{
    if (image.isNull() || amount <= 0.0 || image.width() < 2 || image.height() < 2)
        return;

    const QImage source = image.convertToFormat(QImage::Format_RGB888);
    QImage sharpened(source.size(), QImage::Format_RGB888);
    radius = std::clamp(radius, 1, 8);
    amount = std::clamp(amount, 0.0, 3.0);
    const int width = source.width();
    const int height = source.height();
    for (int y = 0; y < height; ++y) {
        const auto* centerRow = source.constScanLine(y);
        const auto* upperRow = source.constScanLine(std::max(0, y - radius));
        const auto* lowerRow = source.constScanLine(std::min(height - 1, y + radius));
        auto* destination = sharpened.scanLine(y);
        for (int x = 0; x < width; ++x) {
            const int left = std::max(0, x - radius) * 3;
            const int right = std::min(width - 1, x + radius) * 3;
            const int center = x * 3;
            for (int channel = 0; channel < 3; ++channel) {
                const int value = centerRow[center + channel];
                const double blurred =
                    (4.0 * value + centerRow[left + channel] +
                     centerRow[right + channel] + upperRow[center + channel] +
                     lowerRow[center + channel]) /
                    8.0;
                destination[center + channel] = static_cast<uchar>(std::clamp(
                    static_cast<int>(std::lround(value + amount * (value - blurred))),
                    0, 255));
            }
        }
    }
    image = std::move(sharpened);
}

QPoint estimateChannelOffset(const QImage& rgb, int channel)
{
    if (rgb.width() < 24 || rgb.height() < 24) return {};
    const int searchRadius = 6;
    const double pixels = static_cast<double>(rgb.width()) * rgb.height();
    const int stride = std::max(2, static_cast<int>(std::ceil(
        std::sqrt(pixels / 6'000.0))));
    auto gradient = [&rgb](int x, int y, int selectedChannel) {
        const auto* row = rgb.constScanLine(y);
        const auto* previous = rgb.constScanLine(y - 1);
        const int offset = x * 3 + selectedChannel;
        return std::abs(static_cast<int>(row[offset + 3]) - row[offset - 3]) +
               std::abs(static_cast<int>(row[offset]) - previous[offset]);
    };
    QPoint best;
    double bestScore = -1.0;
    for (int dy = -searchRadius; dy <= searchRadius; ++dy) {
        for (int dx = -searchRadius; dx <= searchRadius; ++dx) {
            double product{};
            double greenSquare{};
            double channelSquare{};
            for (int y = 2 + searchRadius; y < rgb.height() - 2 - searchRadius;
                 y += stride) {
                for (int x = 2 + searchRadius; x < rgb.width() - 2 - searchRadius;
                     x += stride) {
                    const double green = gradient(x, y, 1);
                    const double candidate = gradient(x + dx, y + dy, channel);
                    product += green * candidate;
                    greenSquare += green * green;
                    channelSquare += candidate * candidate;
                }
            }
            const double denominator = std::sqrt(greenSquare * channelSquare);
            const double score = denominator > 1.0 ? product / denominator : -1.0;
            if (score > bestScore) {
                bestScore = score;
                best = {dx, dy};
            }
        }
    }
    return best;
}

void alignRgbChannels(QImage& rgb, const QPoint& redOffset,
                      const QPoint& blueOffset)
{
    if (rgb.format() != QImage::Format_RGB888 ||
        (redOffset.isNull() && blueOffset.isNull())) return;
    const QImage source = rgb;
    const auto copyShifted = [&source, &rgb](int channel, const QPoint& offset) {
        for (int y = 0; y < rgb.height(); ++y) {
            auto* destination = rgb.scanLine(y);
            const int sourceY = std::clamp(y + offset.y(), 0, source.height() - 1);
            const auto* sourceLine = source.constScanLine(sourceY);
            for (int x = 0; x < rgb.width(); ++x) {
                const int sourceX = std::clamp(x + offset.x(), 0, source.width() - 1);
                destination[x * 3 + channel] = sourceLine[sourceX * 3 + channel];
            }
        }
    };
    copyShifted(0, redOffset);
    copyShifted(2, blueOffset);
}

double robustMedian(std::vector<double> values)
{
    if (values.empty()) return 0.0;
    const auto middle = values.begin() + static_cast<std::ptrdiff_t>(values.size() / 2);
    std::nth_element(values.begin(), middle, values.end());
    const double upper = *middle;
    if (values.size() % 2 != 0) return upper;
    return (*std::max_element(values.begin(), middle) + upper) * 0.5;
}

double angularDistanceDegrees(double first, double second)
{
    double difference = std::fmod(std::abs(first - second), 360.0);
    return difference > 180.0 ? 360.0 - difference : difference;
}

} // namespace

PreviewWidget::PreviewWidget(QWidget* parent)
    : QWidget(parent)
{
    setMinimumSize(0, 0);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setMouseTracking(true);
    setCursor(Qt::OpenHandCursor);
    setFocusPolicy(Qt::StrongFocus);
}

void PreviewWidget::setFrame(const Frame& frame)
{
    if (!frame.data || frame.descriptor.width == 0 || frame.descriptor.height == 0) {
        clearFrame();
        return;
    }
    const auto minimumStride = static_cast<std::uint64_t>(frame.descriptor.width) *
                               bytesPerPixel(frame.descriptor.pixelFormat);
    const auto requiredBytes = static_cast<std::uint64_t>(frame.descriptor.strideBytes) *
                               frame.descriptor.height;
    if (frame.descriptor.strideBytes < minimumStride ||
        frame.data->size() < requiredBytes) {
        clearFrame();
        return;
    }
    const bool geometryChanged = !sourceImage_.isNull() &&
        (sourceImage_.width() != static_cast<int>(frame.descriptor.width) ||
         sourceImage_.height() != static_cast<int>(frame.descriptor.height));
    if (geometryChanged) bodyGeometryOverrideValid_ = false;
    latestFrame_ = frame;

    const int width = static_cast<int>(frame.descriptor.width);
    const int height = static_cast<int>(frame.descriptor.height);
    const auto* bytes = reinterpret_cast<const uchar*>(frame.data->data());

    switch (frame.descriptor.pixelFormat) {
    case PixelFormat::Mono8:
        sourceImage_ = QImage(bytes, width, height,
                              static_cast<int>(frame.descriptor.strideBytes),
                              QImage::Format_Grayscale8).copy();
        break;
    case PixelFormat::Raw8:
    case PixelFormat::Raw16:
        sourceImage_ = frame.descriptor.bayerPattern == BayerPattern::None
                           ? QImage(bytes, width, height,
                                    static_cast<int>(frame.descriptor.strideBytes),
                                    frame.descriptor.pixelFormat == PixelFormat::Raw8
                                        ? QImage::Format_Grayscale8
                                        : QImage::Format_Grayscale16).copy()
                           : debayerPreview(frame);
        break;
    case PixelFormat::Rgb24:
        sourceImage_ = QImage(bytes, width, height,
                              static_cast<int>(frame.descriptor.strideBytes),
                              QImage::Format_RGB888).copy();
        break;
    case PixelFormat::Bgr24:
        sourceImage_ = QImage(bytes, width, height,
                              static_cast<int>(frame.descriptor.strideBytes),
                              QImage::Format_BGR888).copy();
        break;
    case PixelFormat::Mono16: {
        sourceImage_ = QImage(width, height, QImage::Format_Grayscale8);
        for (int y = 0; y < height; ++y) {
            const auto* source = bytes + static_cast<std::size_t>(y) *
                                             frame.descriptor.strideBytes;
            auto* destination = sourceImage_.scanLine(y);
            for (int x = 0; x < width; ++x) {
                destination[x] = source[static_cast<std::size_t>(x) * 2U + 1U];
            }
        }
        break;
    }
    }
    rebuildDisplayImage();

    saturatedSamples_.clear();
    const auto totalPixels = static_cast<std::uint64_t>(frame.descriptor.width) *
                             frame.descriptor.height;
    saturationSampleStride_ = static_cast<int>(std::max(
        1.0, std::ceil(std::sqrt(static_cast<double>(totalPixels) / 10'000.0))));
    saturatedSamples_.reserve(256);
    for (std::uint32_t y = 0; y < frame.descriptor.height;
         y += static_cast<std::uint32_t>(saturationSampleStride_)) {
        for (std::uint32_t x = 0; x < frame.descriptor.width;
             x += static_cast<std::uint32_t>(saturationSampleStride_)) {
            if (isSaturated(frame, x, y)) {
                saturatedSamples_.emplace_back(static_cast<int>(x), static_cast<int>(y));
                if (saturatedSamples_.size() >= 5'000) {
                    break;
                }
            }
        }
        if (saturatedSamples_.size() >= 5'000) {
            break;
        }
    }

    sequence_ = frame.descriptor.sequence;
    rebuildSolarRealtimeDetections();
    update();
}

void PreviewWidget::clearFrame()
{
    sourceImage_ = {};
    image_ = {};
    latestFrame_.reset();
    saturatedSamples_.clear();
    focusPeakingSamples_.clear();
    isophoteSamples_.clear();
    sequence_ = 0;
    hasAnalysisOverlay_ = false;
    bodyGeometryOverrideValid_ = false;
    realtimeBrightRegion_.reset();
    realtimeProminences_.clear();
    prominenceTracks_.clear();
    lastRealtimeSolarSequence_ = 0;
    lastRealtimeSolarRadius_ = 0.0;
    stabilizationOffsetImage_ = {};
    clearMeasurement();
    resetView();
    update();
}

void PreviewWidget::setDisplayAdjustment(int blackLevel, int whiteLevel, double gamma)
{
    blackLevel_ = std::clamp(blackLevel, 0, 254);
    whiteLevel_ = std::clamp(whiteLevel, blackLevel_ + 1, 255);
    gamma_ = std::clamp(gamma, 0.1, 4.0);
    rebuildDisplayImage();
    update();
}

void PreviewWidget::setSharpening(bool enabled, double amount, int radius)
{
    sharpeningEnabled_ = enabled;
    sharpeningAmount_ = std::clamp(amount, 0.0, 3.0);
    sharpeningRadius_ = std::clamp(radius, 1, 8);
    rebuildDisplayImage();
    update();
}

void PreviewWidget::setRgbAlignmentEnabled(bool enabled)
{
    rgbAlignmentEnabled_ = enabled;
    if (!enabled) {
        rgbRedMinusGreenOffset_ = {};
        rgbBlueMinusGreenOffset_ = {};
    }
    rgbAlignmentFrameCounter_ = 0;
    rebuildDisplayImage();
    update();
}

void PreviewWidget::setStfAdjustment(
    double shadows, double midtones, double highlights)
{
    stfShadows_ = std::clamp(shadows, 0.0, 0.999);
    stfHighlights_ = std::clamp(highlights, stfShadows_ + 0.001, 1.0);
    stfMidtones_ = std::clamp(midtones, 0.0001, 0.9999);
    rebuildDisplayImage();
    update();
}

void PreviewWidget::setColorMapMode(ColorMapMode mode)
{
    colorMapMode_ = mode;
    rebuildDisplayImage();
    update();
}

bool PreviewWidget::freezeReferenceFrame()
{
    if (image_.isNull()) return false;
    referenceImage_ = image_.copy();
    if (referenceOverlayMode_ == ReferenceOverlayMode::Off) {
        referenceOverlayMode_ = ReferenceOverlayMode::Ghost;
    }
    update();
    return true;
}

void PreviewWidget::setReferenceImage(const QImage& image)
{
    referenceImage_ = image.copy();
    if (!referenceImage_.isNull() &&
        referenceOverlayMode_ == ReferenceOverlayMode::Off) {
        referenceOverlayMode_ = ReferenceOverlayMode::Ghost;
    }
    update();
}

void PreviewWidget::clearReferenceFrame()
{
    referenceImage_ = {};
    referenceOverlayMode_ = ReferenceOverlayMode::Off;
    update();
}

void PreviewWidget::setReferenceOverlayMode(
    ReferenceOverlayMode mode, double opacity)
{
    referenceOverlayMode_ = mode;
    referenceOverlayOpacity_ = std::clamp(opacity, 0.05, 1.0);
    update();
}

void PreviewWidget::setLunarReferenceOverlay(const QImage& image, bool enabled,
                                              double opacity,
                                              double referenceNorthClockwiseDegrees,
                                              double phasePercent,
                                              double ageDays,
                                              double subEarthLongitudeDegrees,
                                              double subEarthLatitudeDegrees)
{
    lunarReferenceImage_ = image.copy();
    lunarReferenceOverlayEnabled_ = enabled && !lunarReferenceImage_.isNull();
    lunarReferenceOverlayOpacity_ = std::clamp(opacity, 0.05, 0.95);
    lunarReferenceNorthClockwiseDegrees_ = referenceNorthClockwiseDegrees;
    lunarReferencePhasePercent_ = phasePercent;
    lunarReferenceAgeDays_ = ageDays;
    lunarSubEarthLongitudeDegrees_ = subEarthLongitudeDegrees;
    lunarSubEarthLatitudeDegrees_ = subEarthLatitudeDegrees;
    update();
}

void PreviewWidget::setLunarReferenceRegistrationTransform(
    double imageRotationClockwiseDegrees, bool mirrored, bool valid)
{
    lunarReferenceRegistrationValid_ = valid &&
        std::isfinite(imageRotationClockwiseDegrees);
    lunarReferenceRegistrationRotationDegrees_ =
        lunarReferenceRegistrationValid_ ? imageRotationClockwiseDegrees : 0.0;
    lunarReferenceRegistrationMirrored_ = mirrored;
    update();
}

void PreviewWidget::setFocusPeaking(bool enabled, int threshold)
{
    focusPeakingEnabled_ = enabled;
    focusPeakingThreshold_ = std::clamp(threshold, 5, 240);
    rebuildFocusPeakingSamples();
    update();
}

void PreviewWidget::setSaturationOverlayEnabled(bool enabled)
{
    saturationOverlayEnabled_ = enabled;
    update();
}

void PreviewWidget::setTransientMarker(
    double x, double y, double significanceSigma,
    std::uint64_t sequence, bool enabled)
{
    transientMarkerEnabled_ = enabled;
    transientMarkerX_ = x;
    transientMarkerY_ = y;
    transientMarkerSignificance_ = significanceSigma;
    transientMarkerSequence_ = sequence;
    update();
}

void PreviewWidget::setIsophoteOverlay(bool enabled, int levels)
{
    isophoteOverlayEnabled_ = enabled;
    isophoteLevels_ = std::clamp(levels, 2, 8);
    rebuildIsophoteSamples();
    update();
}

void PreviewWidget::setReticleMode(ReticleMode mode)
{
    reticleMode_ = mode;
    update();
}

void PreviewWidget::setReticleOpacity(double opacity)
{
    reticleOpacity_ = std::clamp(opacity, 0.05, 1.0);
    update();
}

void PreviewWidget::setStabilizationOffset(const QPointF& imagePixels)
{
    stabilizationOffsetImage_ = imagePixels;
    update();
}

void PreviewWidget::setScientificAnnotations(
    bool enabled, QString targetName, double angularDiameterArcseconds,
    double imageScaleArcsecondsPerPixel, double orientationDegrees,
    bool mirrorEast, bool showOutline, bool showCompass, bool showScaleBar,
    bool showPointLabels, std::vector<DetectedPointSource> pointSources)
{
    scientificAnnotationsEnabled_ = enabled;
    scientificTargetName_ = std::move(targetName);
    scientificAngularDiameterArcseconds_ = std::max(0.0, angularDiameterArcseconds);
    scientificImageScaleArcsecondsPerPixel_ =
        std::max(0.0, imageScaleArcsecondsPerPixel);
    scientificOrientationDegrees_ = orientationDegrees;
    scientificMirrorEast_ = mirrorEast;
    scientificShowOutline_ = showOutline;
    scientificShowCompass_ = showCompass;
    scientificShowScaleBar_ = showScaleBar;
    scientificShowPointLabels_ = showPointLabels;
    scientificPointSources_ = std::move(pointSources);
    update();
}

void PreviewWidget::setBodyOutlineSizing(bool useMeasuredOutline,
                                         double fixedDiameterPixels)
{
    useMeasuredBodyOutline_ = useMeasuredOutline;
    fixedBodyDiameterPixels_ = std::max(0.0, fixedDiameterPixels);
    update();
}

void PreviewWidget::setAdcOverlay(
    const QPointF& redMinusGreen, const QPointF& blueMinusGreen,
    bool valid, bool enabled)
{
    adcRedMinusGreen_ = redMinusGreen;
    adcBlueMinusGreen_ = blueMinusGreen;
    adcOverlayValid_ = valid;
    adcOverlayEnabled_ = enabled;
    update();
}

void PreviewWidget::setSpectrumTraceOverlay(
    SpectrumAxis axis, std::uint32_t center,
    std::uint32_t apertureWidth, bool enabled)
{
    spectrumTraceAxis_ = axis;
    spectrumTraceCenter_ = center;
    spectrumTraceApertureWidth_ = std::max<std::uint32_t>(1, apertureWidth);
    spectrumTraceEnabled_ = enabled;
    update();
}

void PreviewWidget::setIntensityProfileOverlay(
    SpectrumAxis axis, std::uint32_t center,
    std::uint32_t stripWidth, bool enabled)
{
    intensityProfileAxis_ = axis;
    intensityProfileCenter_ = center;
    intensityProfileWidth_ = std::max<std::uint32_t>(1, stripWidth);
    intensityProfileOverlayEnabled_ = enabled;
    update();
}

void PreviewWidget::rebuildDisplayImage()
{
    if (sourceImage_.isNull()) {
        image_ = {};
        focusPeakingSamples_.clear();
        isophoteSamples_.clear();
        return;
    }
    const bool neutralStf = std::abs(stfShadows_) < 0.0001 &&
                            std::abs(stfMidtones_ - 0.5) < 0.0001 &&
                            std::abs(stfHighlights_ - 1.0) < 0.0001;
    if (blackLevel_ == 0 && whiteLevel_ == 255 &&
        std::abs(gamma_ - 1.0) < 0.001 && neutralStf &&
        colorMapMode_ == ColorMapMode::Natural && !sharpeningEnabled_ &&
        !rgbAlignmentEnabled_ && !solarColorEnabled_ && !toneCurves_.curvesEnabled) {
        image_ = sourceImage_;
        rebuildFocusPeakingSamples();
        rebuildIsophoteSamples();
        return;
    }

    std::array<uchar, 256> lookup{};
    const double range = static_cast<double>(whiteLevel_ - blackLevel_);
    for (int value = 0; value < 256; ++value) {
        const double normalized = std::clamp((value - blackLevel_) / range, 0.0, 1.0);
        const double gammaAdjusted = std::pow(normalized, 1.0 / gamma_);
        const double clipped = std::clamp(
            (gammaAdjusted - stfShadows_) / (stfHighlights_ - stfShadows_),
            0.0, 1.0);
        lookup[static_cast<std::size_t>(value)] = static_cast<uchar>(std::lround(
            midtonesTransfer(stfMidtones_, clipped) * 255.0));
    }
    image_ = sourceImage_.convertToFormat(QImage::Format_RGB888);
    if (rgbAlignmentEnabled_) {
        ++rgbAlignmentFrameCounter_;
        if (rgbAlignmentFrameCounter_ == 1 || rgbAlignmentFrameCounter_ % 12 == 0) {
            const auto red = estimateChannelOffset(image_, 0);
            const auto blue = estimateChannelOffset(image_, 2);
            rgbRedMinusGreenOffset_ = red;
            rgbBlueMinusGreenOffset_ = blue;
        }
        alignRgbChannels(
            image_, rgbRedMinusGreenOffset_.toPoint(),
            rgbBlueMinusGreenOffset_.toPoint());
    }
    for (int y = 0; y < image_.height(); ++y) {
        auto* line = image_.scanLine(y);
        for (int x = 0; x < image_.width(); ++x) {
            const auto index = static_cast<std::size_t>(x) * 3U;
            line[index] = lookup[line[index]];
            line[index + 1U] = lookup[line[index + 1U]];
            line[index + 2U] = lookup[line[index + 2U]];
            if (solarColorEnabled_) {
                const auto color = solarColorLookup_[std::clamp(qGray(line[index],line[index+1U],line[index+2U]),0,255)];
                line[index]=static_cast<uchar>(qRed(color));line[index+1U]=static_cast<uchar>(qGreen(color));line[index+2U]=static_cast<uchar>(qBlue(color));
            } else if (colorMapMode_ != ColorMapMode::Natural) {
                const int luma = static_cast<int>(std::lround(
                    0.2126 * line[index] + 0.7152 * line[index + 1U] +
                    0.0722 * line[index + 2U]));
                const auto mapped = falseColor(colorMapMode_, luma);
                line[index] = mapped[0];
                line[index + 1U] = mapped[1];
                line[index + 2U] = mapped[2];
            }
        }
    }
    if (sharpeningEnabled_) {
        applyPreviewSharpening(image_, sharpeningAmount_, sharpeningRadius_);
    }
    image_ = applyDisplayTone(image_, toneCurves_);
    rebuildFocusPeakingSamples();
    rebuildIsophoteSamples();
}

void PreviewWidget::setToneCurves(const DisplayTone& tone)
{
    toneCurves_ = tone;
    toneCurves_.stfEnabled = false;
    rebuildDisplayImage();
    update();
}

void PreviewWidget::rebuildFocusPeakingSamples()
{
    focusPeakingSamples_.clear();
    if (!focusPeakingEnabled_ || image_.width() < 3 || image_.height() < 3) return;

    const QImage gray = image_.convertToFormat(QImage::Format_Grayscale8);
    const auto totalPixels = static_cast<double>(gray.width()) * gray.height();
    const int stride = std::max(
        1, static_cast<int>(std::ceil(std::sqrt(totalPixels / 18'000.0))));
    focusPeakingSamples_.reserve(2'000);
    for (int y = 1; y + 1 < gray.height(); y += stride) {
        const auto* previous = gray.constScanLine(y - 1);
        const auto* current = gray.constScanLine(y);
        const auto* next = gray.constScanLine(y + 1);
        for (int x = 1; x + 1 < gray.width(); x += stride) {
            const int horizontal = std::abs(static_cast<int>(current[x + 1]) -
                                            static_cast<int>(current[x - 1]));
            const int vertical = std::abs(static_cast<int>(next[x]) -
                                          static_cast<int>(previous[x]));
            if (horizontal + vertical >= focusPeakingThreshold_) {
                focusPeakingSamples_.emplace_back(x, y);
                if (focusPeakingSamples_.size() >= 18'000) return;
            }
        }
    }
}

void PreviewWidget::rebuildIsophoteSamples()
{
    isophoteSamples_.clear();
    if (!isophoteOverlayEnabled_ || image_.width() < 2 || image_.height() < 2) return;
    isophoteSamples_.resize(static_cast<std::size_t>(isophoteLevels_));
    const QImage gray = image_.convertToFormat(QImage::Format_Grayscale8);
    const auto totalPixels = static_cast<double>(gray.width()) * gray.height();
    const int stride = std::max(
        1, static_cast<int>(std::ceil(std::sqrt(totalPixels / 25'000.0))));
    for (int y = 0; y + stride < gray.height(); y += stride) {
        const auto* row = gray.constScanLine(y);
        const auto* nextRow = gray.constScanLine(y + stride);
        for (int x = 0; x + stride < gray.width(); x += stride) {
            const int value = row[x];
            const int right = row[x + stride];
            const int down = nextRow[x];
            for (int levelIndex = 0; levelIndex < isophoteLevels_; ++levelIndex) {
                const int level = 255 * (levelIndex + 1) / (isophoteLevels_ + 1);
                const bool horizontalCrossing =
                    (value < level && right >= level) ||
                    (value >= level && right < level);
                const bool verticalCrossing =
                    (value < level && down >= level) ||
                    (value >= level && down < level);
                if (horizontalCrossing || verticalCrossing) {
                    auto& samples = isophoteSamples_[
                        static_cast<std::size_t>(levelIndex)];
                    if (samples.size() < 8'000) samples.emplace_back(x, y);
                }
            }
        }
    }
}

void PreviewWidget::setRoiSelectionEnabled(bool enabled)
{
    roiSelectionEnabled_ = enabled;
    if (enabled) measurementMode_ = false;
    selectingRoi_ = false;
    setCursor(enabled ? Qt::CrossCursor : Qt::OpenHandCursor);
    update();
}

void PreviewWidget::setRoiSelectionHandler(RoiSelectionHandler handler)
{
    roiSelectionHandler_ = std::move(handler);
}

void PreviewWidget::setMeasurementMode(
    bool enabled, double imageScaleArcsecondsPerPixel,
    double orientationDegrees, bool mirrorEast)
{
    measurementMode_ = enabled;
    measurementImageScale_ = std::max(0.0, imageScaleArcsecondsPerPixel);
    measurementOrientation_ = orientationDegrees;
    measurementMirrorEast_ = mirrorEast;
    measuring_ = false;
    if (enabled) {
        roiSelectionEnabled_ = false;
        selectingRoi_ = false;
    }
    setCursor(enabled ? Qt::CrossCursor : Qt::OpenHandCursor);
    update();
}

void PreviewWidget::setMeasurementHandler(MeasurementHandler handler)
{
    measurementHandler_ = std::move(handler);
}

void PreviewWidget::clearMeasurement()
{
    measuring_ = false;
    measurementValid_ = false;
    measurementStart_ = {};
    measurementEnd_ = {};
    update();
}

void PreviewWidget::resetView()
{
    zoomFactor_ = 1.0;
    panOffset_ = {};
    panning_ = false;
    selectingRoi_ = false;
    measuring_ = false;
    setCursor((roiSelectionEnabled_ || measurementMode_)
                  ? Qt::CrossCursor : Qt::OpenHandCursor);
    update();
}

void PreviewWidget::setSolarColorization(bool enabled,const std::array<QRgb,256>& lookup)
{
    if(solarColorEnabled_==enabled&&solarColorLookup_==lookup)return;
    solarColorEnabled_=enabled;solarColorLookup_=lookup;rebuildDisplayImage();update();
}

QRectF PreviewWidget::imageTargetRect() const
{
    if (image_.isNull() || width() <= 0 || height() <= 0) return {};
    const double fitScale = std::min(
        static_cast<double>(width()) / image_.width(),
        static_cast<double>(height()) / image_.height());
    const double scale = fitScale * zoomFactor_;
    const QSizeF scaled(image_.width() * scale, image_.height() * scale);
    const QPointF topLeft(
        (width() - scaled.width()) * 0.5 + panOffset_.x() +
            stabilizationOffsetImage_.x() * scale,
        (height() - scaled.height()) * 0.5 + panOffset_.y() +
            stabilizationOffsetImage_.y() * scale);
    return {topLeft, scaled};
}

QPointF PreviewWidget::widgetToImage(const QPointF& position, bool clamp) const
{
    const auto target = imageTargetRect();
    if (target.isEmpty() || image_.isNull()) return {};
    QPointF result(
        (position.x() - target.left()) * image_.width() / target.width(),
        (position.y() - target.top()) * image_.height() / target.height());
    if (clamp) {
        result.setX(std::clamp(result.x(), 0.0,
                               std::max(0.0, image_.width() - 0.001)));
        result.setY(std::clamp(result.y(), 0.0,
                               std::max(0.0, image_.height() - 0.001)));
    }
    return result;
}

QString PreviewWidget::pixelDescription(const QPoint& pixel) const
{
    if (!latestFrame_ || !latestFrame_->data || pixel.x() < 0 || pixel.y() < 0 ||
        pixel.x() >= static_cast<int>(latestFrame_->descriptor.width) ||
        pixel.y() >= static_cast<int>(latestFrame_->descriptor.height)) {
        return tr("ADU —");
    }
    const auto& frame = *latestFrame_;
    const auto* source = reinterpret_cast<const std::uint8_t*>(frame.data->data());
    const auto row = static_cast<std::size_t>(pixel.y()) * frame.descriptor.strideBytes;
    const auto x = static_cast<std::size_t>(pixel.x());
    switch (frame.descriptor.pixelFormat) {
    case PixelFormat::Mono8:
    case PixelFormat::Raw8:
        return tr("ADU %1 / 255").arg(source[row + x]);
    case PixelFormat::Mono16:
    case PixelFormat::Raw16: {
        const auto offset = row + x * 2U;
        const auto value = static_cast<std::uint16_t>(source[offset]) |
                           (static_cast<std::uint16_t>(source[offset + 1U]) << 8U);
        return tr("ADU %1 / 65535").arg(value);
    }
    case PixelFormat::Rgb24:
    case PixelFormat::Bgr24: {
        const auto offset = row + x * 3U;
        const bool bgr = frame.descriptor.pixelFormat == PixelFormat::Bgr24;
        const auto red = source[offset + (bgr ? 2U : 0U)];
        const auto green = source[offset + 1U];
        const auto blue = source[offset + (bgr ? 0U : 2U)];
        return tr("ADU  R %1 · G %2 · B %3").arg(red).arg(green).arg(blue);
    }
    }
    return tr("ADU —");
}

void PreviewWidget::setAnalysisOverlay(
    double centroidX,
    double centroidY,
    double diameter,
    bool valid)
{
    centroidX_ = centroidX;
    centroidY_ = centroidY;
    diameter_ = diameter;
    hasAnalysisOverlay_ = valid;
    rebuildSolarRealtimeDetections();
    update();
}

void PreviewWidget::setBodyGeometryOverride(
    double centerX, double centerY, double diameter, bool valid,
    bool forceDiameter)
{
    bodyGeometryOverrideX_ = centerX;
    bodyGeometryOverrideY_ = centerY;
    bodyGeometryOverrideDiameter_ = std::max(0.0, diameter);
    bodyGeometryOverrideValid_ = valid && std::isfinite(centerX) &&
        std::isfinite(centerY) && std::isfinite(diameter) && diameter > 4.0;
    bodyGeometryOverrideForceDiameter_ =
        bodyGeometryOverrideValid_ && forceDiameter;
    update();
}

void PreviewWidget::setTuningOverlay(
    const QPointF& diskCenter, const QPointF& brightnessCentroid,
    double diskRadius, double score, bool valid, bool enabled)
{
    tuningDiskCenter_ = diskCenter;
    tuningBrightnessCentroid_ = brightnessCentroid;
    tuningDiskRadius_ = std::max(0.0, diskRadius);
    tuningScore_ = std::clamp(score, 0.0, 100.0);
    tuningOverlayValid_ = valid;
    tuningOverlayEnabled_ = enabled;
    update();
}

void PreviewWidget::setGuidingSearchOverlay(
    const QRectF& region, const QPointF& feature,
    bool featureValid, bool enabled)
{
    guidingSearchRegion_ = region;
    guidingFeaturePosition_ = feature;
    guidingFeatureValid_ = featureValid;
    guidingSearchOverlayEnabled_ = enabled;
    update();
}

void PreviewWidget::setSolarOverlay(const SolarOverlayState& state)
{
    solarOverlay_ = state;
    solarOverlay_.referenceOpacity = std::clamp(
        solarOverlay_.referenceOpacity, 0.0, 1.0);
    rebuildSolarRealtimeDetections(true);
    update();
}

void PreviewWidget::setCelestialOverlay(const CelestialOverlayState& state)
{
    celestialOverlay_ = state;
    update();
}

void PreviewWidget::setTargetPresentationSuppressed(bool suppressed)
{
    if (targetPresentationSuppressed_ == suppressed) return;
    targetPresentationSuppressed_ = suppressed;
    update();
}

void PreviewWidget::rebuildSolarRealtimeDetections(bool force)
{
    const bool needBright = solarOverlay_.enabled &&
        solarOverlay_.showRealtimeBrightRegion && solarOverlay_.goesThresholdExceeded;
    const bool needProminences = solarOverlay_.enabled &&
        (solarOverlay_.showProminences || solarOverlay_.showProminenceEruptions);
    if (!needBright) realtimeBrightRegion_.reset();
    if (!needProminences) {
        realtimeProminences_.clear();
        prominenceTracks_.clear();
    }
    if ((!needBright && !needProminences) || sourceImage_.isNull() ||
        !hasAnalysisOverlay_ || diameter_ < 32.0) {
        return;
    }
    if (!force && lastRealtimeSolarSequence_ != 0 &&
        sequence_ < lastRealtimeSolarSequence_ + 5) {
        return;
    }

    const double radius = diameter_ * 0.5;
    const QPointF center(centroidX_, centroidY_);
    const bool geometryJump = lastRealtimeSolarRadius_ > 0.0 &&
        (std::abs(radius - lastRealtimeSolarRadius_) > lastRealtimeSolarRadius_ * 0.08 ||
         std::hypot(center.x() - lastRealtimeSolarCenter_.x(),
                    center.y() - lastRealtimeSolarCenter_.y()) > radius * 0.08);
    if (geometryJump || (lastRealtimeSolarSequence_ != 0 &&
                         sequence_ < lastRealtimeSolarSequence_)) {
        prominenceTracks_.clear();
    }
    lastRealtimeSolarCenter_ = center;
    lastRealtimeSolarRadius_ = radius;
    lastRealtimeSolarSequence_ = sequence_;

    const QImage gray = sourceImage_.convertToFormat(QImage::Format_Grayscale8);
    const int width = gray.width();
    const int height = gray.height();
    const auto valueAt = [&](double x, double y) {
        const int ix = std::clamp(static_cast<int>(std::lround(x)), 0, width - 1);
        const int iy = std::clamp(static_cast<int>(std::lround(y)), 0, height - 1);
        return static_cast<double>(gray.constScanLine(iy)[ix]);
    };

    if (needBright) {
        constexpr int radialBins = 28;
        std::array<std::vector<double>, radialBins> radialValues;
        struct DiskSample { int x{}; int y{}; int bin{}; double value{}; };
        std::vector<DiskSample> samples;
        const int stride = std::max(1, static_cast<int>(std::ceil(radius / 180.0)));
        const int left = std::max(0, static_cast<int>(std::floor(center.x() - radius * 0.92)));
        const int right = std::min(width - 1, static_cast<int>(std::ceil(center.x() + radius * 0.92)));
        const int top = std::max(0, static_cast<int>(std::floor(center.y() - radius * 0.92)));
        const int bottom = std::min(height - 1, static_cast<int>(std::ceil(center.y() + radius * 0.92)));
        for (int y = top; y <= bottom; y += stride) {
            const auto* line = gray.constScanLine(y);
            for (int x = left; x <= right; x += stride) {
                const double normalizedRadius = std::hypot(
                    x - center.x(), y - center.y()) / radius;
                if (normalizedRadius > 0.90) continue;
                const int bin = std::clamp(static_cast<int>(
                    normalizedRadius * radialBins), 0, radialBins - 1);
                const double value = line[x];
                radialValues[static_cast<std::size_t>(bin)].push_back(value);
                samples.push_back({x, y, bin, value});
            }
        }
        std::array<double, radialBins> radialBaseline{};
        for (int bin = 0; bin < radialBins; ++bin) {
            radialBaseline[static_cast<std::size_t>(bin)] =
                robustMedian(std::move(radialValues[static_cast<std::size_t>(bin)]));
        }
        std::vector<double> residuals;
        residuals.reserve(samples.size());
        for (const auto& sample : samples) {
            residuals.push_back(sample.value -
                radialBaseline[static_cast<std::size_t>(sample.bin)]);
        }
        const double residualCenter = robustMedian(residuals);
        std::vector<double> deviations;
        deviations.reserve(residuals.size());
        for (const double residual : residuals) {
            deviations.push_back(std::abs(residual - residualCenter));
        }
        const double sigma = std::max(1.0, 1.4826 * robustMedian(std::move(deviations)));
        double bestSignal = -std::numeric_limits<double>::infinity();
        QPointF bestPosition = center;
        for (const auto& sample : samples) {
            double sum = 0.0;
            int count = 0;
            for (int dy = -2; dy <= 2; ++dy) {
                for (int dx = -2; dx <= 2; ++dx) {
                    const int x = sample.x + dx * stride;
                    const int y = sample.y + dy * stride;
                    if (x < 0 || y < 0 || x >= width || y >= height) continue;
                    const double normalizedRadius = std::hypot(
                        x - center.x(), y - center.y()) / radius;
                    if (normalizedRadius > 0.92) continue;
                    const int bin = std::clamp(static_cast<int>(
                        normalizedRadius * radialBins), 0, radialBins - 1);
                    sum += gray.constScanLine(y)[x] -
                        radialBaseline[static_cast<std::size_t>(bin)];
                    ++count;
                }
            }
            const double signal = count == 0 ? -1.0 : sum / count;
            if (signal > bestSignal) {
                bestSignal = signal;
                bestPosition = QPointF(sample.x, sample.y);
            }
        }
        if (std::isfinite(bestSignal)) {
            const double significance = (bestSignal - residualCenter) / sigma;
            if (significance < solarOverlay_.realtimeBrightSigma) {
                realtimeBrightRegion_.reset();
            } else {
            RealtimeSolarMarker marker;
            marker.normalizedPosition = QPointF(
                (bestPosition.x() - center.x()) / radius,
                (bestPosition.y() - center.y()) / radius);
            marker.radiusNormalized = 0.045;
            marker.significanceSigma = significance;
            marker.response = bestSignal;
            marker.label = tr("GOES %1 · %2 W/m² · 画面推测位置")
                .arg(solarOverlay_.goesFluxClass)
                .arg(solarOverlay_.goesFluxWattsPerSquareMeter, 0, 'e', 2);
            realtimeBrightRegion_ = std::move(marker);
            }
        }
    }

    if (needProminences) {
        constexpr int angularBins = 240;
        struct AngularSample {
            double response{};
            double radiusNormalized{1.02};
        };
        std::array<AngularSample, angularBins> profile{};
        const double radialStep = std::max(1.0, radius / 220.0);
        for (int bin = 0; bin < angularBins; ++bin) {
            const double angle = 2.0 * std::numbers::pi * bin / angularBins;
            const double cosine = std::cos(angle);
            const double sine = std::sin(angle);
            std::vector<double> background;
            for (double normalized = 1.20; normalized <= 1.30;
                 normalized += radialStep / radius) {
                const double x = center.x() + cosine * radius * normalized;
                const double y = center.y() + sine * radius * normalized;
                if (x >= 0 && y >= 0 && x < width && y < height) {
                    background.push_back(valueAt(x, y));
                }
            }
            const double backgroundLevel = robustMedian(std::move(background));
            for (double normalized = 1.01; normalized <= 1.18;
                 normalized += radialStep / radius) {
                const double x = center.x() + cosine * radius * normalized;
                const double y = center.y() + sine * radius * normalized;
                if (x < 0 || y < 0 || x >= width || y >= height) continue;
                const double response = valueAt(x, y) - backgroundLevel;
                if (response > profile[static_cast<std::size_t>(bin)].response) {
                    profile[static_cast<std::size_t>(bin)] = {response, normalized};
                }
            }
        }
        std::array<double, angularBins> smoothed{};
        for (int bin = 0; bin < angularBins; ++bin) {
            for (int offset = -2; offset <= 2; ++offset) {
                smoothed[static_cast<std::size_t>(bin)] += profile[
                    static_cast<std::size_t>((bin + offset + angularBins) % angularBins)].response;
            }
            smoothed[static_cast<std::size_t>(bin)] /= 5.0;
        }
        std::vector<double> responseValues(smoothed.begin(), smoothed.end());
        const double responseMedian = robustMedian(responseValues);
        std::vector<double> responseDeviations;
        responseDeviations.reserve(responseValues.size());
        for (const double response : responseValues) {
            responseDeviations.push_back(std::abs(response - responseMedian));
        }
        const double responseSigma = std::max(
            1.5, 1.4826 * robustMedian(std::move(responseDeviations)));
        std::vector<int> peaks;
        for (int bin = 0; bin < angularBins; ++bin) {
            const int previous = (bin + angularBins - 1) % angularBins;
            const int next = (bin + 1) % angularBins;
            if (smoothed[static_cast<std::size_t>(bin)] >=
                    responseMedian + solarOverlay_.prominenceSigma * responseSigma &&
                smoothed[static_cast<std::size_t>(bin)] >=
                    smoothed[static_cast<std::size_t>(previous)] &&
                smoothed[static_cast<std::size_t>(bin)] >
                    smoothed[static_cast<std::size_t>(next)]) {
                peaks.push_back(bin);
            }
        }
        std::ranges::sort(peaks, std::greater{}, [&](int bin) {
            return smoothed[static_cast<std::size_t>(bin)];
        });
        std::vector<int> selectedPeaks;
        for (const int peak : peaks) {
            const bool separated = std::ranges::all_of(selectedPeaks, [&](int existing) {
                const int difference = std::abs(peak - existing);
                return std::min(difference, angularBins - difference) >= 8;
            });
            if (separated) selectedPeaks.push_back(peak);
            if (selectedPeaks.size() >= 8) break;
        }

        realtimeProminences_.clear();
        int prominenceNumber = 0;
        std::vector<std::size_t> touchedTracks;
        for (const int peak : selectedPeaks) {
            const double radians = 2.0 * std::numbers::pi * peak / angularBins;
            const double angleDegrees = 360.0 * peak / angularBins;
            const double response = smoothed[static_cast<std::size_t>(peak)];
            const double normalizedHeight = std::max(
                0.0, profile[static_cast<std::size_t>(peak)].radiusNormalized - 1.0);
            std::size_t trackIndex = prominenceTracks_.size();
            double closest = 9.0;
            for (std::size_t index = 0; index < prominenceTracks_.size(); ++index) {
                if (std::ranges::find(touchedTracks, index) != touchedTracks.end()) continue;
                const double distance = angularDistanceDegrees(
                    angleDegrees, prominenceTracks_[index].angleDegrees);
                if (distance < closest) {
                    closest = distance;
                    trackIndex = index;
                }
            }
            if (trackIndex == prominenceTracks_.size()) {
                prominenceTracks_.push_back({angleDegrees, response, normalizedHeight,
                                             1, sequence_, sequence_});
            } else {
                auto& track = prominenceTracks_[trackIndex];
                const double growth = std::max(0.10,
                    solarOverlay_.prominenceEruptionGrowthPercent / 100.0);
                const bool mature = track.samples >= 5 &&
                    sequence_ >= track.firstSequence + 30;
                const bool responseBurst = response >=
                    std::max(track.responseBaseline * (1.0 + growth),
                             track.responseBaseline + 2.5 * responseSigma);
                const bool heightBurst = normalizedHeight >=
                    track.heightBaseline + std::max(0.012, track.heightBaseline * growth);
                const bool eruption = mature && responseBurst && heightBurst;
                const double alpha = eruption ? 0.03 : 0.12;
                track.angleDegrees = angleDegrees;
                track.responseBaseline = (1.0 - alpha) * track.responseBaseline +
                    alpha * response;
                track.heightBaseline = (1.0 - alpha) * track.heightBaseline +
                    alpha * normalizedHeight;
                ++track.samples;
                track.lastSequence = sequence_;
                RealtimeSolarMarker marker;
                marker.eruption = eruption;
                marker.normalizedPosition = QPointF(
                    std::cos(radians) * profile[static_cast<std::size_t>(peak)].radiusNormalized,
                    std::sin(radians) * profile[static_cast<std::size_t>(peak)].radiusNormalized);
                marker.radiusNormalized = 0.035;
                marker.significanceSigma = (response - responseMedian) / responseSigma;
                marker.response = response;
                marker.heightNormalized = normalizedHeight;
                marker.angleDegrees = angleDegrees;
                marker.label = eruption
                    ? tr("日珥爆发 P%1 · +%2%")
                          .arg(++prominenceNumber)
                          .arg(100.0 * (response / std::max(1.0, track.responseBaseline) - 1.0),
                               0, 'f', 0)
                    : tr("日珥 P%1 · %2σ")
                          .arg(++prominenceNumber)
                          .arg(marker.significanceSigma, 0, 'f', 1);
                realtimeProminences_.push_back(std::move(marker));
                touchedTracks.push_back(trackIndex);
                continue;
            }
            auto& markerTrack = prominenceTracks_.back();
            RealtimeSolarMarker marker;
            marker.normalizedPosition = QPointF(
                std::cos(radians) * profile[static_cast<std::size_t>(peak)].radiusNormalized,
                std::sin(radians) * profile[static_cast<std::size_t>(peak)].radiusNormalized);
            marker.radiusNormalized = 0.035;
            marker.significanceSigma = (response - responseMedian) / responseSigma;
            marker.response = response;
            marker.heightNormalized = normalizedHeight;
            marker.angleDegrees = angleDegrees;
            marker.label = tr("日珥 P%1 · %2σ")
                .arg(++prominenceNumber).arg(marker.significanceSigma, 0, 'f', 1);
            realtimeProminences_.push_back(std::move(marker));
            touchedTracks.push_back(prominenceTracks_.size() - 1);
            static_cast<void>(markerTrack);
        }
        std::erase_if(prominenceTracks_, [this](const auto& track) {
            return sequence_ > track.lastSequence + 300;
        });
    }
}

QImage PreviewWidget::exportPreview(const PreviewExportOptions& options)
{
    if (image_.isNull()) return {};
    QSize outputSize = image_.size();
    if (!options.maximumSize.isEmpty() &&
        (outputSize.width() > options.maximumSize.width() ||
         outputSize.height() > options.maximumSize.height())) {
        outputSize.scale(options.maximumSize, Qt::KeepAspectRatio);
    }
    QImage output(outputSize, QImage::Format_RGB32);
    if (output.isNull()) return {};
    output.fill(QColor("#06090d"));
    const double textScale = std::isfinite(options.annotationTextScale)
        ? std::clamp(options.annotationTextScale, .5, 2.5) : 1.0;
    const double strokeScale = std::isfinite(options.annotationStrokeScale)
        ? std::clamp(options.annotationStrokeScale, .5, 3.0) : 1.0;
    PreviewScenePainter painter(&output, textScale, strokeScale);
    painter.setFont(font());
    QRectF target(QPointF{}, QSizeF(outputSize));
    if (options.followView && width() > 0 && height() > 0) {
        // Preserve the preview's pan/crop exactly within a letterboxed viewport.
        // Rasterize from image_, rather than magnifying a screen-sized grab().
        const qreal scale = std::min(outputSize.width() / qreal(width()),
                                     outputSize.height() / qreal(height()));
        const QPointF offset((outputSize.width() - width() * scale) * 0.5,
                             (outputSize.height() - height() * scale) * 0.5);
        const auto current = imageTargetRect();
        target = QRectF(offset + current.topLeft() * scale,
                        current.size() * scale);
        painter.setClipRect(QRectF(offset, QSizeF(size()) * scale));
    }
    painter.scale(textScale, textScale);
    paintScene(painter, QRectF(QPointF{}, QSizeF(outputSize) / textScale),
        QRectF(target.topLeft() / textScale, target.size() / textScale), options, false);
    return output;
}

void PreviewWidget::paintEvent(QPaintEvent* event)
{
    static_cast<void>(event);
    PreviewScenePainter painter(this);
    paintScene(painter, rect(), imageTargetRect(), PreviewExportOptions{}, true);
}

void PreviewWidget::paintScene(PreviewScenePainter& painter, const QRectF& viewportRect,
                              const QRectF& target,
                              const PreviewExportOptions& options,
                              bool interactive)
{
    const auto allowed = [&options](PreviewExportLayer layer) {
        return options.includes(layer);
    };
    // Local export state only: no temporary changes to main-preview controls,
    // and an OBS redraw must never replace the clickable lunar-label hit map.
    std::vector<LunarFeatureHitRegion> exportHitRegions;
    auto& hitRegions = interactive
        ? this->lunarFeatureHitRegions_ : exportHitRegions;
    hitRegions.clear();
    auto solar = this->solarOverlay_;
    solar.showGrid &= allowed(PreviewExportLayer::CoordinateGrid);
    solar.showRotationAxis &= allowed(PreviewExportLayer::AxisCompass);
    solar.showActiveRegions &= allowed(PreviewExportLayer::SolarActiveRegions);
    solar.showFlares &= allowed(PreviewExportLayer::SolarFlares);
    solar.showRealtimeBrightRegion &= allowed(PreviewExportLayer::SolarBrightRegion);
    solar.showProminences &= allowed(PreviewExportLayer::SolarProminences);
    solar.showProminenceEruptions &= allowed(PreviewExportLayer::SolarEruptions);
    solar.showCalibrationMatches &= allowed(PreviewExportLayer::CalibrationMatches);
    solar.referenceOverlayEnabled &= allowed(PreviewExportLayer::ReferenceImages);
    auto celestial = this->celestialOverlay_;
    celestial.showCoordinateGrid &= allowed(PreviewExportLayer::CoordinateGrid);
    celestial.showPlanetAxis &= allowed(PreviewExportLayer::AxisCompass);
    celestial.showLunarGrid &= allowed(PreviewExportLayer::CoordinateGrid);
    celestial.showIceGiantGrid &= allowed(PreviewExportLayer::CoordinateGrid);
    celestial.showLunarFeatures &= allowed(PreviewExportLayer::LunarFeatures);
    celestial.showCatalogStars &= allowed(PreviewExportLayer::CatalogStars);
    celestial.showDeepSky &= allowed(PreviewExportLayer::DeepSky);
    celestial.showSatellites &= allowed(PreviewExportLayer::Satellites);
    celestial.showTargetNavigator &= allowed(PreviewExportLayer::TargetNavigator);
    celestial.showLinkedCameraFootprint &= allowed(PreviewExportLayer::LinkedCameraFootprint);
    celestial.showInnerPlanetPhase &= allowed(PreviewExportLayer::PlanetDetails);
    celestial.showLunarPhase &= allowed(PreviewExportLayer::PlanetDetails);
    celestial.showMarsFeatures &= allowed(PreviewExportLayer::PlanetDetails);
    celestial.showJupiterBands &= allowed(PreviewExportLayer::PlanetDetails);
    celestial.showJupiterRedSpot &= allowed(PreviewExportLayer::PlanetDetails);
    celestial.showSaturnRings &= allowed(PreviewExportLayer::PlanetDetails);
    const bool lunarReferenceEnabled = this->lunarReferenceOverlayEnabled_ &&
        allowed(PreviewExportLayer::ReferenceImages);
    const double densityViewZoom = options.followView ? this->zoomFactor_ : 1.0;
    painter.fillRect(viewportRect, QColor("#06090d"));

    if (image_.isNull()) {
        painter.setPen(QColor("#607080"));
        painter.drawText(viewportRect, Qt::AlignCenter,
                         tr("尚无图像\n连接相机或打开录像后开始预览"));
        return;
    }

    const qreal displayScaleX = target.width() / image_.width();
    const qreal displayScaleY = target.height() / image_.height();
    const QRectF fixedOverlayTarget = options.followView ? target.translated(
        -stabilizationOffsetImage_.x() * displayScaleX,
        -stabilizationOffsetImage_.y() * displayScaleY) : target;
    painter.setRenderHint(QPainter::SmoothPixmapTransform, !interactive);
    const bool referenceReady = allowed(PreviewExportLayer::ReferenceImages) && !referenceImage_.isNull() &&
                                referenceOverlayMode_ != ReferenceOverlayMode::Off;
    if (referenceReady && referenceOverlayMode_ == ReferenceOverlayMode::Blink &&
        ((QDateTime::currentMSecsSinceEpoch() / 650) % 2 == 0)) {
        painter.drawImage(target, referenceImage_);
    } else {
        painter.drawImage(target, applyDisplayTone(image_, options.visitorTone));
        if (referenceReady && referenceOverlayMode_ == ReferenceOverlayMode::Ghost) {
            painter.save();
            painter.setOpacity(referenceOverlayOpacity_);
            painter.drawImage(target, referenceImage_);
            painter.restore();
        } else if (referenceReady &&
                   referenceOverlayMode_ == ReferenceOverlayMode::Difference) {
            painter.save();
            painter.setCompositionMode(QPainter::CompositionMode_Difference);
            painter.setOpacity(referenceOverlayOpacity_);
            painter.drawImage(target, referenceImage_);
            painter.restore();
        }
    }

    if (allowed(PreviewExportLayer::Guiding) && guidingSearchOverlayEnabled_ && guidingSearchRegion_.isValid()) {
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing, false);
        QPen regionPen(QColor("#57d6ff"), 1.5, Qt::DashLine);
        regionPen.setCosmetic(true);
        painter.setPen(regionPen);
        painter.setBrush(QColor(40, 180, 230, 18));
        const QRectF displayedRegion(
            target.left() + guidingSearchRegion_.left() * displayScaleX,
            target.top() + guidingSearchRegion_.top() * displayScaleY,
            guidingSearchRegion_.width() * displayScaleX,
            guidingSearchRegion_.height() * displayScaleY);
        painter.drawRect(displayedRegion);
        painter.setPen(QColor("#8ce5ff"));
        painter.drawText(displayedRegion.adjusted(4, 3, -4, -3),
                         Qt::AlignLeft | Qt::AlignTop,
                         tr("导星局部搜索区"));
        if (guidingFeatureValid_) {
            const QPointF point(
                target.left() + guidingFeaturePosition_.x() * displayScaleX,
                target.top() + guidingFeaturePosition_.y() * displayScaleY);
            painter.setPen(QPen(QColor("#ffd45a"), 1.5));
            painter.drawEllipse(point, 6.0, 6.0);
            painter.drawLine(point + QPointF(-10.0, 0.0),
                             point + QPointF(10.0, 0.0));
            painter.drawLine(point + QPointF(0.0, -10.0),
                             point + QPointF(0.0, 10.0));
        }
        painter.restore();
    }

    if (allowed(PreviewExportLayer::Tuning) && tuningOverlayEnabled_ && tuningOverlayValid_) {
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing, true);
        const QPointF diskCenter(
            target.left() + tuningDiskCenter_.x() * displayScaleX,
            target.top() + tuningDiskCenter_.y() * displayScaleY);
        const QPointF brightnessCenter(
            target.left() + tuningBrightnessCentroid_.x() * displayScaleX,
            target.top() + tuningBrightnessCentroid_.y() * displayScaleY);
        const qreal markerRadius = std::clamp<qreal>(
            tuningDiskRadius_ * 0.035 * (displayScaleX + displayScaleY) * 0.5,
            7.0, 18.0);
        QPen centerPen(QColor("#55d8ef"), 1.6);
        centerPen.setCosmetic(true);
        painter.setPen(centerPen);
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(diskCenter, markerRadius, markerRadius);
        painter.drawLine(diskCenter + QPointF(-markerRadius - 4.0, 0.0),
                         diskCenter + QPointF(markerRadius + 4.0, 0.0));
        painter.drawLine(diskCenter + QPointF(0.0, -markerRadius - 4.0),
                         diskCenter + QPointF(0.0, markerRadius + 4.0));

        QPen centroidPen(QColor("#ff78cf"), 2.0);
        centroidPen.setCosmetic(true);
        painter.setPen(centroidPen);
        painter.drawLine(diskCenter, brightnessCenter);
        painter.drawEllipse(brightnessCenter, markerRadius * 0.72,
                            markerRadius * 0.72);
        painter.drawLine(brightnessCenter + QPointF(-markerRadius, 0.0),
                         brightnessCenter + QPointF(markerRadius, 0.0));
        painter.drawLine(brightnessCenter + QPointF(0.0, -markerRadius),
                         brightnessCenter + QPointF(0.0, markerRadius));

        const QString labelText = tr("亮度重心 · 调谐度 %1%")
                                      .arg(tuningScore_, 0, 'f', 1);
        const QFontMetrics metrics(painter.font());
        const int labelWidth = metrics.horizontalAdvance(labelText) + 12;
        QRectF label(brightnessCenter.x() + markerRadius + 5.0,
                     brightnessCenter.y() - 12.0, labelWidth, 24.0);
        if (label.right() > fixedOverlayTarget.right() - 4.0) {
            label.moveLeft(brightnessCenter.x() - markerRadius - labelWidth - 5.0);
        }
        if (label.top() < fixedOverlayTarget.top() + 4.0) {
            label.moveTop(brightnessCenter.y() + markerRadius + 5.0);
        }
        painter.fillRect(label, QColor(0, 0, 0, 170));
        painter.setPen(QColor("#ff9bdd"));
        painter.drawText(label.adjusted(6, 0, -4, 0), Qt::AlignVCenter,
                         labelText);
        painter.setPen(QColor("#8cecff"));
        painter.drawText(QRectF(diskCenter.x() + markerRadius + 5.0,
                                diskCenter.y() + 4.0, 90.0, 20.0),
                         Qt::AlignVCenter, tr("圆面中心"));
        painter.restore();
    }

    const double measuredBodyDiameter = bodyGeometryOverrideValid_
        ? bodyGeometryOverrideDiameter_ : diameter_;
    const bool measuredBodyAvailable = bodyGeometryOverrideValid_ ||
                                       hasAnalysisOverlay_;
    const bool useCalibratedDiameter = bodyGeometryOverrideValid_ &&
                                       bodyGeometryOverrideForceDiameter_;
    const double bodyDiameterPixels = useCalibratedDiameter
        ? bodyGeometryOverrideDiameter_
        : useMeasuredBodyOutline_ ? measuredBodyDiameter
                                  : fixedBodyDiameterPixels_;
    const bool bodyOutlineAvailable = useCalibratedDiameter
        ? bodyDiameterPixels > 4.0
        : useMeasuredBodyOutline_
            ? measuredBodyAvailable && bodyDiameterPixels > 4.0
            : bodyDiameterPixels > 4.0;
    const double bodyCenterX = bodyGeometryOverrideValid_
        ? bodyGeometryOverrideX_
        : hasAnalysisOverlay_ ? centroidX_ : image_.width() * 0.5;
    const double bodyCenterY = bodyGeometryOverrideValid_
        ? bodyGeometryOverrideY_
        : hasAnalysisOverlay_ ? centroidY_ : image_.height() * 0.5;

    // A solved target outside the real camera field must be represented only by
    // the edge navigator. In particular, do not let a coincidental bright disk
    // resurrect the selected Sun's grid, outline or live markers.
    if (solar.enabled && !targetPresentationSuppressed_ &&
        bodyOutlineAvailable) {
        const QPointF solarCenter(
            target.left() + bodyCenterX * displayScaleX,
            target.top() + bodyCenterY * displayScaleY);
        const qreal solarRadiusX = bodyDiameterPixels * 0.5 * displayScaleX;
        const qreal solarRadiusY = bodyDiameterPixels * 0.5 * displayScaleY;
        const qreal solarRadius = (solarRadiusX + solarRadiusY) * 0.5;
        const QRectF solarRect(solarCenter.x() - solarRadiusX,
                               solarCenter.y() - solarRadiusY,
                               solarRadiusX * 2.0, solarRadiusY * 2.0);

        if (solar.referenceOverlayEnabled &&
            !solar.referenceDiskImage.isNull()) {
            painter.save();
            // Clip only to the camera preview. Deliberately do not apply a
            // solar-disc mask: EUV off-limb loops, prominences and coronagraph
            // structure outside the photosphere are part of the reference.
            painter.setClipRect(target);
            painter.setOpacity(solar.referenceOpacity);
            // Official full-disc products have their own north-up rotation.
            // Always map that axis to the current manually or automatically
            // calibrated local north angle; previously manual changes were
            // ignored unless a feature registration happened to be valid.
            painter.translate(solarCenter);
            painter.rotate(solar.northClockwiseDegrees -
                           solar.referenceSourceNorthClockwiseDegrees);
            if (solar.mirrorEast) painter.scale(-1.0, 1.0);
            painter.translate(-solarCenter);
            const double sourceRadius = solar.referenceSolarRadiusPixels > 0.0
                ? solar.referenceSolarRadiusPixels
                : std::min(solar.referenceDiskImage.width(),
                           solar.referenceDiskImage.height()) * 0.5;
            const QPointF sourceCenter =
                solar.referenceSolarCenterPixels.isNull()
                    ? QPointF(solar.referenceDiskImage.width() * 0.5,
                              solar.referenceDiskImage.height() * 0.5)
                    : solar.referenceSolarCenterPixels;
            const double referenceScaleX = solarRadiusX / sourceRadius;
            const double referenceScaleY = solarRadiusY / sourceRadius;
            const QRectF completeReferenceRect(
                solarCenter.x() - sourceCenter.x() * referenceScaleX,
                solarCenter.y() - sourceCenter.y() * referenceScaleY,
                solar.referenceDiskImage.width() * referenceScaleX,
                solar.referenceDiskImage.height() * referenceScaleY);
            painter.drawImage(completeReferenceRect,
                              solar.referenceDiskImage);
            painter.restore();
        }

        if (solar.showCalibrationMatches &&
            !solar.calibrationMatches.empty()) {
            painter.save();
            painter.setClipRect(target);
            painter.setFont(QFont(painter.font().family(), 8));
            const auto toScreen = [&](const QPointF& normalized) {
                return solarCenter + QPointF(normalized.x() * solarRadiusX,
                                             normalized.y() * solarRadiusY);
            };
            for (const auto& match : solar.calibrationMatches) {
                const auto local = toScreen(match.localNormalized);
                const auto predicted = toScreen(match.referenceMappedNormalized);
                const QColor anchorColor = match.prominence
                    ? QColor(255, 209, 102, 235) : QColor(84, 238, 184, 235);
                painter.setBrush(Qt::NoBrush);
                painter.setPen(QPen(QColor(218, 112, 255, 190), 1.0, Qt::DashLine));
                painter.drawLine(local, predicted);
                painter.drawLine(predicted + QPointF(-4, -4),
                                 predicted + QPointF(4, 4));
                painter.drawLine(predicted + QPointF(-4, 4),
                                 predicted + QPointF(4, -4));
                painter.setPen(QPen(anchorColor, 1.8));
                painter.drawEllipse(local, 5.0, 5.0);
                painter.drawLine(local + QPointF(-8, 0), local + QPointF(8, 0));
                painter.drawLine(local + QPointF(0, -8), local + QPointF(0, 8));
                painter.fillRect(QRectF(local.x() + 7, local.y() - 11, 38, 18),
                                 QColor(0, 0, 0, 165));
                painter.setPen(anchorColor.lighter(120));
                painter.drawText(QRectF(local.x() + 10, local.y() - 11, 34, 18),
                                 Qt::AlignVCenter, match.label);
            }
            painter.restore();
        }

        const double angle = solar.northClockwiseDegrees *
            std::numbers::pi / 180.0;
        const QPointF north(std::sin(angle), -std::cos(angle));
        const double eastSign = solar.mirrorEast ? -1.0 : 1.0;
        const QPointF east(std::cos(angle) * eastSign,
                           std::sin(angle) * eastSign);
        const double b0 = solar.observerLatitudeB0Degrees *
            std::numbers::pi / 180.0;
        const auto projectSolar = [&](double latitudeDegrees,
                                      double longitudeDegrees)
            -> std::optional<QPointF> {
            const double latitude = latitudeDegrees * std::numbers::pi / 180.0;
            const double longitude = longitudeDegrees * std::numbers::pi / 180.0;
            const double x = std::cos(latitude) * std::sin(longitude);
            const double y = std::sin(latitude) * std::cos(b0) -
                std::cos(latitude) * std::cos(longitude) * std::sin(b0);
            const double visible = std::sin(latitude) * std::sin(b0) +
                std::cos(latitude) * std::cos(longitude) * std::cos(b0);
            if (visible < 0.0) {
                return std::nullopt;
            }
            return solarCenter + east * (x * solarRadius) +
                north * (y * solarRadius);
        };
        const auto drawCoordinateCurve = [&](bool latitudeCurve, double fixedDegrees) {
            QPainterPath path;
            bool active = false;
            for (int sample = -90; sample <= 90; sample += 2) {
                const auto point = latitudeCurve
                    ? projectSolar(fixedDegrees, static_cast<double>(sample))
                    : projectSolar(static_cast<double>(sample), fixedDegrees);
                if (!point) {
                    active = false;
                    continue;
                }
                if (active) path.lineTo(*point);
                else path.moveTo(*point);
                active = true;
            }
            painter.drawPath(path);
        };

        if (solar.showGrid) {
            painter.save();
            painter.setClipRect(target);
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(QColor(80, 220, 255, 145), 1.0, Qt::DashLine));
            for (const int latitude : {-60, -30, 0, 30, 60}) {
                drawCoordinateCurve(true, latitude);
            }
            for (const int longitude : {-60, -30, 0, 30, 60}) {
                drawCoordinateCurve(false, longitude);
            }
            painter.setPen(QPen(QColor(80, 220, 255, 205), 1.2));
            if (allowed(PreviewExportLayer::BodyOutline)) painter.drawEllipse(solarRect);
            if (solar.showCoordinateLabels) {
                painter.setFont(QFont(painter.font().family(), 8));
                painter.setPen(QColor(145, 236, 255));
                for (const int latitude : {-60, -30, 0, 30, 60}) {
                    if (const auto point = projectSolar(latitude, 60.0)) {
                        painter.drawText(QRectF(point->x() + 3, point->y() - 9, 45, 18),
                                         QStringLiteral("%1°").arg(latitude));
                    }
                }
                for (const int longitude : {-60, -30, 30, 60}) {
                    if (const auto point = projectSolar(-55.0, longitude)) {
                        painter.drawText(QRectF(point->x() - 16, point->y() + 2, 45, 18),
                                         longitude < 0
                                             ? QStringLiteral("E%1").arg(-longitude)
                                             : QStringLiteral("W%1").arg(longitude));
                    }
                }
            }
            painter.restore();
        }

        if (solar.showRotationAxis) {
            painter.setPen(QPen(QColor(255, 216, 94, 220), 1.6));
            const auto northTip = solarCenter + north * solarRadius * 1.08;
            const auto southTip = solarCenter - north * solarRadius * 1.08;
            painter.drawLine(southTip, northTip);
            painter.drawText(QRectF(northTip.x() - 10, northTip.y() - 20, 20, 18),
                             Qt::AlignCenter, QStringLiteral("N"));
            painter.drawText(QRectF(southTip.x() - 10, southTip.y() + 2, 20, 18),
                             Qt::AlignCenter, QStringLiteral("S"));
        }

        for (const auto& feature : solar.features) {
            if ((feature.flare && !solar.showFlares) ||
                (!feature.flare && !solar.showActiveRegions)) {
                continue;
            }
            const auto point = projectSolar(
                feature.latitudeDegrees, feature.longitudeDegrees);
            if (!point) {
                continue;
            }
            const QColor color = feature.flare
                ? QColor(255, 77, 70, 245) : QColor(255, 176, 60, 235);
            const qreal markerRadius = feature.flare
                ? 9.0 + 2.0 * std::abs(std::sin(QDateTime::currentMSecsSinceEpoch() / 180.0))
                : 7.0;
            painter.setPen(QPen(color, feature.flare ? 2.2 : 1.5));
            painter.setBrush(Qt::NoBrush);
            painter.drawEllipse(*point, markerRadius, markerRadius);
            painter.drawLine(*point + QPointF(-markerRadius - 4, 0),
                             *point + QPointF(markerRadius + 4, 0));
            painter.drawLine(*point + QPointF(0, -markerRadius - 4),
                             *point + QPointF(0, markerRadius + 4));
            const QRectF label(point->x() + markerRadius + 6,
                               point->y() - 11, 160, 22);
            painter.fillRect(label, QColor(0, 0, 0, 175));
            painter.setPen(color.lighter(125));
            painter.drawText(label.adjusted(5, 0, -3, 0),
                             Qt::AlignVCenter, feature.label);
        }

        if (solar.showRealtimeBrightRegion &&
            solar.goesThresholdExceeded && realtimeBrightRegion_) {
            const auto& marker = *realtimeBrightRegion_;
            const QPointF point = solarCenter + QPointF(
                marker.normalizedPosition.x() * solarRadiusX,
                marker.normalizedPosition.y() * solarRadiusY);
            const qreal markerRadius = std::clamp<qreal>(
                marker.radiusNormalized * solarRadius, 10.0, 28.0);
            const QColor color(255, 76, 196, 245);
            painter.save();
            painter.setClipRect(target);
            painter.setBrush(QColor(255, 76, 196, 28));
            painter.setPen(QPen(color, 2.2));
            painter.drawEllipse(point, markerRadius, markerRadius);
            painter.drawEllipse(point, markerRadius * 0.55, markerRadius * 0.55);
            painter.drawLine(point + QPointF(-markerRadius - 4, 0),
                             point + QPointF(markerRadius + 4, 0));
            painter.drawLine(point + QPointF(0, -markerRadius - 4),
                             point + QPointF(0, markerRadius + 4));
            QRectF label(point.x() + markerRadius + 6, point.y() - 12, 285, 24);
            if (label.right() > target.right()) {
                label.moveRight(point.x() - markerRadius - 6);
            }
            painter.fillRect(label, QColor(0, 0, 0, 188));
            painter.setPen(color.lighter(125));
            painter.drawText(label.adjusted(5, 0, -3, 0),
                             Qt::AlignVCenter, marker.label);
            painter.restore();
        }

        if (!realtimeProminences_.empty()) {
            painter.save();
            painter.setClipRect(target);
            for (const auto& marker : realtimeProminences_) {
                const bool showOrdinary = solar.showProminences;
                const bool showEruption = marker.eruption &&
                    solar.showProminenceEruptions;
                if (!showOrdinary && !showEruption) continue;
                const QPointF point = solarCenter + QPointF(
                    marker.normalizedPosition.x() * solarRadiusX,
                    marker.normalizedPosition.y() * solarRadiusY);
                const QColor color = showEruption
                    ? QColor(255, 72, 72, 245) : QColor(90, 235, 255, 235);
                const qreal baseRadius = std::clamp<qreal>(
                    marker.radiusNormalized * solarRadius, 7.0, 20.0);
                const qreal pulse = showEruption
                    ? 3.0 * std::abs(std::sin(
                          QDateTime::currentMSecsSinceEpoch() / 220.0)) : 0.0;
                painter.setBrush(Qt::NoBrush);
                painter.setPen(QPen(color, showEruption ? 2.4 : 1.6));
                painter.drawEllipse(point, baseRadius + pulse, baseRadius + pulse);
                if (showEruption) {
                    painter.drawEllipse(point, baseRadius * 1.55 + pulse,
                                        baseRadius * 1.55 + pulse);
                }
                painter.drawLine(point + QPointF(-baseRadius - 3, 0),
                                 point + QPointF(baseRadius + 3, 0));
                painter.drawLine(point + QPointF(0, -baseRadius - 3),
                                 point + QPointF(0, baseRadius + 3));
                QRectF label(point.x() + baseRadius + 5, point.y() - 10, 175, 21);
                if (label.right() > target.right()) {
                    label.moveRight(point.x() - baseRadius - 5);
                }
                painter.fillRect(label, QColor(0, 0, 0, 178));
                painter.setPen(color.lighter(120));
                painter.drawText(label.adjusted(4, 0, -2, 0),
                                 Qt::AlignVCenter, marker.label);
            }
            painter.restore();
        }

        if (allowed(PreviewExportLayer::FrameInfo)) {
        const QString solarInfo = tr("太阳 B0 %1° · L0 %2° · 北向 %3°")
            .arg(solar.observerLatitudeB0Degrees, 0, 'f', 2)
            .arg(solar.centralMeridianL0Degrees, 0, 'f', 2)
            .arg(solar.northClockwiseDegrees, 0, 'f', 1);
        const QRectF solarInfoRect(solarRect.left(), solarRect.bottom() + 6,
                                   std::min<qreal>(360.0, target.right() - solarRect.left()), 23);
        painter.fillRect(solarInfoRect, QColor(0, 0, 0, 165));
        painter.setPen(QColor(145, 236, 255));
        painter.drawText(solarInfoRect.adjusted(6, 0, -3, 0),
                         Qt::AlignVCenter, solarInfo);
        }
    }

    if (allowed(PreviewExportLayer::MeasurementTools) && spectrumTraceEnabled_) {
        painter.setPen(QPen(QColor(185, 120, 255, 210), 1, Qt::DashLine));
        painter.setBrush(QColor(145, 80, 230, 38));
        if (spectrumTraceAxis_ == SpectrumAxis::Horizontal) {
            const double center = spectrumTraceCenter_ == 0
                ? image_.height() * 0.5 : spectrumTraceCenter_;
            const double top = center - spectrumTraceApertureWidth_ * 0.5;
            painter.drawRect(QRectF(
                target.left(), target.top() + top * displayScaleY,
                target.width(), spectrumTraceApertureWidth_ * displayScaleY));
        } else {
            const double center = spectrumTraceCenter_ == 0
                ? image_.width() * 0.5 : spectrumTraceCenter_;
            const double left = center - spectrumTraceApertureWidth_ * 0.5;
            painter.drawRect(QRectF(
                target.left() + left * displayScaleX, target.top(),
                spectrumTraceApertureWidth_ * displayScaleX, target.height()));
        }
    }


    if (allowed(PreviewExportLayer::MeasurementTools) && intensityProfileOverlayEnabled_) {
        painter.setPen(QPen(QColor(255, 209, 102, 220), 1, Qt::DashLine));
        painter.setBrush(QColor(255, 209, 102, 30));
        if (intensityProfileAxis_ == SpectrumAxis::Horizontal) {
            const double center = intensityProfileCenter_ == 0
                ? image_.height() * 0.5 : intensityProfileCenter_;
            painter.drawRect(QRectF(
                target.left(), target.top() +
                    (center - intensityProfileWidth_ * 0.5) * displayScaleY,
                target.width(), intensityProfileWidth_ * displayScaleY));
        } else {
            const double center = intensityProfileCenter_ == 0
                ? image_.width() * 0.5 : intensityProfileCenter_;
            painter.drawRect(QRectF(
                target.left() +
                    (center - intensityProfileWidth_ * 0.5) * displayScaleX,
                target.top(), intensityProfileWidth_ * displayScaleX,
                target.height()));
        }
    }

    if (allowed(PreviewExportLayer::AnalysisAids) && saturationOverlayEnabled_ && !saturatedSamples_.empty()) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(255, 55, 75, 150));
        const qreal scaleX = target.width() / image_.width();
        const qreal scaleY = target.height() / image_.height();
        const qreal markerWidth = std::max<qreal>(2.0, saturationSampleStride_ * scaleX);
        const qreal markerHeight = std::max<qreal>(2.0, saturationSampleStride_ * scaleY);
        for (const auto& sample : saturatedSamples_) {
            painter.drawRect(QRectF(
                target.left() + sample.x() * scaleX,
                target.top() + sample.y() * scaleY,
                markerWidth,
                markerHeight));
        }
    }

    if (allowed(PreviewExportLayer::AnalysisAids) && focusPeakingEnabled_ && !focusPeakingSamples_.empty()) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(60, 238, 220, 210));
        const qreal markerWidth = std::max<qreal>(1.5, displayScaleX * 1.6);
        const qreal markerHeight = std::max<qreal>(1.5, displayScaleY * 1.6);
        for (const auto& sample : focusPeakingSamples_) {
            painter.drawRect(QRectF(
                target.left() + sample.x() * displayScaleX,
                target.top() + sample.y() * displayScaleY,
                markerWidth, markerHeight));
        }
    }

    if (allowed(PreviewExportLayer::AnalysisAids) && isophoteOverlayEnabled_) {
        painter.setBrush(Qt::NoBrush);
        for (std::size_t level = 0; level < isophoteSamples_.size(); ++level) {
            painter.setPen(QPen(QColor::fromHsv(
                static_cast<int>((35 + level * 255 /
                    std::max<std::size_t>(1, isophoteSamples_.size())) % 360),
                175, 255, 200), 1.0));
            for (const auto& sample : isophoteSamples_[level]) {
                painter.drawPoint(QPointF(
                    target.left() + sample.x() * displayScaleX,
                    target.top() + sample.y() * displayScaleY));
            }
        }
    }

    if (allowed(PreviewExportLayer::Reticle) && reticleMode_ != ReticleMode::None) {
        const auto alpha = static_cast<int>(std::lround(reticleOpacity_ * 255.0));
        painter.setPen(QPen(QColor(73, 213, 197, alpha), 1));
        painter.setBrush(Qt::NoBrush);
        const auto drawCrosshair = [&] {
            painter.drawLine(QPointF(fixedOverlayTarget.center().x(), fixedOverlayTarget.top()),
                             QPointF(fixedOverlayTarget.center().x(), fixedOverlayTarget.bottom()));
            painter.drawLine(QPointF(fixedOverlayTarget.left(), fixedOverlayTarget.center().y()),
                             QPointF(fixedOverlayTarget.right(), fixedOverlayTarget.center().y()));
        };
        if (reticleMode_ == ReticleMode::Crosshair ||
            reticleMode_ == ReticleMode::ConcentricCircles ||
            reticleMode_ == ReticleMode::SolarLunarGrid) {
            drawCrosshair();
        }
        const qreal baseRadius =
            std::max<qreal>(20.0, std::min(fixedOverlayTarget.width(), fixedOverlayTarget.height()) / 8.0);
        if (reticleMode_ == ReticleMode::ConcentricCircles) {
            painter.drawEllipse(fixedOverlayTarget.center(), baseRadius, baseRadius);
            painter.drawEllipse(fixedOverlayTarget.center(), baseRadius * 2.0, baseRadius * 2.0);
        } else if (reticleMode_ == ReticleMode::RuleOfThirds) {
            for (int part = 1; part <= 2; ++part) {
                const qreal x = fixedOverlayTarget.left() + fixedOverlayTarget.width() * part / 3.0;
                const qreal y = fixedOverlayTarget.top() + fixedOverlayTarget.height() * part / 3.0;
                painter.drawLine(QPointF(x, fixedOverlayTarget.top()), QPointF(x, fixedOverlayTarget.bottom()));
                painter.drawLine(QPointF(fixedOverlayTarget.left(), y), QPointF(fixedOverlayTarget.right(), y));
            }
        } else if (reticleMode_ == ReticleMode::SolarLunarGrid) {
            const qreal radius = std::min(fixedOverlayTarget.width(), fixedOverlayTarget.height()) * 0.4;
            painter.drawEllipse(fixedOverlayTarget.center(), radius, radius);
            painter.drawEllipse(fixedOverlayTarget.center(), radius * 0.5, radius * 0.5);
            constexpr qreal diagonal = 0.7071067811865476;
            painter.drawLine(fixedOverlayTarget.center() + QPointF(-radius * diagonal, -radius * diagonal),
                             fixedOverlayTarget.center() + QPointF(radius * diagonal, radius * diagonal));
            painter.drawLine(fixedOverlayTarget.center() + QPointF(radius * diagonal, -radius * diagonal),
                             fixedOverlayTarget.center() + QPointF(-radius * diagonal, radius * diagonal));
        }
    }

    const bool fieldProjectionAvailable =
        celestial.fieldSolutionValid &&
        celestial.fieldSolution.success &&
        celestial.fieldSolution.pixelScaleArcseconds > 0.0;
    const bool bodyProjectionAvailable =
        celestial.solution.success &&
        celestial.solution.pixelScaleArcseconds > 0.0;
    if (celestial.enabled &&
        (fieldProjectionAvailable || bodyProjectionAvailable) &&
        image_.width() > 0 && image_.height() > 0) {
        const auto celestialToImage =
            [this](const PlateSolveResult& solution, bool bodyCentred,
                   double raHours, double decDegrees)
            -> std::optional<QPointF> {
            const auto projected = projectEquatorialToImage(
                solution, image_.width(), image_.height(), raHours, decDegrees);
            if (!projected) return std::nullopt;
            double x = projected->xPixels;
            double y = projected->yPixels;
            if (bodyCentred && hasAnalysisOverlay_) {
                x += centroidX_ - image_.width() * 0.5;
                y += centroidY_ - image_.height() * 0.5;
            }
            return QPointF(x, y);
        };
        const PlateSolveResult& fieldSolution =
            fieldProjectionAvailable ? celestial.fieldSolution
                                     : celestial.solution;
        const PlateSolveResult& annotationSolution =
            fieldProjectionAvailable ? celestial.fieldSolution
                                     : celestial.solution;
        const bool annotationsAreBodyCentred =
            !fieldProjectionAvailable && celestial.bodyCenteredProjection;

        if (celestial.showCoordinateGrid && fieldProjectionAvailable) {
            painter.setPen(QPen(QColor(90, 175, 215, 125), 1, Qt::DashLine));
            painter.drawLine(QPointF(fixedOverlayTarget.center().x(), fixedOverlayTarget.top()),
                             QPointF(fixedOverlayTarget.center().x(), fixedOverlayTarget.bottom()));
            painter.drawLine(QPointF(fixedOverlayTarget.left(), fixedOverlayTarget.center().y()),
                             QPointF(fixedOverlayTarget.right(), fixedOverlayTarget.center().y()));
            painter.setPen(QColor(130, 205, 238));
            if (allowed(PreviewExportLayer::FrameInfo)) painter.drawText(fixedOverlayTarget.topLeft() + QPointF(8, 48),
                tr("WCS  RA %1 h  Dec %2°  旋转 %3°%4")
                    .arg(fieldSolution.rightAscensionHours, 0, 'f', 5)
                    .arg(fieldSolution.declinationDegrees, 0, 'f', 4)
                    .arg(fieldSolution.rotationDegrees, 0, 'f', 2)
                    .arg(fieldSolution.mirrored ? tr(" · 镜像") : QString{}));
        }

        if (celestial.showTargetNavigator &&
            celestial.selectedTargetCoordinatesValid &&
            fieldProjectionAvailable) {
            const double targetRaHours =
                celestial.selectedTargetRightAscensionHours;
            const double targetDecDegrees =
                celestial.selectedTargetDeclinationDegrees;
            const auto targetImagePoint = celestialToImage(
                fieldSolution, false, targetRaHours, targetDecDegrees);
            const bool targetInside = targetImagePoint &&
                targetImagePoint->x() >= 0.0 && targetImagePoint->y() >= 0.0 &&
                targetImagePoint->x() < image_.width() &&
                targetImagePoint->y() < image_.height();
            if (!targetInside) {
                QPointF direction;
                if (targetImagePoint && std::isfinite(targetImagePoint->x()) &&
                    std::isfinite(targetImagePoint->y())) {
                    direction = QPointF(
                        (targetImagePoint->x() - image_.width() * 0.5) *
                            displayScaleX,
                        (targetImagePoint->y() - image_.height() * 0.5) *
                            displayScaleY);
                } else {
                    constexpr double toRadians = std::numbers::pi / 180.0;
                    const double ra0 =
                        fieldSolution.rightAscensionHours * 15.0 *
                        toRadians;
                    const double dec0 =
                        fieldSolution.declinationDegrees * toRadians;
                    const double ra = targetRaHours * 15.0 * toRadians;
                    const double dec = targetDecDegrees * toRadians;
                    const double deltaRa = std::remainder(
                        ra - ra0, 2.0 * std::numbers::pi);
                    const double east = std::cos(dec) * std::sin(deltaRa);
                    const double north = std::cos(dec0) * std::sin(dec) -
                        std::sin(dec0) * std::cos(dec) * std::cos(deltaRa);
                    const double rotation =
                        fieldSolution.rotationDegrees * toRadians;
                    double x = -east * std::cos(rotation) +
                               north * std::sin(rotation);
                    const double y = -east * std::sin(rotation) -
                                     north * std::cos(rotation);
                    if (fieldSolution.mirrored) x = -x;
                    direction = QPointF(x, y);
                }
                const double length = std::hypot(direction.x(), direction.y());
                if (length > 1.0e-9) {
                    direction /= length;
                    const QRectF guideBounds = target.adjusted(22.0, 22.0,
                                                               -22.0, -22.0);
                    const QPointF center = target.center();
                    const double tx = direction.x() > 1.0e-9
                        ? (guideBounds.right() - center.x()) / direction.x()
                        : direction.x() < -1.0e-9
                            ? (guideBounds.left() - center.x()) / direction.x()
                            : std::numeric_limits<double>::infinity();
                    const double ty = direction.y() > 1.0e-9
                        ? (guideBounds.bottom() - center.y()) / direction.y()
                        : direction.y() < -1.0e-9
                            ? (guideBounds.top() - center.y()) / direction.y()
                            : std::numeric_limits<double>::infinity();
                    const QPointF edge = center + direction * std::min(tx, ty);

                    constexpr double toRadians = std::numbers::pi / 180.0;
                    const double dec0 =
                        fieldSolution.declinationDegrees * toRadians;
                    const double dec = targetDecDegrees * toRadians;
                    const double deltaRa = std::remainder(
                        (targetRaHours -
                         fieldSolution.rightAscensionHours) *
                            15.0 * toRadians,
                        2.0 * std::numbers::pi);
                    const double cosine = std::clamp(
                        std::sin(dec0) * std::sin(dec) +
                            std::cos(dec0) * std::cos(dec) * std::cos(deltaRa),
                        -1.0, 1.0);
                    const double distanceDegrees = std::acos(cosine) / toRadians;
                    const QString distance = distanceDegrees < 1.0
                        ? tr("%1′").arg(distanceDegrees * 60.0, 0, 'f', 1)
                        : tr("%1°").arg(distanceDegrees, 0, 'f', 2);
                    const QString label = tr("%1 · %2")
                        .arg(celestial.selectedTargetName.isEmpty()
                                 ? tr("目标")
                                 : celestial.selectedTargetName,
                             distance);

                    painter.save();
                    painter.setRenderHint(QPainter::Antialiasing);
                    painter.translate(edge);
                    painter.rotate(std::atan2(direction.y(), direction.x()) /
                                   toRadians);
                    QPainterPath arrow;
                    arrow.moveTo(13.0, 0.0);
                    arrow.lineTo(-7.0, -8.0);
                    arrow.lineTo(-3.0, 0.0);
                    arrow.lineTo(-7.0, 8.0);
                    arrow.closeSubpath();
                    painter.setPen(QPen(QColor("#ffcc55"), 1.5));
                    painter.setBrush(QColor(255, 181, 55, 220));
                    painter.drawPath(arrow);
                    painter.restore();

                    painter.setFont(QFont(painter.font().family(), 9));
                    const int labelWidth =
                        painter.fontMetrics().horizontalAdvance(label) + 14;
                    const int labelHeight = painter.fontMetrics().height() + 8;
                    double labelX = edge.x() +
                        (direction.x() > 0.25 ? -labelWidth - 12.0 : 12.0);
                    double labelY = edge.y() - labelHeight * 0.5;
                    labelX = std::clamp(labelX, target.left() + 4.0,
                                        target.right() - labelWidth - 4.0);
                    labelY = std::clamp(labelY, target.top() + 4.0,
                                        target.bottom() - labelHeight - 4.0);
                    const QRectF labelRect(labelX, labelY, labelWidth,
                                           labelHeight);
                    painter.fillRect(labelRect, QColor(0, 0, 0, 190));
                    painter.setPen(QColor("#ffd76a"));
                    painter.drawText(labelRect.adjusted(6, 0, -4, 0),
                                     Qt::AlignVCenter, label);
                }
            }
        }

        if (celestial.showLinkedCameraFootprint &&
            fieldProjectionAvailable &&
            celestial.linkedCameraSolution.success &&
            celestial.linkedCameraSolution.pixelScaleArcseconds > 0.0 &&
            celestial.linkedCameraWidthPixels > 0 &&
            celestial.linkedCameraHeightPixels > 0) {
            const auto& linked = celestial.linkedCameraSolution;
            const double linkedWidth =
                static_cast<double>(celestial.linkedCameraWidthPixels);
            const double linkedHeight =
                static_cast<double>(celestial.linkedCameraHeightPixels);
            const std::array<QPointF, 4> linkedCorners{
                QPointF(0.0, 0.0), QPointF(linkedWidth, 0.0),
                QPointF(linkedWidth, linkedHeight), QPointF(0.0, linkedHeight)};
            QPolygonF footprint;
            for (const auto& corner : linkedCorners) {
                const auto sky = unprojectImageToEquatorial(
                    linked, linkedWidth, linkedHeight, corner.x(), corner.y());
                if (!sky) {
                    footprint.clear();
                    break;
                }
                const auto point = celestialToImage(
                    fieldSolution, false, sky->rightAscensionHours,
                    sky->declinationDegrees);
                if (!point) {
                    footprint.clear();
                    break;
                }
                footprint.push_back(QPointF(
                    target.left() + point->x() * displayScaleX,
                    target.top() + point->y() * displayScaleY));
            }
            const auto linkedCenter = celestialToImage(
                fieldSolution, false, linked.rightAscensionHours,
                linked.declinationDegrees);
            QPointF linkedDirection;
            bool linkedDirectionValid = false;
            if (!linkedCenter && std::isfinite(linked.rightAscensionHours) &&
                std::isfinite(linked.declinationDegrees)) {
                // Gnomonic projection is undefined beyond 90 degrees.  Keep a
                // useful finder-camera direction arrow even when the two saved
                // WCS centres are temporarily on opposite hemispheres.
                constexpr double toRadians = std::numbers::pi / 180.0;
                const double fieldDec = fieldSolution.declinationDegrees * toRadians;
                const double linkedDec = linked.declinationDegrees * toRadians;
                const double deltaRa = std::remainder(
                    (linked.rightAscensionHours -
                     fieldSolution.rightAscensionHours) * 15.0 * toRadians,
                    2.0 * std::numbers::pi);
                const double east = std::cos(linkedDec) * std::sin(deltaRa);
                const double north =
                    std::cos(fieldDec) * std::sin(linkedDec) -
                    std::sin(fieldDec) * std::cos(linkedDec) *
                        std::cos(deltaRa);
                const double rotation = fieldSolution.rotationDegrees * toRadians;
                double x = -east * std::cos(rotation) +
                           north * std::sin(rotation);
                const double y = -east * std::sin(rotation) -
                                 north * std::cos(rotation);
                if (fieldSolution.mirrored) x = -x;
                linkedDirection = QPointF(x * displayScaleX,
                                          y * displayScaleY);
                linkedDirectionValid = std::hypot(
                    linkedDirection.x(), linkedDirection.y()) > 1.0e-12;
            }
            if (footprint.size() == 4) {
                footprint.push_back(footprint.front());
                painter.setPen(QPen(QColor("#ff9f43"), 2.0, Qt::DashLine));
                painter.setBrush(QColor(255, 159, 67, 24));
                painter.drawPolygon(footprint);
            }
            if (linkedCenter || linkedDirectionValid) {
                const QPointF center = linkedCenter
                    ? QPointF(target.left() + linkedCenter->x() * displayScaleX,
                              target.top() + linkedCenter->y() * displayScaleY)
                    : target.center() + linkedDirection;
                const bool centerInside = linkedCenter && target.contains(center);
                QPointF marker = center;
                if (!centerInside) {
                    QPointF direction = center - target.center();
                    const double length = std::hypot(direction.x(), direction.y());
                    if (length > 1.0e-9) {
                        direction /= length;
                        const QRectF bounds = target.adjusted(18.0, 18.0,
                                                              -18.0, -18.0);
                        const double tx = direction.x() > 1.0e-9
                            ? (bounds.right() - target.center().x()) /
                                  direction.x()
                            : direction.x() < -1.0e-9
                                ? (bounds.left() - target.center().x()) /
                                      direction.x()
                                : std::numeric_limits<double>::infinity();
                        const double ty = direction.y() > 1.0e-9
                            ? (bounds.bottom() - target.center().y()) /
                                  direction.y()
                            : direction.y() < -1.0e-9
                                ? (bounds.top() - target.center().y()) /
                                      direction.y()
                                : std::numeric_limits<double>::infinity();
                        marker = target.center() + direction * std::min(tx, ty);
                        painter.save();
                        painter.translate(marker);
                        painter.rotate(std::atan2(direction.y(), direction.x()) *
                                       180.0 / std::numbers::pi);
                        QPainterPath arrow;
                        arrow.moveTo(12.0, 0.0);
                        arrow.lineTo(-7.0, -7.0);
                        arrow.lineTo(-3.0, 0.0);
                        arrow.lineTo(-7.0, 7.0);
                        arrow.closeSubpath();
                        painter.setPen(QPen(QColor("#ffb454"), 1.5));
                        painter.setBrush(QColor(255, 159, 67, 220));
                        painter.drawPath(arrow);
                        painter.restore();
                    }
                }
                painter.setPen(QPen(QColor("#ffb454"), 2.0));
                if (centerInside) {
                    painter.drawLine(marker + QPointF(-10, 0),
                                     marker + QPointF(10, 0));
                    painter.drawLine(marker + QPointF(0, -10),
                                     marker + QPointF(0, 10));
                }
                const QString label = celestial.linkedCameraName.isEmpty()
                    ? (centerInside ? tr("主相机光轴与视场")
                                    : tr("主相机方向（视场外）"))
                    : (centerInside ? tr("%1 · 光轴/视场")
                                          .arg(celestial.linkedCameraName)
                                    : tr("%1 · 方向（视场外）")
                                          .arg(celestial.linkedCameraName));
                const int labelWidth =
                    painter.fontMetrics().horizontalAdvance(label) + 12;
                QRectF labelRect(marker.x() + 12, marker.y() - 12,
                                 labelWidth, 22);
                labelRect.moveLeft(std::clamp(
                    labelRect.left(), fixedOverlayTarget.left() + 4.0,
                    fixedOverlayTarget.right() - labelRect.width() - 4.0));
                labelRect.moveTop(std::clamp(
                    labelRect.top(), fixedOverlayTarget.top() + 4.0,
                    fixedOverlayTarget.bottom() - labelRect.height() - 4.0));
                painter.fillRect(labelRect, QColor(0, 0, 0, 175));
                painter.setPen(QColor("#ffc77d"));
                painter.drawText(labelRect.adjusted(5, 0, -3, 0),
                                 Qt::AlignVCenter, label);
            }
        }

        painter.setFont(QFont(painter.font().family(), 9));
        for (const auto& annotation : celestial.annotations) {
            if (annotation.kind == tr("恒星") &&
                annotation.magnitude > celestial.stellarLabelMagnitudeLimit) {
                continue;
            }
            const bool deepSky = annotation.kind != tr("恒星") &&
                                 annotation.kind != tr("卫星");
            if ((deepSky && !celestial.showDeepSky) ||
                (!deepSky && annotation.kind != tr("卫星") &&
                 !celestial.showCatalogStars) ||
                (annotation.kind == tr("卫星") && !celestial.showSatellites)) continue;
            const auto imagePoint = celestialToImage(
                annotationSolution, annotationsAreBodyCentred,
                annotation.rightAscensionHours, annotation.declinationDegrees);
            if (!imagePoint || imagePoint->x() < 0 || imagePoint->y() < 0 ||
                imagePoint->x() >= image_.width() || imagePoint->y() >= image_.height()) continue;
            const QPointF point(target.left() + imagePoint->x() * displayScaleX,
                                target.top() + imagePoint->y() * displayScaleY);
            const QColor color = deepSky ? QColor("#d8a9ff") :
                annotation.kind == tr("卫星") ? QColor("#ffc86a") : QColor("#76c8ff");
            painter.setPen(QPen(color, 1.2)); painter.setBrush(Qt::NoBrush);
            if (deepSky) painter.drawRect(QRectF(point.x() - 5, point.y() - 5, 10, 10));
            else painter.drawEllipse(point, 4, 4);
            painter.drawLine(point + QPointF(-7, 0), point + QPointF(7, 0));
            painter.drawLine(point + QPointF(0, -7), point + QPointF(0, 7));
            if (celestial.showNames) {
                QString label = annotation.name;
                if (celestial.showMagnitudes)
                    label += tr("  %1 等").arg(annotation.magnitude, 0, 'f', 1);
                const QRectF labelRect(point.x() + 8, point.y() - 11,
                                       std::max(90, painter.fontMetrics().horizontalAdvance(label) + 12), 22);
                painter.fillRect(labelRect, QColor(0, 0, 0, 155));
                painter.setPen(color);
                painter.drawText(labelRect.adjusted(5, 0, -3, 0), Qt::AlignVCenter, label);
            }
        }
    }

    if (celestial.enabled && !targetPresentationSuppressed_ &&
        celestial.showSolarSystemGeometry &&
        bodyOutlineAvailable && image_.width() > 0 && image_.height() > 0) {
        struct LunarFeatureLabel {
            std::size_t catalogIndex{};
            QPointF screenPoint;
            QRectF labelRect;
            QString text;
            QColor color;
        };
        std::vector<LunarFeatureLabel> lunarFeatureLabels;
        const LunarFeatureRecord* selectedLunarFeature = nullptr;
        std::optional<QPointF> selectedLunarFeatureScreenPoint;
        const QPointF center(target.left() + bodyCenterX * displayScaleX,
                             target.top() + bodyCenterY * displayScaleY);
        const qreal radius = std::max(
            4.0, bodyDiameterPixels * 0.5 * displayScaleX);
        const auto targetName = celestial.selectedTargetName;
        const auto named = [&targetName](const QString& chinese,
                                         const QString& english) {
            return targetName.contains(chinese, Qt::CaseInsensitive) ||
                   targetName.contains(english, Qt::CaseInsensitive);
        };
        const bool mercury = named(tr("水星"), QStringLiteral("Mercury"));
        const bool venus = named(tr("金星"), QStringLiteral("Venus"));
        const bool moon = named(tr("月球"), QStringLiteral("Moon")) ||
                          targetName.contains(tr("月面"), Qt::CaseInsensitive);
        const bool mars = named(tr("火星"), QStringLiteral("Mars"));
        const bool jupiter = named(tr("木星"), QStringLiteral("Jupiter"));
        const bool saturn = named(tr("土星"), QStringLiteral("Saturn"));
        const bool uranus = named(tr("天王星"), QStringLiteral("Uranus"));
        const bool neptune = named(tr("海王星"), QStringLiteral("Neptune"));

        // The texture matcher returns the transform of the downloaded pixels
        // themselves.  Draw those pixels with that direct transform.  Going
        // through lunar north and then subtracting the reference position
        // angle here made the result dependent on two coordinate conventions
        // and hid sign/double-application errors from the matcher diagnostic.
        // Grid/features still use bodyNorthClockwiseDegrees below.
        if (moon && lunarReferenceEnabled &&
            !lunarReferenceImage_.isNull()) {
            painter.save();
            painter.translate(center);
            painter.rotate(lunarReferenceDisplayRotationDegrees());
            if (lunarReferenceDisplayMirrored()) painter.scale(-1.0, 1.0);
            QPainterPath lunarDiscClip;
            lunarDiscClip.addEllipse(QPointF{}, radius, radius);
            painter.setClipPath(lunarDiscClip);
            painter.setOpacity(lunarReferenceOverlayOpacity_);
            painter.drawImage(QRectF(-radius, -radius,
                                      radius * 2.0, radius * 2.0),
                              lunarReferenceImage_);
            painter.restore();
        }

        painter.save();
        painter.translate(center);
        painter.rotate(celestial.bodyNorthClockwiseDegrees);
        if (celestial.bodyMirrored) painter.scale(-1.0, 1.0);
        painter.setBrush(Qt::NoBrush);
        // The detected limb is owned by “测量与标注”.  Semantic celestial
        // overlays reuse its centre/radius but do not draw a second competing
        // circle, avoiding the slightly offset double-outline seen before.

        const auto drawAxisAndEquator = [&] {
            if (!celestial.showPlanetAxis) return;
            painter.setPen(QPen(QColor("#82e7d7"), 1.0, Qt::DashLine));
            painter.drawLine(QPointF(0, -radius * 1.18), QPointF(0, radius * 1.18));
            painter.drawLine(QPointF(-radius, 0), QPointF(radius, 0));
            for (const qreal latitude : {-0.50, 0.50}) {
                const qreal y = latitude * radius;
                const qreal halfWidth = radius *
                    std::sqrt(std::max<qreal>(0.0, 1.0 - latitude * latitude));
                painter.drawEllipse(QRectF(-halfWidth, y - radius * 0.055,
                                           halfWidth * 2.0, radius * 0.11));
            }
            for (const qreal longitudeScale : {0.45, 0.75}) {
                painter.drawEllipse(QRectF(-radius * longitudeScale, -radius,
                                           radius * longitudeScale * 2.0,
                                           radius * 2.0));
            }
            painter.drawText(QRectF(-10, -radius * 1.38, 20, 18),
                             Qt::AlignCenter, QStringLiteral("N"));
            painter.drawText(QRectF(-10, radius * 1.18, 20, 18),
                             Qt::AlignCenter, QStringLiteral("S"));
        };

        if ((mercury || venus) && celestial.showInnerPlanetPhase) {
            // Without an online apparent phase angle, show an explicit limb and
            // terminator guide.  It remains registered to the detected disc and
            // follows the configured camera orientation/mirroring.
            painter.setPen(QPen(QColor("#ffe082"), 1.35));
            QPainterPath terminator;
            terminator.moveTo(0, -radius);
            terminator.cubicTo(radius * 0.72, -radius * 0.55,
                               radius * 0.72, radius * 0.55,
                               0, radius);
            painter.drawPath(terminator);
            painter.drawText(QRectF(radius * 0.12, -14, radius * 0.85, 20),
                             Qt::AlignRight | Qt::AlignVCenter, tr("明暗界线"));
            drawAxisAndEquator();
        } else if (jupiter) {
            if (celestial.showJupiterBands) {
                painter.save();
                QPainterPath discClip;
                discClip.addEllipse(QPointF{}, radius, radius);
                painter.setClipPath(discClip);
                painter.setPen(QPen(QColor("#8fe4ff"), 1.1));
                for (const qreal latitude : {-0.58, -0.30, 0.30, 0.58}) {
                    const qreal y = latitude * radius;
                    const qreal halfWidth = radius *
                        std::sqrt(std::max<qreal>(0.0, 1.0 - latitude * latitude));
                    painter.drawLine(QPointF(-halfWidth, y), QPointF(halfWidth, y));
                }
                painter.restore();
            }
            if (celestial.showJupiterRedSpot) {
                painter.setPen(QPen(QColor("#ff9272"), 1.45));
                painter.drawEllipse(QPointF(radius * 0.43, radius * 0.30),
                                    radius * 0.19, radius * 0.11);
                painter.drawText(QRectF(radius * 0.50, radius * 0.30,
                                        radius * 0.95, 20),
                                 Qt::AlignVCenter, tr("大红斑"));
            }
            drawAxisAndEquator();
        } else if (saturn) {
            if (celestial.showSaturnRings) {
                painter.setPen(QPen(QColor("#9de7ff"), 1.15));
                painter.drawEllipse(QPointF{}, radius * 1.82, radius * 0.50);
                painter.drawEllipse(QPointF{}, radius * 1.60, radius * 0.43);
                painter.setPen(QPen(QColor("#ffd27a"), 1.0));
                painter.drawEllipse(QPointF{}, radius * 1.42, radius * 0.35);
                painter.drawEllipse(QPointF{}, radius * 1.20, radius * 0.28);
                painter.drawLine(QPointF(-radius * 0.86, -radius * 0.28),
                                 QPointF(radius * 0.86, -radius * 0.28));
            }
            drawAxisAndEquator();
        } else if (mars) {
            if (celestial.showMarsFeatures) {
                painter.setPen(QPen(QColor("#ffb06d"), 1.25));
                painter.drawArc(QRectF(-radius * 0.55, -radius * 0.94,
                                       radius * 1.10, radius * 0.38),
                                0, 180 * 16);
                QPainterPath syrtis;
                syrtis.moveTo(-radius * 0.62, -radius * 0.10);
                syrtis.cubicTo(-radius * 0.28, -radius * 0.52,
                               radius * 0.10, -radius * 0.08,
                               radius * 0.52, radius * 0.34);
                painter.drawPath(syrtis);
                painter.drawText(QRectF(-radius * 0.50, radius * 0.34,
                                        radius, 20), Qt::AlignCenter,
                                 tr("主要暗区辅助轮廓"));
            }
            drawAxisAndEquator();
        } else if ((uranus || neptune) && celestial.showIceGiantGrid) {
            painter.setPen(QPen(uranus ? QColor("#83f1e2") : QColor("#6ca9ff"),
                                1.05, Qt::DashLine));
            for (const qreal latitude : {-0.60, -0.30, 0.30, 0.60}) {
                const qreal y = latitude * radius;
                const qreal halfWidth = radius *
                    std::sqrt(std::max<qreal>(0.0, 1.0 - latitude * latitude));
                painter.drawEllipse(QRectF(-halfWidth, y - radius * 0.07,
                                           halfWidth * 2.0, radius * 0.14));
            }
            painter.drawEllipse(QRectF(-radius * 0.32, -radius,
                                       radius * 0.64, radius * 2.0));
            painter.drawEllipse(QRectF(-radius * 0.68, -radius,
                                       radius * 1.36, radius * 2.0));
            drawAxisAndEquator();
            painter.drawText(QRectF(-radius, -radius * 0.88,
                                    radius * 2.0, 20), Qt::AlignCenter,
                             uranus ? tr("天王星极区") : tr("海王星极区"));
        } else if (moon) {
            const auto projectLunarCoordinate =
                [&](double longitudeDegrees,
                    double latitudeDegrees) -> std::optional<QPointF> {
                return projectSelenographicCoordinate(
                    longitudeDegrees, latitudeDegrees,
                    lunarSubEarthLongitudeDegrees_,
                    lunarSubEarthLatitudeDegrees_, radius);
            };
            if (celestial.showLunarPhase) {
                constexpr double synodicMonthDays = 29.53058867;
                constexpr double referenceNewMoonJd = 2451550.25972;
                double age = lunarReferenceAgeDays_;
                if (age < 0.0) {
                    const double jd = 2440587.5 +
                        static_cast<double>(QDateTime::currentDateTimeUtc().toMSecsSinceEpoch()) /
                        86'400'000.0;
                    age = std::fmod(jd - referenceNewMoonJd, synodicMonthDays);
                    if (age < 0.0) age += synodicMonthDays;
                }
                const double phase = age / synodicMonthDays * 2.0 * std::numbers::pi;
                const qreal terminatorWidth = radius * std::abs(std::cos(phase));
                const bool waxing = phase < std::numbers::pi;
                painter.setPen(QPen(QColor("#ffe18c"), 1.25));
                // The downloaded reference already contains the physically
                // rendered terminator and terrain shadows for this hour.  Do
                // not draw the old analytic arc over it; retain that guide only
                // when an online reference is unavailable.
                if (!lunarReferenceEnabled ||
                    lunarReferencePhasePercent_ < 0.0) {
                    painter.drawArc(QRectF(-terminatorWidth, -radius,
                                           terminatorWidth * 2.0, radius * 2.0),
                                    waxing ? 90 * 16 : -90 * 16, 180 * 16);
                }
                const double illuminated = lunarReferencePhasePercent_ >= 0.0
                    ? lunarReferencePhasePercent_
                    : (1.0 - std::cos(phase)) * 50.0;
                painter.drawText(QRectF(-radius, radius * 0.78,
                                        radius * 2.0, 20), Qt::AlignCenter,
                                 tr("月相 %1% · 月龄 %2 日")
                                     .arg(illuminated, 0, 'f', 0)
                                     .arg(age, 0, 'f', 1));
            }
            if (celestial.showLunarGrid) {
                painter.setPen(QPen(QColor("#72d9cf"), 0.9, Qt::DashLine));
                const auto drawLunarCurve = [&](auto coordinateAt) {
                    QPainterPath path;
                    bool drawing = false;
                    for (int step = 0; step <= 180; ++step) {
                        const auto coordinates = coordinateAt(step);
                        const auto point = projectLunarCoordinate(
                            coordinates.first, coordinates.second);
                        if (!point) {
                            drawing = false;
                            continue;
                        }
                        if (!drawing) {
                            path.moveTo(*point);
                            drawing = true;
                        } else {
                            path.lineTo(*point);
                        }
                    }
                    painter.drawPath(path);
                };
                for (const double latitude : {-60.0, -30.0, 0.0, 30.0, 60.0}) {
                    drawLunarCurve([latitude](int step) {
                        return std::pair{-180.0 + step * 2.0, latitude};
                    });
                }
                for (const double longitude : {-60.0, -30.0, 0.0, 30.0, 60.0}) {
                    drawLunarCurve([longitude](int step) {
                        return std::pair{longitude, -90.0 + step};
                    });
                }
                if (const auto north = projectLunarCoordinate(0.0, 86.0)) {
                    painter.drawText(QRectF(north->x() - 10.0,
                                            north->y() - 18.0, 20.0, 18.0),
                                     Qt::AlignCenter, QStringLiteral("N"));
                }
                if (const auto south = projectLunarCoordinate(0.0, -86.0)) {
                    painter.drawText(QRectF(south->x() - 10.0,
                                            south->y(), 20.0, 18.0),
                                     Qt::AlignCenter, QStringLiteral("S"));
                }
            }
            if (celestial.showLunarFeatures && radius >= 45.0) {
                const auto& features = LunarFeatureCatalog::features();
                const double densityZoom = std::max(1.0, densityViewZoom);
                // At fit-to-window scale the user's diameter/count settings
                // keep the full disc readable.  Zooming progressively lowers
                // the diameter floor and raises the label budget, so all IAU
                // entries become reachable without producing an unreadable
                // wall of text on the full Moon.
                const double minimumDiameter =
                    celestial.lunarFeatureMinimumDiameterKilometers /
                    std::pow(densityZoom, 1.35);
                const int maximumLabels = std::clamp(
                    static_cast<int>(std::lround(
                        celestial.lunarFeatureMaximumCount *
                        std::pow(densityZoom, 0.90))), 1, 2500);
                painter.setFont(QFont(painter.font().family(), 8));
                std::vector<QRectF> occupiedLabels;
                occupiedLabels.reserve(static_cast<std::size_t>(maximumLabels));
                const QRectF viewport = viewportRect.adjusted(3, 3, -3, -3);
                int shown = 0;
                for (std::size_t index = 0; index < features.size(); ++index) {
                    const auto& feature = features[index];
                    if (feature.diameterKilometers + 1.0e-6 < minimumDiameter)
                        break;  // The generated catalogue is diameter-sorted.
                    if (shown >= maximumLabels) break;
                    const auto localPoint = projectLunarCoordinate(
                        feature.longitudeDegrees, feature.latitudeDegrees);
                    if (!localPoint) continue;
                    const QPointF screenPoint = painter.transform().map(*localPoint);
                    if (!viewport.adjusted(-6, -6, 6, 6).contains(screenPoint))
                        continue;
                    const QString label = feature.chineseName.isEmpty()
                        ? feature.officialName : feature.chineseName;
                    const int width = std::max(
                        34, painter.fontMetrics().horizontalAdvance(label) + 8);
                    QRectF labelRect(screenPoint.x() + 5.0,
                                     screenPoint.y() - 9.0, width, 18.0);
                    if (labelRect.right() > viewport.right())
                        labelRect.moveRight(screenPoint.x() - 5.0);
                    if (labelRect.top() < viewport.top())
                        labelRect.moveTop(screenPoint.y() + 5.0);
                    if (labelRect.bottom() > viewport.bottom())
                        labelRect.moveBottom(screenPoint.y() - 5.0);
                    bool collision = false;
                    for (const auto& occupied : occupiedLabels) {
                        if (occupied.adjusted(-2, -1, 2, 1).intersects(labelRect)) {
                            collision = true;
                            break;
                        }
                    }
                    if (collision) continue;
                    occupiedLabels.push_back(labelRect);
                    lunarFeatureLabels.push_back(LunarFeatureLabel{
                        index, screenPoint, labelRect, label,
                        LunarFeatureCatalog::typeColor(feature.typeCode)});
                    ++shown;
                }

                if (selectedLunarFeatureIndex_ &&
                    *selectedLunarFeatureIndex_ < features.size()) {
                    const std::size_t selectedIndex = *selectedLunarFeatureIndex_;
                    selectedLunarFeature = &features[selectedIndex];
                    const auto localCenter = projectLunarCoordinate(
                        selectedLunarFeature->longitudeDegrees,
                        selectedLunarFeature->latitudeDegrees);
                    if (localCenter) {
                        selectedLunarFeatureScreenPoint =
                            painter.transform().map(*localCenter);
                        const bool alreadyLabelled = std::any_of(
                            lunarFeatureLabels.cbegin(), lunarFeatureLabels.cend(),
                            [selectedIndex](const LunarFeatureLabel& label) {
                                return label.catalogIndex == selectedIndex;
                            });
                        if (!alreadyLabelled &&
                            viewport.contains(*selectedLunarFeatureScreenPoint)) {
                            const QString label = selectedLunarFeature->chineseName.isEmpty()
                                ? selectedLunarFeature->officialName
                                : selectedLunarFeature->chineseName;
                            const int width = std::max(
                                34, painter.fontMetrics().horizontalAdvance(label) + 8);
                            QRectF labelRect(selectedLunarFeatureScreenPoint->x() + 5,
                                             selectedLunarFeatureScreenPoint->y() - 9,
                                             width, 18);
                            labelRect.moveLeft(std::clamp(
                                labelRect.left(), viewport.left(),
                                viewport.right() - labelRect.width()));
                            labelRect.moveTop(std::clamp(
                                labelRect.top(), viewport.top(),
                                viewport.bottom() - labelRect.height()));
                            lunarFeatureLabels.push_back(LunarFeatureLabel{
                                selectedIndex, *selectedLunarFeatureScreenPoint,
                                labelRect, label,
                                LunarFeatureCatalog::typeColor(
                                    selectedLunarFeature->typeCode)});
                        }

                        const QColor selectedColor =
                            LunarFeatureCatalog::typeColor(
                                selectedLunarFeature->typeCode);
                        painter.setPen(QPen(selectedColor, 2.0));
                        painter.setBrush(Qt::NoBrush);
                        bool drewOfficialGeometry = false;
                        for (const auto& part :
                             selectedLunarFeature->boundaryParts) {
                            QPainterPath outline;
                            bool drawing = false;
                            QPointF previous;
                            for (const auto& coordinate : part) {
                                const auto projected = projectLunarCoordinate(
                                    coordinate.x(), coordinate.y());
                                if (!projected ||
                                    (drawing && QLineF(previous, *projected).length() >
                                                    radius * 0.75)) {
                                    drawing = false;
                                    continue;
                                }
                                if (!drawing) outline.moveTo(*projected);
                                else outline.lineTo(*projected);
                                previous = *projected;
                                drawing = true;
                            }
                            if (!outline.isEmpty()) {
                                painter.drawPath(outline);
                                drewOfficialGeometry = true;
                            }
                        }
                        // The few point-only catalogue entries still receive
                        // a useful diameter-derived outline when selected.
                        if (!drewOfficialGeometry &&
                            selectedLunarFeature->diameterKilometers > 0.0) {
                            constexpr double lunarRadiusKilometers = 1737.4;
                            const double angularRadiusDegrees =
                                selectedLunarFeature->diameterKilometers /
                                (2.0 * lunarRadiusKilometers) *
                                180.0 / std::numbers::pi;
                            QPainterPath outline;
                            bool drawing = false;
                            for (int step = 0; step <= 96; ++step) {
                                const double angle = step * 2.0 *
                                    std::numbers::pi / 96.0;
                                const double latitude =
                                    selectedLunarFeature->latitudeDegrees +
                                    angularRadiusDegrees * std::sin(angle);
                                const double longitude =
                                    selectedLunarFeature->longitudeDegrees +
                                    angularRadiusDegrees * std::cos(angle) /
                                    std::max(0.08, std::cos(
                                        selectedLunarFeature->latitudeDegrees *
                                        std::numbers::pi / 180.0));
                                const auto projected = projectLunarCoordinate(
                                    longitude, latitude);
                                if (!projected) {
                                    drawing = false;
                                } else if (!drawing) {
                                    outline.moveTo(*projected);
                                    drawing = true;
                                } else {
                                    outline.lineTo(*projected);
                                }
                            }
                            painter.drawPath(outline);
                        }
                    }
                }
            }
        } else {
            drawAxisAndEquator();
        }
        painter.restore();

        if (!lunarFeatureLabels.empty()) {
            painter.save();
            painter.setFont(QFont(painter.font().family(), 8));
            for (const auto& label : lunarFeatureLabels) {
                const bool selected = selectedLunarFeatureIndex_ &&
                                      *selectedLunarFeatureIndex_ ==
                                          label.catalogIndex;
                painter.setPen(QPen(label.color, selected ? 2.0 : 1.1));
                painter.setBrush(selected ? label.color : Qt::NoBrush);
                painter.drawEllipse(label.screenPoint,
                                    selected ? 4.0 : 2.8,
                                    selected ? 4.0 : 2.8);
                painter.fillRect(label.labelRect,
                                 selected ? QColor(0, 0, 0, 218)
                                          : QColor(0, 0, 0, 142));
                painter.setPen(label.color);
                painter.drawText(label.labelRect.adjusted(4, 0, -3, 0),
                                 Qt::AlignVCenter, label.text);
                hitRegions.push_back(LunarFeatureHitRegion{
                    label.labelRect.united(
                        QRectF(label.screenPoint.x() - 6,
                               label.screenPoint.y() - 6, 12, 12)),
                    label.catalogIndex});
            }
            painter.restore();
        }

        if (selectedLunarFeature && selectedLunarFeatureScreenPoint &&
            viewportRect.adjusted(-20, -20, 20, 20).contains(
                *selectedLunarFeatureScreenPoint)) {
            painter.save();
            const QColor color = LunarFeatureCatalog::typeColor(
                selectedLunarFeature->typeCode);
            painter.setFont(QFont(painter.font().family(), 9));
            const qreal panelWidth = std::clamp(
                viewportRect.width() * 0.38, 300.0, 470.0);
            const qreal panelHeight = 126.0;
            QRectF panel(selectedLunarFeatureScreenPoint->x() + 14,
                         selectedLunarFeatureScreenPoint->y() + 12,
                         panelWidth, panelHeight);
            const QRectF safeArea = viewportRect.adjusted(8, 8, -8, -8);
            if (panel.right() > safeArea.right())
                panel.moveRight(selectedLunarFeatureScreenPoint->x() - 14);
            if (panel.bottom() > safeArea.bottom())
                panel.moveBottom(selectedLunarFeatureScreenPoint->y() - 12);
            panel.moveLeft(std::clamp(panel.left(), safeArea.left(),
                                      safeArea.right() - panel.width()));
            panel.moveTop(std::clamp(panel.top(), safeArea.top(),
                                     safeArea.bottom() - panel.height()));
            painter.setPen(QPen(color, 1.4));
            painter.setBrush(QColor(5, 10, 14, 226));
            painter.drawRoundedRect(panel, 4, 4);
            const QRectF content = panel.adjusted(9, 6, -9, -6);
            const QString title = QStringLiteral("%1  [%2]")
                .arg(selectedLunarFeature->displayName(),
                     LunarFeatureCatalog::localizedTypeName(
                         selectedLunarFeature->typeCode));
            painter.setPen(color);
            painter.drawText(QRectF(content.left(), content.top(),
                                    content.width(), 20),
                             Qt::AlignVCenter,
                             painter.fontMetrics().elidedText(
                                 title, Qt::ElideRight,
                                 static_cast<int>(content.width())));
            const QString longitude = selectedLunarFeature->longitudeDegrees >= 0.0
                ? tr("东经 %1°").arg(
                      selectedLunarFeature->longitudeDegrees, 0, 'f', 3)
                : tr("西经 %1°").arg(
                      -selectedLunarFeature->longitudeDegrees, 0, 'f', 3);
            const QString latitude = selectedLunarFeature->latitudeDegrees >= 0.0
                ? tr("北纬 %1°").arg(
                      selectedLunarFeature->latitudeDegrees, 0, 'f', 3)
                : tr("南纬 %1°").arg(
                      -selectedLunarFeature->latitudeDegrees, 0, 'f', 3);
            const QString dimensions = tr("中心：%1，%2 · 直径/长度约 %3 km")
                .arg(longitude, latitude)
                .arg(selectedLunarFeature->diameterKilometers, 0, 'f', 2);
            painter.setPen(QColor(QStringLiteral("#dce7ef")));
            painter.drawText(QRectF(content.left(), content.top() + 21,
                                    content.width(), 18),
                             Qt::AlignVCenter, dimensions);
            const QString catalogLine = tr("IAU：%1 · 批准 %2 · 图幅 %3")
                .arg(selectedLunarFeature->approval,
                     selectedLunarFeature->approvalDate,
                     selectedLunarFeature->quadrangle);
            painter.setPen(QColor(QStringLiteral("#aebdca")));
            painter.drawText(QRectF(content.left(), content.top() + 40,
                                    content.width(), 18),
                             Qt::AlignVCenter,
                             painter.fontMetrics().elidedText(
                                 catalogLine, Qt::ElideRight,
                                 static_cast<int>(content.width())));
            painter.setPen(QColor(QStringLiteral("#cbd5df")));
            painter.drawText(QRectF(content.left(), content.top() + 61,
                                    content.width(), 51),
                             Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap,
                             tr("命名来源：%1").arg(
                                 selectedLunarFeature->origin));
            painter.restore();
        }
    }

    if (!targetPresentationSuppressed_ && bodyOutlineAvailable &&
        image_.width() > 0 && image_.height() > 0 &&
        scientificAnnotationsEnabled_ && scientificShowOutline_ &&
        allowed(PreviewExportLayer::BodyOutline)) {
        const QPointF center(
            target.left() + bodyCenterX * target.width() / image_.width(),
            target.top() + bodyCenterY * target.height() / image_.height());
        const qreal analysisRadius = std::max(
            4.0, bodyDiameterPixels * 0.5 * target.width() / image_.width());
        painter.setPen(QPen(QColor("#ffb454"), 1.5));
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(center, analysisRadius, analysisRadius);
        painter.drawLine(QPointF(center.x() - 8, center.y()),
                         QPointF(center.x() + 8, center.y()));
        painter.drawLine(QPointF(center.x(), center.y() - 8),
                         QPointF(center.x(), center.y() + 8));
        if (scientificAnnotationsEnabled_) {
            const QString size = scientificAngularDiameterArcseconds_ > 0.0
                ? tr("%1 · %2 px · %3″")
                      .arg(scientificTargetName_)
                      .arg(bodyDiameterPixels, 0, 'f', 1)
                      .arg(scientificAngularDiameterArcseconds_, 0, 'f', 1)
                : tr("%1 · %2 px")
                      .arg(scientificTargetName_)
                      .arg(bodyDiameterPixels, 0, 'f', 1);
            const QRectF label(center.x() + analysisRadius + 6,
                               center.y() - 13, 220, 24);
            painter.fillRect(label, QColor(0, 0, 0, 155));
            painter.setPen(QColor("#ffcf7a"));
            painter.drawText(label.adjusted(5, 0, -3, 0), Qt::AlignVCenter, size);
        }
    }

    if (scientificAnnotationsEnabled_) {
        painter.setFont(QFont(painter.font().family(), 8));
        for (std::size_t index = 0; allowed(PreviewExportLayer::AnalysisAids) &&
             index < scientificPointSources_.size(); ++index) {
            const auto& source = scientificPointSources_[index];
            const QPointF point(
                target.left() + source.x * displayScaleX,
                target.top() + source.y * displayScaleY);
            const qreal radius = std::clamp<qreal>(
                source.fwhmPixels * 0.75 * displayScaleX, 4.0, 15.0);
            painter.setPen(QPen(QColor("#8db5ff"), 1));
            painter.setBrush(Qt::NoBrush);
            painter.drawEllipse(point, radius, radius);
            if (scientificShowPointLabels_) {
                painter.drawText(QRectF(point.x() + radius + 3, point.y() - 10, 110, 20),
                    tr("S%1  SNR %2")
                        .arg(index + 1)
                        .arg(source.signalToNoise, 0, 'f', 1));
            }
        }

        if (scientificShowCompass_ && allowed(PreviewExportLayer::AxisCompass)) {
            const QPointF origin(fixedOverlayTarget.right() - 54,
                                 fixedOverlayTarget.top() + 58);
            const double radians = scientificOrientationDegrees_ *
                                   std::numbers::pi / 180.0;
            const QPointF north(std::sin(radians) * 30.0,
                                -std::cos(radians) * 30.0);
            const double eastSign = scientificMirrorEast_ ? -1.0 : 1.0;
            const QPointF east(std::cos(radians) * 30.0 * eastSign,
                               std::sin(radians) * 30.0 * eastSign);
            painter.setPen(QPen(QColor("#dce7ef"), 1.5));
            painter.drawLine(origin, origin + north);
            painter.drawLine(origin, origin + east);
            painter.drawText(QRectF(origin.x() + north.x() - 8,
                                    origin.y() + north.y() - 18, 18, 18),
                             Qt::AlignCenter, QStringLiteral("N"));
            painter.drawText(QRectF(origin.x() + east.x() - 8,
                                    origin.y() + east.y() - 9, 18, 18),
                             Qt::AlignCenter, QStringLiteral("E"));
        }

        if (allowed(PreviewExportLayer::ScaleBar) && scientificShowScaleBar_ &&
            scientificImageScaleArcsecondsPerPixel_ > 0.0) {
            const double desired = image_.width() *
                scientificImageScaleArcsecondsPerPixel_ / 5.0;
            const double power = std::pow(10.0, std::floor(std::log10(
                std::max(1.0e-6, desired))));
            const double normalized = desired / power;
            const double nice = normalized >= 5.0 ? 5.0 :
                                normalized >= 2.0 ? 2.0 : 1.0;
            const double arcseconds = nice * power;
            const double displayLength = arcseconds /
                scientificImageScaleArcsecondsPerPixel_ * displayScaleX;
            const QPointF start(fixedOverlayTarget.left() + 18,
                                fixedOverlayTarget.bottom() - 24);
            const QPointF end(start.x() + displayLength, start.y());
            painter.setPen(QPen(QColor("#dce7ef"), 2));
            painter.drawLine(start, end);
            painter.drawLine(start + QPointF(0, -4), start + QPointF(0, 4));
            painter.drawLine(end + QPointF(0, -4), end + QPointF(0, 4));
            painter.drawText(QRectF(start.x(), start.y() - 23,
                                    displayLength + 80, 20),
                             arcseconds >= 60.0
                                 ? tr("%1′").arg(arcseconds / 60.0, 0, 'f', 1)
                                 : tr("%1″").arg(arcseconds, 0, 'f', 1));
        }

        if (allowed(PreviewExportLayer::FrameInfo) && latestFrame_ && !targetPresentationSuppressed_) {
            const auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(
                latestFrame_->descriptor.utcReceivedAt.time_since_epoch()).count();
            const QString scientificText = tr("%1 · %2″/px · UTC %3")
                .arg(scientificTargetName_)
                .arg(scientificImageScaleArcsecondsPerPixel_, 0, 'f', 3)
                .arg(QDateTime::fromMSecsSinceEpoch(milliseconds, QTimeZone::UTC)
                         .toString(QStringLiteral("HH:mm:ss.zzz")));
            const QRectF infoRect(fixedOverlayTarget.left() + 12,
                                  fixedOverlayTarget.bottom() - 56, 310, 24);
            painter.fillRect(infoRect, QColor(0, 0, 0, 145));
            painter.setPen(QColor("#dce7ef"));
            painter.drawText(infoRect.adjusted(7, 0, -3, 0),
                             Qt::AlignVCenter, scientificText);
        }
    }

    if (allowed(PreviewExportLayer::MeasurementTools) && adcOverlayEnabled_ && adcOverlayValid_) {
        const QPointF origin = hasAnalysisOverlay_
            ? QPointF(target.left() + centroidX_ * displayScaleX,
                      target.top() + centroidY_ * displayScaleY)
            : target.center();
        constexpr double exaggeration = 15.0;
        const QPointF red = origin + QPointF(
            adcRedMinusGreen_.x() * displayScaleX * exaggeration,
            adcRedMinusGreen_.y() * displayScaleY * exaggeration);
        const QPointF blue = origin + QPointF(
            adcBlueMinusGreen_.x() * displayScaleX * exaggeration,
            adcBlueMinusGreen_.y() * displayScaleY * exaggeration);
        painter.setPen(QPen(QColor("#ff646e"), 2));
        painter.drawLine(origin, red);
        painter.drawEllipse(red, 3, 3);
        painter.setPen(QPen(QColor("#69a9ff"), 2));
        painter.drawLine(origin, blue);
        painter.drawEllipse(blue, 3, 3);
        painter.setPen(QColor("#dce7ef"));
        painter.drawText(QRectF(origin.x() + 7, origin.y() + 7, 110, 18),
                         tr("ADC 向量 ×15"));
    }

    if (allowed(PreviewExportLayer::MeasurementTools) && selectingRoi_) {
        const QRectF imageSelection(selectionStart_, selectionCurrent_);
        const QRectF normalized = imageSelection.normalized();
        const QRectF screenSelection(
            target.left() + normalized.left() * target.width() / image_.width(),
            target.top() + normalized.top() * target.height() / image_.height(),
            normalized.width() * target.width() / image_.width(),
            normalized.height() * target.height() / image_.height());
        painter.setPen(QPen(QColor("#ffbf47"), 1.5, Qt::DashLine));
        painter.setBrush(QColor(255, 191, 71, 35));
        painter.drawRect(screenSelection);
    }

    if (allowed(PreviewExportLayer::MeasurementTools) && (measurementValid_ || measuring_)) {
        const QPointF start(
            target.left() + measurementStart_.x() * displayScaleX,
            target.top() + measurementStart_.y() * displayScaleY);
        const QPointF end(
            target.left() + measurementEnd_.x() * displayScaleX,
            target.top() + measurementEnd_.y() * displayScaleY);
        const double dx = measurementEnd_.x() - measurementStart_.x();
        const double dy = measurementEnd_.y() - measurementStart_.y();
        const double pixels = std::hypot(dx, dy);
        const double radians = measurementOrientation_ * std::numbers::pi / 180.0;
        const QPointF north(std::sin(radians), -std::cos(radians));
        const double eastSign = measurementMirrorEast_ ? -1.0 : 1.0;
        const QPointF east(std::cos(radians) * eastSign,
                           std::sin(radians) * eastSign);
        const double northComponent = dx * north.x() + dy * north.y();
        const double eastComponent = dx * east.x() + dy * east.y();
        double positionAngle = std::atan2(eastComponent, northComponent) *
                               180.0 / std::numbers::pi;
        if (positionAngle < 0.0) positionAngle += 360.0;
        const double arcseconds = pixels * measurementImageScale_;
        painter.setPen(QPen(QColor("#ffe084"), 1.6));
        painter.setBrush(QColor("#ffe084"));
        painter.drawLine(start, end);
        painter.drawEllipse(start, 3.0, 3.0);
        painter.drawEllipse(end, 3.0, 3.0);
        const QString labelText = measurementImageScale_ > 0.0
            ? tr("%1 px · %2″ · PA %3°")
                  .arg(pixels, 0, 'f', 1)
                  .arg(arcseconds, 0, 'f', 2)
                  .arg(positionAngle, 0, 'f', 1)
            : tr("%1 px · PA %2°")
                  .arg(pixels, 0, 'f', 1)
                  .arg(positionAngle, 0, 'f', 1);
        const QPointF midpoint = (start + end) * 0.5;
        const QRectF label(midpoint.x() + 8, midpoint.y() - 26, 210, 23);
        painter.fillRect(label, QColor(0, 0, 0, 170));
        painter.setPen(QColor("#ffe9aa"));
        painter.drawText(label.adjusted(6, 0, -3, 0), Qt::AlignVCenter, labelText);
    }

    if (allowed(PreviewExportLayer::AnalysisAids) && transientMarkerEnabled_ && sequence_ >= transientMarkerSequence_ &&
        sequence_ - transientMarkerSequence_ <= 180) {
        const QPointF point(
            target.left() + transientMarkerX_ * displayScaleX,
            target.top() + transientMarkerY_ * displayScaleY);
        const qreal pulse = 10.0 + 4.0 * std::abs(std::sin(
            static_cast<double>(sequence_ - transientMarkerSequence_) * 0.18));
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(QColor("#ff4fd8"), 2.0));
        painter.drawEllipse(point, pulse, pulse);
        painter.drawLine(point + QPointF(-pulse - 7, 0),
                         point + QPointF(-pulse + 1, 0));
        painter.drawLine(point + QPointF(pulse - 1, 0),
                         point + QPointF(pulse + 7, 0));
        painter.drawLine(point + QPointF(0, -pulse - 7),
                         point + QPointF(0, -pulse + 1));
        painter.drawLine(point + QPointF(0, pulse - 1),
                         point + QPointF(0, pulse + 7));
        const QRectF label(point.x() + pulse + 8, point.y() - 13, 145, 24);
        painter.fillRect(label, QColor(0, 0, 0, 175));
        painter.setPen(QColor("#ff9aea"));
        painter.drawText(label.adjusted(5, 0, -3, 0), Qt::AlignVCenter,
                         tr("瞬变候选 %1σ")
                             .arg(transientMarkerSignificance_, 0, 'f', 1));
    }

    if (allowed(PreviewExportLayer::FrameInfo)) {
    const QString overlay = tr("%1 × %2   帧 #%3")
                                .arg(image_.width()).arg(image_.height()).arg(sequence_);
    const QRectF overlayRect(fixedOverlayTarget.left() + 12,
                             fixedOverlayTarget.top() + 10, 260, 28);
    painter.fillRect(overlayRect, QColor(0, 0, 0, 145));
    painter.setPen(QColor("#dce7ef"));
    painter.drawText(overlayRect.adjusted(8, 0, -4, 0), Qt::AlignVCenter, overlay);
    }
}

void PreviewWidget::wheelEvent(QWheelEvent* event)
{
    if (image_.isNull() || event->angleDelta().y() == 0) {
        QWidget::wheelEvent(event);
        return;
    }
    const auto oldTarget = imageTargetRect();
    const QPointF anchor = widgetToImage(event->position(), true);
    const double steps = event->angleDelta().y() / 120.0;
    zoomFactor_ = std::clamp(zoomFactor_ * std::pow(1.25, steps), 1.0, 32.0);
    if (zoomFactor_ <= 1.0001) {
        panOffset_ = {};
    } else {
        const double fitScale = std::min(
            static_cast<double>(width()) / image_.width(),
            static_cast<double>(height()) / image_.height());
        const double scale = fitScale * zoomFactor_;
        const QPointF desiredTopLeft = event->position() - anchor * scale;
        const QPointF centeredTopLeft(
            (width() - image_.width() * scale) * 0.5,
            (height() - image_.height() * scale) * 0.5);
        panOffset_ = desiredTopLeft - centeredTopLeft;
    }
    static_cast<void>(oldTarget);
    update();
    event->accept();
}

void PreviewWidget::mousePressEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton && !image_.isNull()) {
        if (measurementMode_) {
            measuring_ = true;
            measurementValid_ = false;
            measurementStart_ = widgetToImage(event->position(), true);
            measurementEnd_ = measurementStart_;
        } else if (roiSelectionEnabled_) {
            selectingRoi_ = true;
            selectionStart_ = widgetToImage(event->position(), true);
            selectionCurrent_ = selectionStart_;
        } else {
            const auto selected = std::find_if(
                lunarFeatureHitRegions_.crbegin(),
                lunarFeatureHitRegions_.crend(),
                [event](const LunarFeatureHitRegion& hit) {
                    return hit.screenBounds.adjusted(-2, -2, 2, 2)
                        .contains(event->position());
                });
            if (selected != lunarFeatureHitRegions_.crend()) {
                if (selectedLunarFeatureIndex_ &&
                    *selectedLunarFeatureIndex_ == selected->catalogIndex) {
                    selectedLunarFeatureIndex_.reset();
                } else {
                    selectedLunarFeatureIndex_ = selected->catalogIndex;
                }
                update();
                event->accept();
                return;
            }
            panning_ = true;
            lastMousePosition_ = event->position();
            setCursor(Qt::ClosedHandCursor);
        }
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void PreviewWidget::mouseMoveEvent(QMouseEvent* event)
{
    if (panning_) {
        panOffset_ += event->position() - lastMousePosition_;
        lastMousePosition_ = event->position();
        update();
        event->accept();
        return;
    }
    if (selectingRoi_) {
        selectionCurrent_ = widgetToImage(event->position(), true);
        update();
        event->accept();
        return;
    }
    if (measuring_) {
        measurementEnd_ = widgetToImage(event->position(), true);
        update();
        event->accept();
        return;
    }
    QWidget::mouseMoveEvent(event);
}

void PreviewWidget::mouseReleaseEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton && panning_) {
        panning_ = false;
        setCursor(Qt::OpenHandCursor);
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton && selectingRoi_) {
        selectingRoi_ = false;
        selectionCurrent_ = widgetToImage(event->position(), true);
        const double left = std::min(selectionStart_.x(), selectionCurrent_.x());
        const double top = std::min(selectionStart_.y(), selectionCurrent_.y());
        const double right = std::max(selectionStart_.x(), selectionCurrent_.x());
        const double bottom = std::max(selectionStart_.y(), selectionCurrent_.y());
        QRect selection(
            static_cast<int>(std::floor(left)), static_cast<int>(std::floor(top)),
            std::max(1, static_cast<int>(std::ceil(right)) - static_cast<int>(std::floor(left))),
            std::max(1, static_cast<int>(std::ceil(bottom)) - static_cast<int>(std::floor(top))));
        selection = selection.intersected(image_.rect());
        roiSelectionEnabled_ = false;
        setCursor(Qt::OpenHandCursor);
        update();
        if (selection.width() >= 2 && selection.height() >= 2 && roiSelectionHandler_) {
            roiSelectionHandler_(selection);
        }
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton && measuring_) {
        measuring_ = false;
        measurementEnd_ = widgetToImage(event->position(), true);
        const double dx = measurementEnd_.x() - measurementStart_.x();
        const double dy = measurementEnd_.y() - measurementStart_.y();
        const double pixels = std::hypot(dx, dy);
        measurementValid_ = pixels >= 0.5;
        if (measurementValid_ && measurementHandler_) {
            const double radians = measurementOrientation_ *
                                   std::numbers::pi / 180.0;
            const QPointF north(std::sin(radians), -std::cos(radians));
            const double eastSign = measurementMirrorEast_ ? -1.0 : 1.0;
            const QPointF east(std::cos(radians) * eastSign,
                               std::sin(radians) * eastSign);
            const double northComponent = dx * north.x() + dy * north.y();
            const double eastComponent = dx * east.x() + dy * east.y();
            double angle = std::atan2(eastComponent, northComponent) *
                           180.0 / std::numbers::pi;
            if (angle < 0.0) angle += 360.0;
            measurementHandler_(pixels, pixels * measurementImageScale_, angle);
        }
        update();
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

void PreviewWidget::contextMenuEvent(QContextMenuEvent* event)
{
    showPixelInspector(event->pos(), event->globalPos());
    event->accept();
}

void PreviewWidget::showPixelInspector(
    const QPointF& widgetPosition, const QPoint& globalPosition)
{
    if (image_.isNull()) return;
    const auto target = imageTargetRect();
    if (!target.contains(widgetPosition)) return;
    const QPointF imagePosition = widgetToImage(widgetPosition, true);
    const QPoint pixel(
        std::clamp(static_cast<int>(std::floor(imagePosition.x())), 0, image_.width() - 1),
        std::clamp(static_cast<int>(std::floor(imagePosition.y())), 0, image_.height() - 1));

    constexpr int radius = 7;
    const QRect sampleRect(pixel.x() - radius, pixel.y() - radius,
                           radius * 2 + 1, radius * 2 + 1);
    const QRect clipped = sampleRect.intersected(image_.rect());
    QImage enlarged = image_.copy(clipped).scaled(
        clipped.width() * 12, clipped.height() * 12,
        Qt::KeepAspectRatio, Qt::FastTransformation);
    QPainter magnifierPainter(&enlarged);
    const QPoint relative = pixel - clipped.topLeft();
    const QPoint center(relative.x() * 12 + 6, relative.y() * 12 + 6);
    magnifierPainter.setPen(QPen(QColor("#ffbf47"), 1));
    magnifierPainter.drawLine(center.x(), 0, center.x(), enlarged.height());
    magnifierPainter.drawLine(0, center.y(), enlarged.width(), center.y());
    magnifierPainter.end();

    QMenu menu(this);
    menu.setObjectName(QStringLiteral("previewPixelInspector"));
    auto* inspector = new QWidget(&menu);
    auto* layout = new QVBoxLayout(inspector);
    layout->setContentsMargins(8, 8, 8, 8);
    layout->setSpacing(5);
    auto* imageLabel = new QLabel(inspector);
    imageLabel->setPixmap(QPixmap::fromImage(enlarged));
    imageLabel->setAlignment(Qt::AlignCenter);
    auto* positionLabel = new QLabel(
        tr("位置  X %1 · Y %2\n%3")
            .arg(pixel.x()).arg(pixel.y()).arg(pixelDescription(pixel)), inspector);
    positionLabel->setAlignment(Qt::AlignCenter);
    layout->addWidget(imageLabel);
    layout->addWidget(positionLabel);
    auto* inspectorAction = new QWidgetAction(&menu);
    inspectorAction->setDefaultWidget(inspector);
    menu.addAction(inspectorAction);
    menu.addSeparator();
    auto* resetAction = menu.addAction(tr("适应窗口（100%）"));
    if (menu.exec(globalPosition) == resetAction) resetView();
}

} // namespace planetcapture::ui
