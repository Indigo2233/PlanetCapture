#include "lunar_reference_registration.hpp"

#include <QImage>
#include <QLineF>
#include <QPainter>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <numbers>

namespace {

double signedDegrees(double value)
{
    return std::remainder(value, 360.0);
}

QImage syntheticReference()
{
    constexpr int size = 512;
    QImage image(size, size, QImage::Format_ARGB32);
    image.fill(qRgb(3, 3, 3));
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(142, 142, 142));
    painter.drawEllipse(QRectF(1, 1, size - 2, size - 2));
    const struct Feature { double x; double y; double radius; int gray; } features[] = {
        {-0.62, -0.61, 0.13, 58}, {-0.31, -0.72, 0.075, 212},
        { 0.02, -0.68, 0.10, 75}, { 0.39, -0.73, 0.055, 222},
        { 0.68, -0.51, 0.12, 82}, {-0.73, -0.22, 0.08, 220},
        {-0.43, -0.13, 0.17, 69}, {-0.04, -0.33, 0.065, 230},
        { 0.27, -0.22, 0.14, 61}, { 0.61, -0.05, 0.07, 218},
        {-0.69,  0.19, 0.11, 73}, {-0.28,  0.26, 0.055, 232},
        { 0.08,  0.09, 0.18, 78}, { 0.48,  0.27, 0.09, 224},
        { 0.73,  0.39, 0.055, 54}, {-0.53,  0.57, 0.13, 66},
        {-0.12,  0.68, 0.08, 220}, { 0.22,  0.55, 0.055, 62},
        { 0.55,  0.67, 0.12, 205}
    };
    for (const auto& feature : features) {
        const QPointF center((feature.x + 1.0) * size * 0.5,
                             (feature.y + 1.0) * size * 0.5);
        const double radius = feature.radius * size * 0.5;
        painter.setBrush(QColor(feature.gray, feature.gray, feature.gray));
        painter.drawEllipse(center, radius, radius * 0.72);
        painter.setBrush(QColor(std::clamp(feature.gray + 38, 0, 255),
                                std::clamp(feature.gray + 38, 0, 255),
                                std::clamp(feature.gray + 38, 0, 255)));
        painter.drawEllipse(center + QPointF(radius * 0.14, -radius * 0.09),
                            radius * 0.43, radius * 0.31);
    }
    painter.end();
    return image;
}

int graySample(const QImage& image, double nx, double ny)
{
    const double x = (nx + 1.0) * image.width() * 0.5 - 0.5;
    const double y = (ny + 1.0) * image.height() * 0.5 - 0.5;
    if (x < 0.0 || y < 0.0 || x >= image.width() - 1.0 ||
        y >= image.height() - 1.0) return 0;
    const int x0 = static_cast<int>(std::floor(x));
    const int y0 = static_cast<int>(std::floor(y));
    const double fx = x - x0;
    const double fy = y - y0;
    const auto at = [&](int px, int py) {
        return static_cast<double>(qGray(image.pixel(px, py)));
    };
    return static_cast<int>(std::lround(
        (1.0 - fy) * ((1.0 - fx) * at(x0, y0) + fx * at(x0 + 1, y0)) +
        fy * ((1.0 - fx) * at(x0, y0 + 1) + fx * at(x0 + 1, y0 + 1))));
}

QImage transformedLocal(const QImage& reference, const QPointF& center,
                        double radius, double angleDegrees, bool mirrored,
                        QSize size)
{
    QImage image(size, QImage::Format_RGB32);
    image.fill(qRgb(5, 5, 5));
    const double angle = angleDegrees * std::numbers::pi / 180.0;
    const double cosine = std::cos(angle);
    const double sine = std::sin(angle);
    for (int y = 0; y < image.height(); ++y) {
        auto* row = reinterpret_cast<QRgb*>(image.scanLine(y));
        for (int x = 0; x < image.width(); ++x) {
            const double nx = (x + 0.5 - center.x()) / radius;
            const double ny = (y + 0.5 - center.y()) / radius;
            if (nx * nx + ny * ny > 1.0) continue;
            double rx = cosine * nx + sine * ny;
            const double ry = -sine * nx + cosine * ny;
            if (mirrored) rx = -rx;
            const int value = graySample(reference, rx, ry);
            const int noise = ((x * 17 + y * 31) % 7) - 3;
            const int adjusted = std::clamp(
                static_cast<int>(std::lround(255.0 *
                    std::pow(std::clamp(value / 255.0, 0.0, 1.0), 0.82))) +
                    noise, 0, 255);
            row[x] = qRgb(adjusted,
                          std::clamp(adjusted + 7, 0, 255),
                          std::clamp(adjusted - 5, 0, 255));
        }
    }
    return image;
}

bool runCase(bool mirrored)
{
    std::cerr << "starting registration mirrored=" << mirrored << '\n';
    const auto reference = syntheticReference();
    const QPointF center(248.0, 820.0);
    constexpr double radius = 650.0;
    constexpr double rawAngle = 67.35;
    constexpr double referenceNorth = -11.8;
    const auto local = transformedLocal(reference, center, radius, rawAngle,
                                        mirrored, QSize(496, 420));
    const QPointF inaccurateCenter = center + QPointF(10.0, -7.0);
    constexpr double inaccurateRadius = radius * 1.015;
    const auto result = planetcapture::ui::registerLunarReference(
        local, inaccurateCenter, inaccurateRadius, reference, referenceNorth,
        mirrored);
    const double expectedNorth = signedDegrees(
        mirrored ? rawAngle - referenceNorth : rawAngle + referenceNorth);
    const double error = std::abs(signedDegrees(
        result.northClockwiseDegrees - expectedNorth));
    const double centerError = QLineF(
        result.refinedLunarCenterPixels, center).length();
    const double radiusError = std::abs(
        result.refinedLunarRadiusPixels - radius);
    std::cerr << "finished registration mirrored=" << mirrored
              << " angleError=" << error
              << " centerError=" << centerError
              << " radiusError=" << radiusError
              << " correctionX=" << result.centerCorrectionNormalized.x()
              << " correctionY=" << result.centerCorrectionNormalized.y()
              << " radiusScale=" << result.radiusCorrectionScale
              << " score=" << result.score
              << " margin=" << result.ambiguityMargin << '\n';
    if (!result.valid || result.mirrored != mirrored || error > 1.5 ||
        centerError > 15.0 || radiusError > 8.0 ||
        result.runnerUpScore > result.score + 1.0e-9 ||
        result.visibleFraction < 0.05 || result.visibleFraction > 0.25) {
        std::cerr << "registration failed mirrored=" << mirrored
                  << " valid=" << result.valid
                  << " gotMirror=" << result.mirrored
                  << " north=" << result.northClockwiseDegrees
                  << " expected=" << expectedNorth
                  << " error=" << error
                  << " centerError=" << centerError
                  << " radiusError=" << radiusError
                  << " score=" << result.score
                  << " margin=" << result.ambiguityMargin
                  << " visible=" << result.visibleFraction
                  << " samples=" << result.comparedSamples << '\n';
        return false;
    }
    return true;
}

} // namespace

int main(int argc, char** argv)
{
    static_cast<void>(argc);
    static_cast<void>(argv);
    const auto diskCenter =
        planetcapture::ui::projectSelenographicCoordinate(
            -5.12, -2.28, -5.12, -2.28, 500.0);
    const auto hiddenFarSide =
        planetcapture::ui::projectSelenographicCoordinate(
            174.88, 2.28, -5.12, -2.28, 500.0);
    const auto primeMeridian =
        planetcapture::ui::projectSelenographicCoordinate(
            0.0, 0.0, -5.12, -2.28, 500.0);
    const bool projectionValid = diskCenter &&
        QLineF(*diskCenter, QPointF{}).length() < 1.0e-6 &&
        !hiddenFarSide && primeMeridian && primeMeridian->x() > 40.0;
    if (!projectionValid) {
        std::cerr << "selenographic libration projection failed\n";
        return 1;
    }
    const bool precedenceValid =
        planetcapture::ui::shouldUseLunarFeatureCalibration(
            true, true, true, true) &&
        planetcapture::ui::shouldUseLunarFeatureCalibration(
            true, true, false, false) &&
        !planetcapture::ui::shouldUseLunarFeatureCalibration(
            true, true, false, true) &&
        !planetcapture::ui::shouldUseLunarFeatureCalibration(
            false, true, true, true) &&
        !planetcapture::ui::shouldUseLunarFeatureCalibration(
            true, false, true, false);
    if (!precedenceValid) {
        std::cerr << "lunar feature/WCS precedence failed\n";
        return 1;
    }
    return runCase(false) && runCase(true) ? 0 : 1;
}
