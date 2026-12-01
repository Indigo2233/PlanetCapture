#include "mosaic_registration.hpp"

#include <QColor>
#include <QImage>

#include <cmath>
#include <iostream>

namespace {

QImage texturedFrame()
{
    QImage image(256, 256, QImage::Format_Grayscale8);
    for (int y = 0; y < image.height(); ++y) {
        auto* line = image.scanLine(y);
        for (int x = 0; x < image.width(); ++x) {
            const int radial = static_cast<int>(std::hypot(x - 83, y - 109));
            const int ridges = ((x * 17 + y * 29 + (x * y) % 47) ^
                                (radial * 13)) & 0xff;
            line[x] = static_cast<unsigned char>(18 + ridges * 3 / 4);
        }
    }
    return image;
}

QImage cameraMoved(const QImage& first, int cameraDx, int cameraDy)
{
    QImage second(first.size(), first.format());
    second.fill(7);
    // When the camera centre moves +X/+Y, fixed scene detail moves -X/-Y.
    for (int y = 0; y < second.height(); ++y) {
        auto* output = second.scanLine(y);
        const int sourceY = y + cameraDy;
        if (sourceY < 0 || sourceY >= first.height()) continue;
        const auto* input = first.constScanLine(sourceY);
        for (int x = 0; x < second.width(); ++x) {
            const int sourceX = x + cameraDx;
            if (sourceX >= 0 && sourceX < first.width()) output[x] = input[sourceX];
        }
    }
    return second;
}

bool checkShift(int dx, int dy)
{
    const auto first = texturedFrame();
    const auto result = planetcapture::ui::registerMosaicTranslation(
        first, cameraMoved(first, dx, dy),
        {.expectedDisplacementPixels = QPointF(dx, dy),
         .tolerancePixels = 46.0});
    const bool correct = result.valid &&
        std::abs(result.cameraCenterDisplacementPixels.x() - dx) <= 3.0 &&
        std::abs(result.cameraCenterDisplacementPixels.y() - dy) <= 3.0;
    if (!correct) {
        std::cerr << "Expected camera displacement " << dx << ',' << dy
                  << ", got " << result.cameraCenterDisplacementPixels.x()
                  << ',' << result.cameraCenterDisplacementPixels.y()
                  << " score=" << result.score
                  << " overlap=" << result.overlap << '\n';
    }
    return correct;
}

} // namespace

int main()
{
    bool okay = true;
    okay = checkShift(48, 30) && okay;
    okay = checkShift(-44, 26) && okay;
    okay = checkShift(38, -34) && okay;
    okay = checkShift(-48, -24) && okay;

    // A clipped-limb calibration may predict only half the true movement.
    // Rich, well-overlapped surface detail must still carry the next tile.
    const auto underestimated = planetcapture::ui::registerMosaicTranslation(
        texturedFrame(), cameraMoved(texturedFrame(), 62, 36),
        {.expectedDisplacementPixels = QPointF(18, 20),
         .tolerancePixels = 40.0});
    if (!underestimated.valid ||
        std::abs(underestimated.cameraCenterDisplacementPixels.x() - 62) > 3.0 ||
        std::abs(underestimated.cameraCenterDisplacementPixels.y() - 36) > 3.0) {
        std::cerr << "Strong texture should override an inaccurate move hint: "
                  << underestimated.cameraCenterDisplacementPixels.x() << ','
                  << underestimated.cameraCenterDisplacementPixels.y()
                  << " score=" << underestimated.score
                  << " overlap=" << underestimated.overlap << '\n';
        okay = false;
    }

    QImage blank(256, 256, QImage::Format_Grayscale8);
    blank.fill(0);
    const auto blankResult = planetcapture::ui::registerMosaicTranslation(blank, blank);
    if (blankResult.valid) {
        std::cerr << "Blank frames must not produce a valid mosaic registration\n";
        okay = false;
    }
    return okay ? 0 : 1;
}
