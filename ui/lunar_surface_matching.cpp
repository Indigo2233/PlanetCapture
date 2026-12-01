#include "lunar_reference_registration.hpp"

#include <opencv2/calib3d.hpp>
#include <opencv2/features2d.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <set>

namespace planetcapture::ui {
namespace {

cv::Mat grayImage(const QImage& image)
{
    const auto gray = image.convertToFormat(QImage::Format_Grayscale8);
    return cv::Mat(gray.height(), gray.width(), CV_8UC1,
                   const_cast<uchar*>(gray.constBits()), gray.bytesPerLine()).clone();
}

cv::Mat surfaceMask(const cv::Mat& image)
{
    cv::Mat mask;
    cv::threshold(image, mask, 7, 255, cv::THRESH_BINARY);
    // Remove sharp image boundaries, disk limb and terminator. They are not
    // surface landmarks and must not dominate an interior tile's solution.
    cv::erode(mask, mask, cv::getStructuringElement(cv::MORPH_ELLIPSE, {13, 13}));
    mask.rowRange(0, std::min(8, mask.rows)).setTo(0);
    mask.rowRange(std::max(0, mask.rows - 8), mask.rows).setTo(0);
    mask.colRange(0, std::min(8, mask.cols)).setTo(0);
    mask.colRange(std::max(0, mask.cols - 8), mask.cols).setTo(0);
    return mask;
}

cv::Mat contrastImage(const cv::Mat& gray, int variant)
{
    cv::Mat result;
    if (variant == 0) {
        cv::createCLAHE(2.0, {12, 12})->apply(gray, result);
    } else {
        cv::Mat slow, input;
        gray.convertTo(input, CV_32F);
        cv::GaussianBlur(input, slow, {}, 12.0);
        cv::Mat local = input - slow;
        // This representation removes uneven illumination / broad albedo
        // differences while keeping signed crater rims and terrain relief.
        local.convertTo(result, CV_8U, 3.0, 128.0);
    }
    cv::GaussianBlur(result, result, {}, 0.6);
    return result;
}

void rootDescriptors(cv::Mat& descriptors)
{
    for (int row = 0; row < descriptors.rows; ++row) {
        auto* values = descriptors.ptr<float>(row);
        double sum = 1.0e-12;
        for (int col = 0; col < descriptors.cols; ++col) sum += std::abs(values[col]);
        for (int col = 0; col < descriptors.cols; ++col)
            values[col] = static_cast<float>(std::sqrt(values[col] / sum));
    }
}

double textureCorrelation(const cv::Mat& source, const cv::Mat& reference,
                          const cv::Mat& transform)
{
    cv::Mat warped, valid, refMask = surfaceMask(reference);
    cv::warpAffine(reference, warped, transform, source.size(), cv::INTER_LINEAR);
    cv::warpAffine(refMask, valid, transform, source.size(), cv::INTER_NEAREST);
    cv::bitwise_and(valid, surfaceMask(source), valid);
    cv::Mat sourceFloat, refFloat, smooth;
    source.convertTo(sourceFloat, CV_32F);
    warped.convertTo(refFloat, CV_32F);
    cv::GaussianBlur(sourceFloat, smooth, {}, 4.0);
    sourceFloat -= smooth;
    cv::GaussianBlur(refFloat, smooth, {}, 4.0);
    refFloat -= smooth;
    double xx = 0, yy = 0, xy = 0;
    int samples = 0;
    for (int y = 10; y < source.rows - 10; y += 3) {
        for (int x = 10; x < source.cols - 10; x += 3) {
            if (!valid.at<uchar>(y, x)) continue;
            const double a = sourceFloat.at<float>(y, x);
            const double b = refFloat.at<float>(y, x);
            xx += a * a; yy += b * b; xy += a * b; ++samples;
        }
    }
    return samples >= 300 && xx * yy > 0 ? xy / std::sqrt(xx * yy) : -1.0;
}

LunarReferenceRegistrationResult matchVariant(
    const cv::Mat& source, const cv::Mat& reference, double sourceScale,
    double referenceScale, QSize originalReferenceSize, double refNorth,
    bool mirrored, double expectedRadius, int variant)
{
    LunarReferenceRegistrationResult result;
    result.surfaceFeatureMatch = true;
    result.mirrored = mirrored;
    auto sift = cv::SIFT::create(18000, 3, 0.015, 12.0, 1.6);
    std::vector<cv::KeyPoint> sourceKeys, refKeys;
    cv::Mat sourceDescriptors, refDescriptors;
    sift->detectAndCompute(contrastImage(source, variant), surfaceMask(source),
                           sourceKeys, sourceDescriptors);
    sift->detectAndCompute(contrastImage(reference, variant), surfaceMask(reference),
                           refKeys, refDescriptors);
    result.sourceKeypoints = static_cast<int>(sourceKeys.size());
    result.referenceKeypoints = static_cast<int>(refKeys.size());
    if (sourceKeys.size() < 12 || refKeys.size() < 12) {
        result.diagnostic = QStringLiteral("地表纹理不足：拍摄/参考特征点 %1 / %2")
            .arg(result.sourceKeypoints).arg(result.referenceKeypoints);
        return result;
    }
    rootDescriptors(sourceDescriptors);
    rootDescriptors(refDescriptors);
    cv::FlannBasedMatcher matcher;
    std::vector<std::vector<cv::DMatch>> pairs, reversePairs;
    matcher.knnMatch(sourceDescriptors, refDescriptors, pairs, 2);
    matcher.knnMatch(refDescriptors, sourceDescriptors, reversePairs, 2);
    std::vector<cv::Point2f> from, to;
    for (const auto& pair : pairs) {
        if (pair.size() != 2 || pair[0].distance >= 0.80F * pair[1].distance) continue;
        const auto& match = pair[0];
        const auto& reverse = reversePairs[match.trainIdx];
        if (reverse.empty() || reverse[0].trainIdx != match.queryIdx) continue;
        from.push_back(refKeys[match.trainIdx].pt);
        to.push_back(sourceKeys[match.queryIdx].pt);
    }
    result.candidateMatches = static_cast<int>(from.size());
    if (from.size() < 10) {
        result.diagnostic = QStringLiteral("地表候选匹配不足：%1 对；请使用同观测时刻的高分辨率参考图")
            .arg(from.size());
        return result;
    }
    cv::Mat inliers;
    const auto matrix = cv::estimateAffinePartial2D(
        from, to, inliers, cv::RANSAC, 3.0, 12000, 0.999, 15);
    if (matrix.empty()) {
        result.diagnostic = QStringLiteral("地表匹配点不能形成一致的旋转/缩放/位移");
        return result;
    }
    const double a = matrix.at<double>(0, 0), b = matrix.at<double>(1, 0);
    const double fittedScale = std::hypot(a, b);
    const double fullScale = fittedScale * referenceScale / sourceScale;
    result.refinedLunarRadiusPixels = fullScale * originalReferenceSize.width() * 0.5;
    result.rawReferenceRotationDegrees = std::atan2(b, a) * 180.0 / std::numbers::pi;
    result.northClockwiseDegrees = std::remainder(
        result.rawReferenceRotationDegrees + (mirrored ? -refNorth : refNorth), 360.0);
    const cv::Point2d referenceCenter((reference.cols - 1) * 0.5,
                                     (reference.rows - 1) * 0.5);
    result.refinedLunarCenterPixels = QPointF(
        (a * referenceCenter.x - b * referenceCenter.y + matrix.at<double>(0, 2) + 0.5) / sourceScale,
        (b * referenceCenter.x + a * referenceCenter.y + matrix.at<double>(1, 2) + 0.5) / sourceScale);
    std::vector<cv::Point2f> support;
    double residual = 0;
    std::set<std::pair<int, int>> sourceCells;
    for (std::size_t i = 0; i < from.size(); ++i) {
        if (!inliers.at<uchar>(static_cast<int>(i))) continue;
        const double dx = a * from[i].x - b * from[i].y + matrix.at<double>(0, 2) - to[i].x;
        const double dy = b * from[i].x + a * from[i].y + matrix.at<double>(1, 2) - to[i].y;
        residual += dx * dx + dy * dy;
        support.push_back(to[i]);
        sourceCells.emplace(static_cast<int>(to[i].x / 24), static_cast<int>(to[i].y / 24));
        result.matchedSourcePoints.push_back(QPointF((to[i].x + 0.5) / sourceScale,
                                                    (to[i].y + 0.5) / sourceScale));
        double rx = (from[i].x + 0.5) / referenceScale;
        if (mirrored) rx = originalReferenceSize.width() - rx;
        result.matchedReferencePoints.push_back(QPointF(rx, (from[i].y + 0.5) / referenceScale));
    }
    result.matchedFeaturePatches = static_cast<int>(support.size());
    result.comparedSamples = result.candidateMatches;
    result.reprojectionRmsPixels = support.empty() ? 999.0
        : std::sqrt(residual / support.size()) / sourceScale;
    if (support.size() >= 3) {
        std::vector<cv::Point2f> hull;
        cv::convexHull(support, hull);
        result.inlierCoverage = cv::contourArea(hull) / source.total();
    }
    result.score = textureCorrelation(source, reference, matrix);
    result.meanFeaturePatchScore = static_cast<double>(support.size()) / from.size();
    result.visibleFraction = std::min(1.0, source.total() /
        (std::numbers::pi * std::pow(result.refinedLunarRadiusPixels * sourceScale, 2)));
    const bool scaleValid = expectedRadius <= 0 ||
        (result.refinedLunarRadiusPixels >= expectedRadius * 0.75 &&
         result.refinedLunarRadiusPixels <= expectedRadius * 1.25);
    const bool sufficientEvidence =
        (support.size() >= 12 && sourceCells.size() >= 8 && result.score >= 0.14) ||
        (support.size() >= 8 && sourceCells.size() >= 6 &&
         result.inlierCoverage >= 0.10 && result.score >= 0.40);
    result.valid = scaleValid && sufficientEvidence &&
        result.inlierCoverage >= 0.025 && result.meanFeaturePatchScore >= 0.20 &&
        std::sqrt(residual / std::max<std::size_t>(1, support.size())) <= 2.5;
    result.diagnostic = QStringLiteral("地表特征 %1/%2，候选 %3，几何内点 %4，覆盖 %5%，误差 %6 px，纹理相关 %7%8")
        .arg(result.sourceKeypoints).arg(result.referenceKeypoints).arg(result.candidateMatches)
        .arg(result.matchedFeaturePatches).arg(result.inlierCoverage * 100, 0, 'f', 1)
        .arg(result.reprojectionRmsPixels, 0, 'f', 2).arg(result.score, 0, 'f', 2)
        .arg(scaleValid ? QString{} : QStringLiteral("；缩放超出设备预期 ±25%"));
    return result;
}
} // namespace

QImage decodeLunarReferenceImage(const QByteArray& bytes)
{
    QImage image;
    if (image.loadFromData(bytes)) return image;
    if (bytes.isEmpty() || bytes.size() > 32 * 1024 * 1024) return {};
    try {
        const cv::Mat encoded(1, static_cast<int>(bytes.size()), CV_8UC1,
                              const_cast<char*>(bytes.constData()));
        auto decoded = cv::imdecode(encoded, cv::IMREAD_GRAYSCALE);
        if (decoded.empty() || decoded.total() > 40000000) return {};
        return QImage(decoded.data, decoded.cols, decoded.rows,
                      static_cast<int>(decoded.step), QImage::Format_Grayscale8).copy();
    } catch (const cv::Exception&) { return {}; }
}

LunarReferenceRegistrationResult registerLunarSurfaceFeatures(
    const QImage& sourceImage, const QImage& referenceImage,
    double referenceNorthClockwiseDegrees, bool mirrored, double expectedRadiusPixels)
{
    LunarReferenceRegistrationResult best;
    best.surfaceFeatureMatch = true;
    if (sourceImage.isNull() || referenceImage.isNull()) {
        best.diagnostic = QStringLiteral("缺少拍摄图或当前月相的参考图");
        return best;
    }
    try {
        const auto sourceGray = grayImage(sourceImage);
        auto referenceGray = grayImage(referenceImage);
        if (mirrored) cv::flip(referenceGray, referenceGray, 1);
        const double sourceScale = std::min({1.0,
            1600.0 / std::max(sourceGray.cols, sourceGray.rows),
            expectedRadiusPixels > 0 ? 1500.0 / expectedRadiusPixels : 1.0});
        cv::Mat source;
        cv::resize(sourceGray, source, {}, sourceScale, sourceScale, cv::INTER_AREA);
        // Match at approximately the same physical sampling when optics is
        // known; it is a scale prior only and supplies no position/rotation.
        const double referenceScale = std::clamp(expectedRadiusPixels > 0
            ? expectedRadiusPixels * 2.0 * sourceScale / referenceGray.cols
            : 2400.0 / referenceGray.cols, 0.25,
            std::min(2.0, 3600.0 / referenceGray.cols));
        cv::Mat reference;
        cv::resize(referenceGray, reference, {}, referenceScale, referenceScale, cv::INTER_AREA);
        for (int variant = 0; variant < 2; ++variant) {
            auto candidate = matchVariant(source, reference, sourceScale, referenceScale,
                referenceImage.size(), referenceNorthClockwiseDegrees, mirrored,
                expectedRadiusPixels, variant);
            if ((candidate.valid && !best.valid) ||
                (candidate.valid == best.valid && candidate.matchedFeaturePatches > best.matchedFeaturePatches) ||
                best.diagnostic.isEmpty()) best = std::move(candidate);
            if (best.valid && best.matchedFeaturePatches >= 45 && best.inlierCoverage >= 0.12) break;
        }
    } catch (const cv::Exception& error) {
        best.valid = false;
        best.diagnostic = QStringLiteral("地表特征匹配失败：%1").arg(QString::fromUtf8(error.what()));
    }
    return best;
}
} // namespace planetcapture::ui
