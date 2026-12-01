#include "lunar_reference_registration.hpp"

#include "planetcapture/core/frame_analyzer.hpp"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QImage>
#include <QPainter>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

std::uint32_t readU32(std::istream& stream)
{
    std::array<unsigned char, 4> bytes{};
    stream.read(reinterpret_cast<char*>(bytes.data()), bytes.size());
    if (!stream) throw std::runtime_error("unexpected end of SER header");
    return static_cast<std::uint32_t>(bytes[0]) |
        (static_cast<std::uint32_t>(bytes[1]) << 8U) |
        (static_cast<std::uint32_t>(bytes[2]) << 16U) |
        (static_cast<std::uint32_t>(bytes[3]) << 24U);
}

planetcapture::Frame readSerFrame(const std::filesystem::path& path,
                                  std::uint32_t frameIndex)
{
    std::ifstream stream(path, std::ios::binary);
    if (!stream) throw std::runtime_error("unable to open SER file");
    std::array<char, 14> magic{};
    stream.read(magic.data(), magic.size());
    if (std::string_view(magic.data(), magic.size()) != "LUCAM-RECORDER") {
        throw std::runtime_error("not a SER file");
    }
    static_cast<void>(readU32(stream));
    const auto colorId = readU32(stream);
    static_cast<void>(readU32(stream));
    const auto width = readU32(stream);
    const auto height = readU32(stream);
    const auto depth = readU32(stream);
    const auto frames = readU32(stream);
    if (width == 0 || height == 0 || frames == 0 || depth > 16 || colorId > 11) {
        throw std::runtime_error("diagnostic expects a mono/Bayer 8/16-bit SER");
    }
    const auto bytesPerPixel = depth > 8 ? 2U : 1U;
    const auto frameBytes = static_cast<std::size_t>(width) * height * bytesPerPixel;
    if (frameIndex >= frames) {
        throw std::runtime_error("SER frame index is out of range");
    }
    stream.seekg(178 + static_cast<std::streamoff>(frameBytes) * frameIndex,
                 std::ios::beg);
    auto data = std::make_shared<std::vector<std::byte>>(frameBytes);
    stream.read(reinterpret_cast<char*>(data->data()),
                static_cast<std::streamsize>(data->size()));
    if (!stream) throw std::runtime_error("unable to read SER frame");

    planetcapture::BayerPattern pattern = planetcapture::BayerPattern::None;
    if (colorId == 8) pattern = planetcapture::BayerPattern::Rggb;
    if (colorId == 9) pattern = planetcapture::BayerPattern::Grbg;
    if (colorId == 10) pattern = planetcapture::BayerPattern::Gbrg;
    if (colorId == 11) pattern = planetcapture::BayerPattern::Bggr;
    planetcapture::Frame frame;
    frame.descriptor.width = width;
    frame.descriptor.height = height;
    frame.descriptor.strideBytes = width * bytesPerPixel;
    frame.descriptor.pixelFormat = pattern == planetcapture::BayerPattern::None
        ? planetcapture::PixelFormat::Mono16
        : planetcapture::PixelFormat::Raw16;
    if (depth <= 8) frame.descriptor.pixelFormat = pattern == planetcapture::BayerPattern::None
        ? planetcapture::PixelFormat::Mono8 : planetcapture::PixelFormat::Raw8;
    frame.descriptor.bayerPattern = pattern;
    frame.data = std::move(data);
    return frame;
}

QImage sourceImage(const planetcapture::Frame& frame)
{
    QImage image(static_cast<int>(frame.descriptor.width),
                 static_cast<int>(frame.descriptor.height),
                 QImage::Format_Grayscale8);
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(frame.data->data());
    for (std::uint32_t y = 0; y < frame.descriptor.height; ++y) {
        auto* row = image.scanLine(static_cast<int>(y));
        const auto* source = bytes +
            static_cast<std::size_t>(y) * frame.descriptor.strideBytes;
        for (std::uint32_t x = 0; x < frame.descriptor.width; ++x) {
            row[x] = frame.descriptor.strideBytes == frame.descriptor.width
                ? source[x] : source[static_cast<std::size_t>(x) * 2U + 1U];
        }
    }
    return image;
}

bool usable(const planetcapture::FrameAnalysis& analysis)
{
    return analysis.objectDetected && analysis.equivalentDiameter >= 70.0 &&
        (!analysis.objectClipped || analysis.outlineFitReliable) &&
        std::isfinite(analysis.centroidX) &&
        std::isfinite(analysis.centroidY) &&
        std::isfinite(analysis.equivalentDiameter);
}

planetcapture::FrameAnalysis bestLimb(const planetcapture::Frame& frame)
{
    planetcapture::FrameAnalysis best;
    double bestRank = -std::numeric_limits<double>::infinity();
    for (const double threshold : {0.08, 0.12, 0.18, 0.24, 0.32, 0.42}) {
        const auto candidate = planetcapture::analyzeFrame(frame, {}, threshold);
        if (!usable(candidate)) continue;
        const double normalizedResidual = candidate.equivalentDiameter > 0.0
            ? candidate.outlineFitRmsPixels / candidate.equivalentDiameter : 1.0;
        const double rank = (candidate.objectClipped ? 1.0 : 1.5) +
            candidate.outlineAngularCoverage * 8.0 - normalizedResidual * 80.0;
        if (rank > bestRank) {
            best = candidate;
            bestRank = rank;
        }
    }
    return best;
}

QImage cropReferenceToDisc(const QImage& source)
{
    const auto image = source.convertToFormat(QImage::Format_RGB32);
    const double centerX = (image.width() - 1) * 0.5;
    const double centerY = (image.height() - 1) * 0.5;
    const int maximumRadius = std::max(
        1, std::min(image.width(), image.height()) / 2 - 1);
    std::vector<int> radialBrightCounts(
        static_cast<std::size_t>(maximumRadius + 1), 0);
    for (int y = 0; y < image.height(); ++y) {
        const auto* row = reinterpret_cast<const QRgb*>(image.constScanLine(y));
        for (int x = 0; x < image.width(); ++x) {
            if (std::max({qRed(row[x]), qGreen(row[x]), qBlue(row[x])}) < 12) continue;
            const int radius = static_cast<int>(std::lround(
                std::hypot(x - centerX, y - centerY)));
            if (radius >= 0 && radius <= maximumRadius) {
                ++radialBrightCounts[static_cast<std::size_t>(radius)];
            }
        }
    }
    int radius = maximumRadius;
    while (radius > maximumRadius * 0.30 &&
           radialBrightCounts[static_cast<std::size_t>(radius)] < 3) --radius;
    radius = std::clamp(radius + 2,
                        static_cast<int>(maximumRadius * 0.30), maximumRadius);
    const int left = std::clamp(static_cast<int>(std::lround(centerX)) - radius,
                                0, image.width() - 1);
    const int top = std::clamp(static_cast<int>(std::lround(centerY)) - radius,
                               0, image.height() - 1);
    const int side = std::min({radius * 2 + 1,
                               image.width() - left, image.height() - top});
    return image.copy(left, top, side, side);
}

QImage overlay(const QImage& source, const QImage& reference,
               const planetcapture::ui::LunarReferenceRegistrationResult& result)
{
    auto output = source.convertToFormat(QImage::Format_ARGB32);
    QPainter painter(&output);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.setOpacity(0.48);
    painter.translate(result.refinedLunarCenterPixels);
    painter.rotate(result.rawReferenceRotationDegrees);
    if (result.mirrored) painter.scale(-1.0, 1.0);
    const double radius = result.refinedLunarRadiusPixels;
    painter.drawImage(QRectF(-radius, -radius, radius * 2.0, radius * 2.0),
                      reference);
    painter.end();
    return output;
}

QImage colourResidual(
    const QImage& source, const QImage& reference,
    const planetcapture::ui::LunarReferenceRegistrationResult& result)
{
    QImage aligned(source.size(), QImage::Format_Grayscale8);
    aligned.fill(0);
    QPainter alignPainter(&aligned);
    alignPainter.setRenderHint(QPainter::SmoothPixmapTransform);
    alignPainter.translate(result.refinedLunarCenterPixels);
    alignPainter.rotate(result.rawReferenceRotationDegrees);
    if (result.mirrored) alignPainter.scale(-1.0, 1.0);
    const double radius = result.refinedLunarRadiusPixels;
    alignPainter.drawImage(QRectF(-radius, -radius, radius * 2.0,
                                  radius * 2.0), reference);
    alignPainter.end();

    const auto graySource = source.convertToFormat(QImage::Format_Grayscale8);
    QImage output(source.size(), QImage::Format_RGB32);
    for (int y = 0; y < output.height(); ++y) {
        const auto* sourceRow = graySource.constScanLine(y);
        const auto* referenceRow = aligned.constScanLine(y);
        auto* outputRow = reinterpret_cast<QRgb*>(output.scanLine(y));
        for (int x = 0; x < output.width(); ++x) {
            outputRow[x] = qRgb(sourceRow[x], referenceRow[x], referenceRow[x]);
        }
    }
    return output;
}

void print(const char* name,
           const planetcapture::ui::LunarReferenceRegistrationResult& result)
{
    std::cout << name
              << " valid=" << result.valid
              << " rawAngle=" << result.rawReferenceRotationDegrees
              << " mirror=" << result.mirrored
              << " score=" << result.score
              << " runnerUp=" << result.runnerUpScore
              << " margin=" << result.ambiguityMargin
              << " visible=" << result.visibleFraction
              << " samples=" << result.comparedSamples
              << " patches=" << result.matchedFeaturePatches
              << " patchScore=" << result.meanFeaturePatchScore
              << " center=" << result.refinedLunarCenterPixels.x()
              << ',' << result.refinedLunarCenterPixels.y()
              << " radius=" << result.refinedLunarRadiusPixels << '\n';
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication application(argc, argv);
    const auto arguments = application.arguments();
    if (arguments.size() < 4 || arguments.size() > 10) {
        std::cerr << "usage: diagnostic input.ser reference-image output-directory "
                     "[frame-index [expected-radius [crop-x crop-y crop-width crop-height]]]\n";
        return 2;
    }
    try {
        const auto frame = readSerFrame(
            std::filesystem::path(arguments.at(1).toStdWString()),
            arguments.size() >= 5 ? arguments.at(4).toUInt() : 0U);
        auto lunarImage = sourceImage(frame);
        if (arguments.size() == 10)
            lunarImage = lunarImage.copy(arguments.at(6).toInt(), arguments.at(7).toInt(),
                arguments.at(8).toInt(), arguments.at(9).toInt());
        QFile referenceFile(arguments.at(2));
        if (!referenceFile.open(QIODevice::ReadOnly)) throw std::runtime_error("reference open failed");
        const auto rawReference = planetcapture::ui::decodeLunarReferenceImage(referenceFile.readAll());
        if (rawReference.isNull()) throw std::runtime_error("reference decode failed");
        const auto reference = cropReferenceToDisc(rawReference);
        QDir().mkpath(arguments.at(3));
        QElapsedTimer timer;
        timer.start();
        const auto result = planetcapture::ui::registerLunarSurfaceFeatures(
            lunarImage, reference, 0.0, qEnvironmentVariableIntValue("PLANETCAPTURE_LUNAR_TEST_MIRROR") != 0,
            arguments.size() >= 6 ? arguments.at(5).toDouble() : 0.0);
        print("surface", result);
        std::cout << "elapsedMs=" << timer.elapsed() << " "
                  << result.diagnostic.toUtf8().constData() << '\n';
        const auto output = arguments.at(3);
        lunarImage.save(output + "/source.png");
        reference.save(output + "/reference.png");
        if (result.valid) {
            overlay(lunarImage, reference, result).save(output + "/overlay.png");
            colourResidual(lunarImage, reference, result).save(output + "/red-cyan.png");
        }
        QImage proof(1600, 800, QImage::Format_RGB32);
        proof.fill(Qt::black);
        QPainter painter(&proof);
        const double leftScale = std::min(780.0 / lunarImage.width(), 780.0 / lunarImage.height());
        const double rightScale = std::min(780.0 / reference.width(), 780.0 / reference.height());
        painter.drawImage(QRectF(0, 0, lunarImage.width() * leftScale, lunarImage.height() * leftScale), lunarImage);
        painter.drawImage(QRectF(810, 0, reference.width() * rightScale, reference.height() * rightScale), reference);
        for (qsizetype n = 0; n < result.matchedSourcePoints.size(); ++n) {
            const auto left = result.matchedSourcePoints[n] * leftScale;
            const auto right = result.matchedReferencePoints[n] * rightScale + QPointF(810, 0);
            painter.setPen(QColor::fromHsv(static_cast<int>((n * 37) % 360), 220, 255, 150));
            painter.drawLine(left, right);
            painter.drawEllipse(left, 3, 3);
            painter.drawEllipse(right, 3, 3);
        }
        painter.end();
        proof.save(output + "/feature-matches.png");
        QJsonObject json{{"valid", result.valid}, {"angle", result.rawReferenceRotationDegrees},
            {"radius", result.refinedLunarRadiusPixels}, {"centerX", result.refinedLunarCenterPixels.x()},
            {"centerY", result.refinedLunarCenterPixels.y()}, {"inliers", result.matchedFeaturePatches},
            {"candidateMatches", result.candidateMatches}, {"coverage", result.inlierCoverage},
            {"rmsPixels", result.reprojectionRmsPixels}, {"correlation", result.score},
            {"diagnostic", result.diagnostic}};
        QFile report(output + "/result.json");
        if (report.open(QIODevice::WriteOnly)) report.write(QJsonDocument(json).toJson());
        return result.valid ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
