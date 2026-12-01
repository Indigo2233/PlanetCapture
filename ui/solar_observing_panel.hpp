#pragma once

#include "preview_widget.hpp"

#include <QDateTime>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QStringList>
#include <QWidget>

#include <optional>
#include <cstdint>
#include <vector>

class QCheckBox;
class QComboBox;
class QDateTime;
class QDateTimeEdit;
class QDoubleSpinBox;
class QLabel;
class QNetworkAccessManager;
class QNetworkReply;
class QPushButton;
class QSpinBox;
class QTableWidget;
class QTimer;

namespace planetcapture::ui {
class SolarColorPanel;

class MultiHandleSlider;

class SolarObservingPanel final : public QWidget {
public:
    explicit SolarObservingPanel(PreviewWidget* preview, QWidget* parent = nullptr);

    // Keep the official reference image on the same clock as the image being
    // measured.  This matters for recorded solar data because surface features
    // move appreciably over a day and a live-clock reference can bias rotation.
    void setObservationTime(const QDateTime& utc, const QString& sourceLabel);
    void useLiveObservationTime();

    // Solar overlays are target-scoped.  This suppresses them without
    // changing the observer's saved checkboxes, so switching back to the Sun
    // restores the previous solar workspace choices.
    void setSolarTargetActive(bool active);

    // Deterministic local data for UI smoke tests; never contacts a service.
    void applySmokeData();
    [[nodiscard]] bool calibrationSelfTest() const;

private:
    struct ReferenceMetadata {
        QString id;
        QString date;
        QString name;
        double width{};
        double height{};
        double referencePixelX{};
        double referencePixelY{};
        double solarRadiusPixels{};
        double rotationDegrees{};
        QDateTime actualTimeUtc;
        bool fullDisk{true};
    };
    struct SolarEphemeris {
        double pAngleDegrees{};
        double b0Degrees{};
        double l0Degrees{};
    };
    struct CalibrationMap {
        int size{};
        std::vector<float> values;
        std::vector<float> signedContrast;
        std::vector<float> gray;
        std::vector<std::uint8_t> valid;
        double validFraction{};
    };
    struct CalibrationAnchor {
        QPointF normalizedPosition;
        double strength{};
        int kind{}; // -1 dark filament/sunspot, +1 bright plage, +2 prominence
    };
    struct CalibrationResult {
        double angleDegrees{};
        double score{-1.0};
        double runnerUpScore{-1.0};
        double ambiguityMargin{};
        double anchorResidual{};
        double anchorUniqueness{};
        int localAnchorCount{};
        int referenceAnchorCount{};
        int matchedAnchorCount{};
        int matchedProminenceCount{};
        bool mirrored{};
        bool usedAnchors{};
        bool accepted{};
        bool partialFrame{};
        std::vector<SolarCalibrationMatch> matches;
    };

    void applyOverlay();
    void updateEphemeris();
    void updateObservationTimeStatus();
    void fetchReferenceImage();
    void downloadReferenceImage(const ReferenceMetadata& metadata);
    void fetchSpaceWeather();
    void fetchGoesRealtime();
    void parseXrayFlares(const QByteArray& payload);
    void parseGoesRealtime(const QByteArray& payload);
    void parseSuviFlares(const QByteArray& payload);
    void parseSolarRegions(const QByteArray& payload);
    void reconcileFlareLocation();
    void estimateSolarNorth();
    void updateFeatureTable();
    void setNetworkBusy(bool busy, const QString& message = {});
    [[nodiscard]] static SolarEphemeris ephemerisAt(const QDateTime& utc);
    [[nodiscard]] static std::optional<double> jsonNumber(
        const QJsonValue& value, const QStringList& candidateKeys);
    [[nodiscard]] static std::optional<QString> jsonString(
        const QJsonValue& value, const QStringList& candidateKeys);
    [[nodiscard]] static std::optional<std::pair<double, double>> regionCoordinates(
        const QJsonObject& object);
    [[nodiscard]] static CalibrationMap calibrationFeatureMap(const QImage& image);
    [[nodiscard]] static std::vector<CalibrationAnchor> calibrationAnchors(
        const CalibrationMap& map);
    [[nodiscard]] static QImage normalizedSolarImage(
        const QImage& source, const QPointF& center, double radius);
    [[nodiscard]] static double rotationCorrelation(
        const CalibrationMap& local, const CalibrationMap& reference,
        double degrees, bool mirrored);
    [[nodiscard]] static CalibrationResult estimateRotation(
        const QImage& local, const QImage& reference);
    [[nodiscard]] static QDateTime parseReferenceUtc(const QString& value);
    [[nodiscard]] static QString goesClass(double fluxWattsPerSquareMeter);

    PreviewWidget* preview_{};
    SolarColorPanel* colorPanel_{};
    QNetworkAccessManager* network_{};
    QComboBox* referenceSource_{};
    QDateTimeEdit* referenceTime_{};
    QLabel* observationTimeStatus_{};
    QPushButton* fetchReferenceButton_{};
    QLabel* referenceStatus_{};
    QLabel* referencePreview_{};
    QCheckBox* referenceOverlayEnabled_{};
    QCheckBox* calibrationMatchesEnabled_{};
    QSpinBox* referenceOpacity_{};
    MultiHandleSlider* referenceStretch_{};
    QDoubleSpinBox* northAngle_{};
    QCheckBox* mirrorEast_{};
    QPushButton* estimateNorthButton_{};
    QLabel* orientationStatus_{};
    QDoubleSpinBox* b0Control_{};
    QDoubleSpinBox* l0Control_{};
    QLabel* ephemerisStatus_{};
    QCheckBox* overlayEnabled_{};
    QCheckBox* gridEnabled_{};
    QCheckBox* axisEnabled_{};
    QCheckBox* coordinateLabelsEnabled_{};
    QCheckBox* regionsEnabled_{};
    QCheckBox* flaresEnabled_{};
    QCheckBox* realtimeBrightRegionEnabled_{};
    QComboBox* realtimeFlareThreshold_{};
    QDoubleSpinBox* realtimeBrightSigma_{};
    QCheckBox* prominencesEnabled_{};
    QCheckBox* prominenceEruptionsEnabled_{};
    QDoubleSpinBox* prominenceSigma_{};
    QSpinBox* prominenceEruptionGrowth_{};
    QPushButton* refreshActivityButton_{};
    QLabel* flareStatus_{};
    QLabel* goesRealtimeStatus_{};
    QLabel* activityStatus_{};
    QTableWidget* featureTable_{};
    QImage referenceDisk_;
    QImage referenceCalibrationImage_;
    QPointF referenceImageCenter_;
    double referenceImageRadius_{};
    bool referenceImageGeometryDetected_{};
    ReferenceMetadata referenceMetadata_;
    std::vector<SolarFeatureMarker> regionFeatures_;
    std::optional<SolarFeatureMarker> flareFeature_;
    std::optional<SolarFeatureMarker> latestSuviFlareFeature_;
    QString latestSuviFlareTime_;
    std::vector<SolarCalibrationMatch> calibrationMatches_;
    double referenceToLocalDegrees_{};
    bool referenceRegistrationMirrored_{};
    bool referenceRegistrationValid_{};
    QString latestFlareClass_;
    QString latestFlareTime_;
    QString currentGoesClass_;
    QString currentGoesTime_;
    double currentGoesFlux_{};
    QTimer* goesRefreshTimer_{};
    QDateTime observationTimeUtc_;
    QString observationTimeSource_;
    bool observationTimePinned_{};
    bool solarTargetActive_{true};
    int pendingSpaceWeatherRequests_{};
};

} // namespace planetcapture::ui
