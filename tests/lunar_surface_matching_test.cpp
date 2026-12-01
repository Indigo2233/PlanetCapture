#include "lunar_reference_registration.hpp"
#include <QCoreApplication>
#include <QImage>
#include <QPainter>
#include <QRandomGenerator>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool value, const char* message)
{
    if (!value) throw std::runtime_error(message);
}

QImage atlas()
{
    QImage image(1536, 1536, QImage::Format_RGB32);
    QRandomGenerator random(31753);
    for (int y = 0; y < image.height(); ++y) {
        auto* row = reinterpret_cast<QRgb*>(image.scanLine(y));
        for (int x = 0; x < image.width(); ++x) {
            const int gray = std::hypot(x - 767.5, y - 767.5) < 756
                ? 110 + static_cast<int>(random.bounded(25U)) : 0;
            row[x] = qRgb(gray, gray, gray);
        }
    }
    QPainter p(&image);
    p.setRenderHint(QPainter::Antialiasing);
    for (int n = 0; n < 900; ++n) {
        const QPointF center(70 + random.bounded(1390U), 70 + random.bounded(1390U));
        if (std::hypot(center.x() - 768, center.y() - 768) > 710) continue;
        const double radius = 3 + random.bounded(24U);
        p.setBrush(QColor(35 + random.bounded(45U), 35, 35));
        p.setPen(QPen(QColor(170 + random.bounded(60U), 180, 170), 1.5));
        p.drawEllipse(center, radius, radius * (0.5 + random.generateDouble() * 0.5));
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(190, 180, 180));
        p.drawEllipse(center + QPointF(radius * 0.3, -radius * 0.2), radius * 0.18, radius * 0.1);
    }
    return image;
}

QImage local(const QImage& reference, QPointF center, double radius, double angle, bool mirror)
{
    QImage output(620, 520, QImage::Format_RGB32);
    output.fill(Qt::black);
    QPainter painter(&output);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.translate(center);
    painter.rotate(angle);
    if (mirror) painter.scale(-1, 1);
    painter.drawImage(QRectF(-radius, -radius, radius * 2, radius * 2), reference);
    return output;
}
} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    try {
        const auto reference = atlas();
        // A small interior field: the full-disc centre is outside the image
        // and every source corner is well inside the disc. No arc is present.
        const QPointF center(-150, 250);
        constexpr double radius = 1530;
        for (const auto [angle, mirrored] : {std::pair{137.0, false},
                                             std::pair{-83.0, true}}) {
            const auto image = local(reference, center, radius, angle, mirrored);
            const auto result = planetcapture::ui::registerLunarSurfaceFeatures(
                image, reference, 17.0, mirrored, radius);
            std::cout << result.diagnostic.toUtf8().constData() << '\n';
            require(result.valid, "interior-only surface match failed");
            require(std::abs(std::remainder(result.rawReferenceRotationDegrees - angle, 360)) < 0.35,
                    "large rotation was not recovered");
            require(std::hypot(result.refinedLunarCenterPixels.x() - center.x(),
                               result.refinedLunarCenterPixels.y() - center.y()) < 4.0,
                    "unknown off-frame centre was not recovered");
            require(std::abs(result.refinedLunarRadiusPixels / radius - 1) < 0.004,
                    "surface scale was not recovered");
            require(result.mirrored == mirrored, "manual mirror was changed");
        }
        const auto image = local(reference, center, radius, 137, false);
        const auto wrongScale = planetcapture::ui::registerLunarSurfaceFeatures(
            image, reference, 0, false, radius * 0.5);
        require(!wrongScale.valid, "implausible optics scale accepted");
        const auto wrongMirror = planetcapture::ui::registerLunarSurfaceFeatures(
            image, reference, 0, true, radius);
        require(!wrongMirror.valid, "mirror was automatically searched despite manual setting");
        QImage blank(600, 500, QImage::Format_Grayscale8);
        blank.fill(120);
        require(!planetcapture::ui::registerLunarSurfaceFeatures(blank, reference, 0, false).valid,
                "textureless image accepted");
        require(!planetcapture::ui::registerLunarSurfaceFeatures({}, reference, 0, false).valid,
                "missing source accepted");
        std::cout << "lunar surface tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
