#pragma once
#include "mosaic_pulse_axis.hpp"

#include <limits>

#include "planetcapture/core/device_state_machine.hpp"
#include "planetcapture/core/auto_exposure.hpp"
#include "planetcapture/core/frame_analyzer.hpp"
#include "planetcapture/core/frame_pipeline.hpp"
#include "planetcapture/core/observing_assistant.hpp"
#include "planetcapture/core/scientific_tools.hpp"
#include "planetcapture/core/disk_tuning.hpp"
#include "planetcapture/automation/tuning_threshold.hpp"
#include "planetcapture/automation/guiding_controller.hpp"
#include "planetcapture/automation/peripheral_devices.hpp"
#include "planetcapture/automation/sequence_engine.hpp"
#include "planetcapture/automation/safety_interlock.hpp"
#include "planetcapture/automation/observation_scheduler.hpp"
#include "planetcapture/automation/autofocus.hpp"
#include "planetcapture/drivers/simulator_camera_driver.hpp"
#include "planetcapture/recording/ser_writer.hpp"
#include "planetcapture/recording/avi_writer.hpp"
#include "planetcapture/recording/fits_sequence_writer.hpp"
#include "planetcapture/processing/calibration.hpp"
#include "planetcapture/processing/live_stack.hpp"
#include "planetcapture/processing/plate_solver.hpp"
#ifdef PLANETCAPTURE_WITH_ZWO
#include "planetcapture/drivers/zwo_camera_driver.hpp"
#endif
#ifdef PLANETCAPTURE_WITH_QHY
#include "planetcapture/drivers/qhy_camera_driver.hpp"
#endif
#ifdef PLANETCAPTURE_WITH_TOUPTEK
#include "planetcapture/drivers/touptek_camera_driver.hpp"
#endif

#include <QMainWindow>
#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QString>

#include <atomic>
#include <chrono>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

class QAction;
class QButtonGroup;
class QCloseEvent;
class QCheckBox;
class QComboBox;
class QDateTime;
class QDoubleSpinBox;
class QDateTimeEdit;
class QDialog;
class QLabel;
class QLineEdit;
class QNetworkAccessManager;
class QJsonObject;
class QPushButton;
class QPlainTextEdit;
class QSlider;
class QSpinBox;
class QStackedWidget;
class QTableWidget;
class QTimer;
class QDockWidget;

namespace planetcapture::ui {

class HistogramWidget;
class IntensityProfileWidget;
class PreviewWidget;
class QualityGraphWidget;
class GuidingGraphWidget;
class FocusCurveWidget;
class SpectrumWidget;
class SolarObservingPanel;
class FilterChannelPanel;
class PreviewStreamPanel;
class LunarReferenceClient;
class RemoteControlServer;
class MultiCameraWorkspace;
class MultiHandleSlider;
class MosaicCapturePanel;
struct SurfaceGuideReference;
class CameraControlPanel;
class AscomDeviceSession;
class PlateSolvePanel;
class TargetPlannerPanel;
class TelescopeProfilePanel;

// Disk-space queries can stall for seconds on a sleeping USB disk or an
// unavailable network share.  The shared state lets a worker finish safely
// even after its owning window has been destroyed.
struct DiskSpaceProbeState {
    std::atomic_bool running{false};
    std::atomic_bool valid{false};
    std::atomic_uint64_t availableBytes{0};
};

class MainWindow final : public QMainWindow {
public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

    void startDemo();
    void startLauncherAutomation(quint16 port);
    void runRecordingSmokeTest(const QString& outputPath, int durationMilliseconds = 600);
    void runFrameLimitSmokeTest(const QString& outputPath, std::uint64_t frameLimit = 30);
    void runTimeLimitSmokeTest(const QString& outputPath, int seconds = 1);
    void runAutorunSmokeTest(const QString& outputDirectory);
    void runChannelWorkflowSmokeTest(const QString& outputDirectory);
    void runTuningSmokeTest(const QString& outputDirectory);
    void runRemoteSmokeTest(quint16 port, int durationMilliseconds = 5'000);
    void runDiagnosticsSmokeTest(const QString& outputPath);
    void runMultiCameraSmokeTest(const QString& outputPath);
    void runCaptureFormatsSmokeTest(const QString& outputDirectory);
    void runPreRecordSmokeTest(const QString& outputPath);
    void runQualityGateSmokeTest(const QString& outputPath);
    void runGuidingSmokeTest();
    void runAutoExposureSmokeTest();
    void runWorkspaceSmokeTest(const QString& outputPath);
    void runEquipmentConfigurationSmokeTest(const QString& outputPath);
    void runMosaicMountMotionSmokeTest(const QString& outputPath);
    void runSequenceScriptSmokeTest(const QString& outputDirectory);
    void runSeeingTriggerSmokeTest(const QString& outputDirectory);
    void runFieldToolsSmokeTest(const QString& outputDirectory);
    void runScientificToolsSmokeTest(const QString& outputDirectory);
    void runAdvancedFieldSuiteSmokeTest(const QString& outputDirectory);
    void runSolarObservingSmokeTest(const QString& outputDirectory);
    void runLunarReferenceOnlineSmokeTest(const QString& outputDirectory);
    void runLunarSurfaceSmokeTest(const QString& inputSer,
                                 const QString& referencePath,
                                 const QString& outputDirectory);
    void runConnectionMemorySmokeTest(const QString& outputPath);
    void runSettingsPersistenceSmokeTest(const QString& outputPath);

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    struct CelestialEphemerisRecord {
        QString name;
        QString kind;
        double rightAscensionHours{};
        double declinationDegrees{};
        double magnitude{};
        int labelPriority{2};
    };

    void buildInterface();
    void applyStyle();
    void refreshDeviceList();
    void configureControlsForCamera();
    void refreshDeviceConnectionProfiles(const QString& selectName = {});
    [[nodiscard]] QJsonObject currentDeviceConnectionProfile() const;
    void applyDeviceConnectionProfile(const QString& name);
    void saveDeviceConnectionProfile(const QString& name);
    void createDeviceConnectionProfile();
    void renameDeviceConnectionProfile();
    void deleteDeviceConnectionProfile();
    void refreshAdditionalCameraList();
    void refreshDeviceOverview();
    void disconnectAllDevices();
    bool removeAdditionalCameraInstance(QWidget* section);
    void syncActiveProfileCameraList();
    void toggleConnection();
    void connectCamera();
    void disconnectCamera();
    void startPreview();
    void stopPreview();
    void applyCameraSettings();
    CameraSettings applyCameraSettingsRequest(const CameraSettings& requested);
    void applyProfile(int index);
    void saveCustomProfile();
    void chooseOutputPath();
    void openCaptureDirectory();
    void chooseSimulatorPlayback();
    void clearSimulatorPlayback();
    void updateSimulatorPlaybackPanel();
    void setNextRecordingPath(const QString& outputPath,
                              bool updateMainDirectory = true);
    [[nodiscard]] QString captureDirectory() const;
    [[nodiscard]] std::filesystem::path automaticCapturePath() const;
    [[nodiscard]] QString expandedCaptureFilename(
        const QDateTime& localTime,
        const QString& cameraNameOverride = {}) const;
    [[nodiscard]] QString expandedCaptureSubfolder(
        const QDateTime& localTime, const QString& cameraNameOverride = {}) const;
    [[nodiscard]] QString expandedCaptureTemplate(
        QString pattern, const QDateTime& localTime, bool allowSubdirectories,
        const QString& cameraNameOverride = {}) const;
    [[nodiscard]] std::filesystem::path captureDirectoryFor(
        const QString& rootDirectory, const QDateTime& localTime,
        const QString& cameraNameOverride = {}) const;
    void updateCaptureFilenamePreview();
    void chooseCaptureLimit();
    void runStorageBenchmark();
    void exportCaptureProfile();
    void importCaptureProfile();
    void updateCaptureLimitLabel();
    void toggleRecordingPause();
    void savePreviewSnapshot();
    void repairCapture();
    void browseSessions();
    void refreshRecentSessions();
    void performRecentSessionsRefresh();
    void updateRecentSessionDetails();
    void openRecentSessionDirectory();
    void exportDiagnostics();
    void openLogDirectory();
    void restoreWorkspaceLayout();
    void configureWorkspaceTabBars();
    void normalizeWorkspaceDockBands(bool force = false);
    void saveNamedWorkspaceLayout();
    void loadNamedWorkspaceLayout();
    void toggleRecording();
    void startRecording();
    void stopRecording();
    void pollRecordingFinalization();
    void processPreviewFrame();
    void refreshStatistics();
    void updateControls();
    void setStatusMessage(const QString& message, bool error = false);
    void writeSessionManifest(const QString& status, const QString& error = {});
    void toggleAutorun();
    void startAutorun();
    void stopAutorun();
    void runNextAutorunStep();
    void loadAutorunPreset(int index);
    void appendAutorunSegment(const QString& filterName, int filterSlot,
                              int limitMode, int limitValue,
                              int intervalMilliseconds = 0, int repeats = 1,
                              std::uint64_t exposureMicroseconds = 0,
                              int gain = -1);
    void saveAutorunEditorState() const;
    [[nodiscard]] bool restoreAutorunEditorState();
    [[nodiscard]] bool collectAutorunSegments(QString* error = nullptr);
    void startAutorunCaptureSegment(const QString& filterName, int limitMode,
                                    std::uint64_t limitValue,
                                    std::uint64_t exposureMicroseconds,
                                    int gain);
    void finishAutorunCaptureSegment();
    void loadSequenceScript();
    void saveSequenceScript();
    bool validateSequenceScript(bool showSuccess = true);
    void toggleSequenceScript();
    void startSequenceScript();
    void beginSequenceScriptAfterStorageCheck(
        SequencePlan plan, QString outputDirectory,
        std::uint64_t estimatedBytes, std::uint64_t availableBytes);
    void resumeSequenceScript();
    void toggleObservationSchedule();
    void evaluateObservationSchedule(bool skipMountRefresh = false);
    void stopSequenceScript(const QString& reason = {});
    void runNextSequenceScriptStep();
    void runSequenceAccessories(const SequenceStep& step);
    void completeAsyncSequenceStep(std::uint32_t cycle, std::size_t step);
    void failAsyncSequenceStep(std::uint32_t cycle, std::size_t step,
                               const QString& error);
    [[nodiscard]] std::uint64_t estimateSequenceScriptBytes(
        const SequencePlan& plan) const;
    void writeSequenceScriptRunManifest(const QString& status,
                                        const QString& error = {}) const;
    void centerTargetOnce();
    void monitorSafetyInterlock();
    void beginSafetyShutdown(const QString& reason);
    void resetSafetyInterlock();
    [[nodiscard]] int focuserMetricSettleMilliseconds(int settlingMilliseconds) const;
    [[nodiscard]] int focuserMetricWaitAttempts(int frameMultiplier) const;
    void toggleAutofocus();
    void runNextAutofocusSample();
    void waitForAutofocusMeasurement(std::int32_t position,
                                     std::uint64_t afterSequence,
                                     std::uint64_t lastObservedSequence,
                                     std::uint64_t generation,
                                     int attemptsRemaining,
                                     std::vector<double> values = {});
    void verifyAutofocusAfterMove(
        std::int32_t position, AutofocusResult result, QJsonObject report,
        QString reportPath, std::uint64_t afterSequence,
        std::uint64_t lastObservedSequence, std::uint64_t generation,
        int attemptsRemaining, std::vector<double> values = {});
    void finishAutofocus();
    void refreshTuningFocuserChoices();
    [[nodiscard]] std::shared_ptr<AscomDeviceSession>
        selectedAutofocusFocuserSession() const;
    [[nodiscard]] std::shared_ptr<AscomDeviceSession>
        selectedTuningFocuserSession() const;
    void toggleAutoTuning();
    void updateTuningMeasurement();
    void evaluateTuningThreshold(double score, bool valid);
    void finishThresholdTuningAttempt(bool verified = false, double score = 0.0);
    void runNextAutoTuningSample();
    void waitForAutoTuningMeasurement(std::int32_t position,
                                      std::uint64_t afterSequence,
                                      std::uint64_t lastObservedSequence,
                                      std::uint64_t generation,
                                      int attemptsRemaining,
                                      std::vector<double> values = {});
    void verifyAutoTuningAfterMove(
        std::int32_t position, AutofocusResult result, QJsonObject report,
        QString reportPath, std::uint64_t afterSequence,
        std::uint64_t lastObservedSequence, std::uint64_t generation,
        int attemptsRemaining, std::vector<double> values = {});
    void finishAutoTuning();
    void processNextRememberedConnection();
    void toggleGuiding();
    void updateGuiding(const FrameAnalysis& analysis);
    void dispatchGuideCorrection(const GuideCorrection& correction);
    QWidget* createGuideDriftControls(QWidget* parent);
    void setGuideConfigurationLocked(bool locked);
    void startGuideDrift(double originX, double originY, const QRectF& allowed);
    void updatePhd2GuideDrift();
    void updateAutoExposure(const FrameAnalysis& analysis);
    void toggleSeeingTrigger();
    void updateSeeingTrigger(const FrameAnalysis& analysis);
    void updateFocusAssistant(const FrameAnalysis& analysis);
    void updateTransientDetection(const Frame& frame);
    void exportSeeingLogCsv();
    [[nodiscard]] bool saveSeeingLogCsv(const QString& path,
                                        QString* error = nullptr) const;
    void exportTransientLogCsv();
    [[nodiscard]] bool saveTransientLogCsv(const QString& path,
                                           QString* error = nullptr) const;
    void configurePreviewStabilizer();
    void addCaptureMarker();
    void rebuildPreRecordBuffer();
    void resetSpectrumStack();
    void exportSpectrumCsv();
    [[nodiscard]] bool saveSpectrumCsv(const QString& path,
                                       QString* error = nullptr) const;
    void updateSpectrumReferenceLines();
    void updateScientificOverlay(const FrameAnalysis& analysis);
    void updateCelestialOverlay();
    void requestCelestialCatalog(const PlateSolveResult& solution);
    void pollMountWcsCoordinates();
    void slewMountWithWcsTracking(
        double rightAscensionHours, double declinationDegrees,
        int timeoutMilliseconds,
        std::function<void(bool, const QString&)> completion);
    void pulseGuideMosaicTo(
        double rightAscensionHours, double declinationDegrees,
        std::function<void(bool, const QString&)> completion);
    void updateBodyOutlineSizing();
    void updateSolarTargetVisibility();
    void requestLunarReference(bool forceRefresh = false);
    [[nodiscard]] QDateTime lunarReferenceObservationTimeUtc() const;
    [[nodiscard]] std::optional<std::pair<QPointF, double>>
    trackRecentLunarGeometry(const QImage& currentImage) const;
    void calibrateLunarOrientation();
    void updateAutomaticPixelSize();
    [[nodiscard]] double globalFocalLengthMillimeters() const;
    [[nodiscard]] double globalApertureMillimeters() const;
    [[nodiscard]] double globalFocalRatio() const;
    void updateGlobalOpticsDependents();
    void updateFieldPlanning(const FrameAnalysis& analysis);
    void resetLiveStack();
    void showMosaicPlan();
    void toggleRemoteControl();
    void ensureRemoteControlServer();
    [[nodiscard]] QJsonObject remoteStatus() const;
    QJsonObject launcherAutomationRequest(const QString& route, const QJsonObject& body);
    void finishLauncherAction(const QString& action, bool success, const QString& message = {});
    [[nodiscard]] QJsonObject buildDiagnosticsReport() const;
    [[nodiscard]] bool saveDiagnosticsFile(const QString& path, QString* error = nullptr) const;

    [[nodiscard]] CameraSettings settingsFromControls() const;
    void settingsToControls(const CameraSettings& settings);
    [[nodiscard]] SerFormat currentSerFormat() const;

    SimulatorCameraDriver simulatorCamera_;
#ifdef PLANETCAPTURE_WITH_ZWO
    ZwoCameraDriver zwoCamera_;
#endif
#ifdef PLANETCAPTURE_WITH_QHY
    QhyCameraDriver qhyCamera_;
#endif
#ifdef PLANETCAPTURE_WITH_TOUPTEK
    TouptekCameraDriver touptekCamera_;
#endif
    ICameraDriver* camera_{&simulatorCamera_};
    std::string connectedCameraName_;
    QString connectedCameraPersistenceKey_;
    DeviceStateMachine stateMachine_;
    FrameFanOut fanOut_;
    std::shared_ptr<FrameChannel> previewChannel_;
    std::shared_ptr<FrameChannel> analysisChannel_;
    std::shared_ptr<FrameChannel> preRecordChannel_;
    std::shared_ptr<FrameChannel> recorderChannel_;
    std::size_t preRecordCapacityFrames_{};
    std::jthread analysisThread_;
    std::unique_ptr<SerWriter> writer_;
    std::unique_ptr<FitsSequenceWriter> fitsWriter_;
    std::unique_ptr<AviWriter> aviWriter_;
    int activeRecordingFormat_{};
    std::jthread recorderThread_;
    std::atomic_bool recorderWorkerRunning_{false};
    bool recordingFinalizing_{};
    bool closeAfterRecordingFinalized_{};
    bool disconnectAfterRecordingFinalized_{};
    std::jthread storageBenchmarkThread_;
    std::atomic_bool storageBenchmarkRunning_{false};
    double latestSafeStorageMegabytesPerSecond_{};
    std::shared_ptr<DiskSpaceProbeState> diskSpaceProbe_{
        std::make_shared<DiskSpaceProbeState>()};
    std::chrono::steady_clock::time_point nextDiskSpaceProbeAt_{};
    std::atomic_uint64_t recordedFrames_{0};
    std::atomic_uint64_t receivedFrames_{0};
    std::atomic_uint64_t qualityRejectedFrames_{0};
    std::atomic_bool recorderFailed_{false};
    std::atomic_bool recordingPaused_{false};
    mutable std::mutex recorderErrorMutex_;
    std::string recorderErrorMessage_;
    std::filesystem::path activeCapturePath_;
    std::filesystem::path pendingCapturePath_;
    bool suppressCapturePreferencePersistence_{false};
    std::chrono::system_clock::time_point recordingStartedAt_{};
    std::chrono::steady_clock::time_point recordingStartedSteady_{};
    std::chrono::steady_clock::time_point recordingPauseStarted_{};
    int activeCaptureLimitMode_{};
    std::uint64_t activeCaptureLimitValue_{};
    bool activeQualityGate_{};
    double activeQualityThreshold_{};
    mutable std::mutex analysisMutex_;
    FrameAnalysis latestAnalysis_;
    std::optional<Frame> latestAnalysisFrame_;
    std::deque<double> qualityHistory_;
    struct SeeingLogSample {
        std::chrono::system_clock::time_point utc;
        std::uint64_t sequence{};
        double quality{};
        double sharpness{};
        double contrast{};
        double meanLuma{};
        double saturatedFraction{};
        bool objectDetected{false};
        double centroidX{};
        double centroidY{};
        double diameterPixels{};
    };
    std::deque<SeeingLogSample> seeingLog_;
    struct TransientLogEntry {
        QString utc;
        BrightTransientResult event;
    };
    BrightTransientDetector transientDetector_;
    std::deque<TransientLogEntry> transientLog_;
    std::vector<double> captureQualitySamples_;
    std::vector<double> captureSaturationSamples_;
    std::atomic_bool captureQualityCollectionActive_{false};
    std::atomic_bool hasAnalysis_{false};
    std::atomic_bool centerAnalysis_{false};
    SpectrumProfile latestSpectrum_;
    SpectrumAccumulator spectrumAccumulator_;
    std::uint64_t spectrumStackCount_{};
    std::vector<DetectedPointSource> latestPointSources_;
    std::vector<PlateImagePoint> latestWcsPointSources_;
    std::uint32_t latestWcsSourceWidth_{};
    std::uint32_t latestWcsSourceHeight_{};
    std::chrono::steady_clock::time_point latestWcsSourcesAt_{};
    std::atomic_bool wcsOpticalDetectionEnabled_{false};
    std::atomic_bool spectrumAnalysisEnabled_{false};
    std::atomic_bool spectrumStackEnabled_{true};
    std::atomic_int spectrumAxis_{static_cast<int>(SpectrumAxis::Horizontal)};
    std::atomic_uint32_t spectrumTraceCenter_{0};
    std::atomic_uint32_t spectrumApertureWidth_{15};
    std::atomic_uint32_t spectrumBackgroundGap_{5};
    std::atomic_uint32_t spectrumBackgroundWidth_{10};
    std::atomic_uint32_t spectrumSmoothingRadius_{2};
    std::atomic_bool spectrumSubtractBackground_{true};
    std::atomic<double> spectrumCalibrationPixel0_{0.0};
    std::atomic<double> spectrumCalibrationWavelength0_{400.0};
    std::atomic<double> spectrumCalibrationPixel1_{639.0};
    std::atomic<double> spectrumCalibrationWavelength1_{700.0};
    std::atomic<double> spectrumPeakSigma_{2.5};
    std::atomic_bool pointSourceAnalysisEnabled_{false};
    std::atomic<double> pointSourceThresholdSigma_{4.0};
    std::atomic_uint32_t pointSourceMaximum_{30};
    std::atomic<double> objectDetectionThresholdFraction_{0.20};
    std::atomic_bool guideFeatureTrackingEnabled_{false};
    std::atomic<std::shared_ptr<const SurfaceGuideReference>> guideSurfaceReference_;
    std::uint64_t guideSurfaceGeneration_{};
    std::atomic<unsigned> focusDetailRequests_{0};
    std::atomic_uint32_t guideFeatureRegionX_{0};
    std::atomic_uint32_t guideFeatureRegionY_{0};
    std::atomic_uint32_t guideFeatureRegionWidth_{0};
    std::atomic_uint32_t guideFeatureRegionHeight_{0};
    SeeingTriggerController seeingTriggerController_;
    std::uint64_t lastSeeingAnalysisSequence_{};
    bool hasSeeingAnalysisSequence_{false};
    bool seeingTriggeredRecording_{false};
    bool quitAfterSeeingTrigger_{false};
    PreviewStabilizer previewStabilizer_;
    TargetDriftTracker targetDriftTracker_;
    std::chrono::steady_clock::time_point targetDriftStartedAt_{};
    std::uint64_t lastTargetDriftSequence_{};
    std::deque<double> focusAssistantHistory_;
    double focusAssistantBest_{};
    int focusAssistantLastMode_{-1};
    std::uint64_t lastFocusAssistantSequence_{};
    std::uint64_t lastStabilizationAnalysisSequence_{};
    struct CaptureMarker {
        std::uint64_t frame{};
        std::int64_t elapsedMilliseconds{};
        QString utc;
        QString note;
    };
    std::vector<CaptureMarker> captureMarkers_;
    QString activeSessionNote_;
    SimulatorMount simulatorMount_;
    SimulatorFilterWheel simulatorFilterWheel_;
    SimulatorFocuser simulatorFocuser_;
    struct AutorunCaptureSegment {
        QString filterName;
        int filterSlot{-1};
        int limitMode{2};
        std::uint64_t limitValue{1};
        std::uint64_t intervalMilliseconds{};
        std::uint64_t exposureMicroseconds{};
        int gain{-1};
    };
    std::vector<AutorunCaptureSegment> autorunSegments_;
    QString autorunFilterName_;
    QString autorunOutputDirectory_;
    std::uint32_t autorunCycle_{};
    std::uint32_t autorunStep_{};
    std::uint64_t autorunIntervalMilliseconds_{};
    bool autorunActive_{false};
    SequencePlan scriptPlan_;
    SequenceTriggerCounts scriptTriggerCounts_;
    std::uint32_t scriptCycle_{};
    std::size_t scriptStep_{};
    std::uint32_t scriptAttempt_{};
    QString scriptOutputDirectory_;
    QString scriptRunManifestPath_;
    QString scriptStartedUtc_;
    bool scriptActive_{false};
    bool scriptStartPending_{false};
    std::uint64_t scriptStartGeneration_{};
    bool observationScheduleActive_{false};
    bool observationScheduleConfirmed_{false};
    bool scheduleAltitudeReadPending_{false};
    bool scriptCaptureStep_{false};
    bool scriptWaitingForPhd2Settle_{false};
    std::chrono::steady_clock::time_point scriptPhd2SettleDeadline_{};
    bool scriptWaitingForCondition_{false};
    std::chrono::steady_clock::time_point scriptConditionDeadline_{};
    std::uint32_t scriptCapturePart_{1};
    QString scriptResumedFromPath_;
    bool quitAfterScript_{false};
    QString scriptSmokeOutputDirectory_;
    bool quitAfterAutorun_{false};
    bool guidingActive_{false};
    bool guideCorrectionBusy_{false};
    bool guideCorrectionAwaitingEvaluation_{false};
    bool guidePulseHadRa_{false};
    bool guidePulseHadDec_{false};
    bool guideHasAcceptedMeasurement_{false};
    double guideLastAcceptedRaError_{};
    double guideLastAcceptedDecError_{};
    double guidePulseStartAbsRaError_{};
    double guidePulseStartAbsDecError_{};
    int guideMeasurementOutlierCount_{};
    int guideSettleSamplesRemaining_{};
    std::chrono::steady_clock::time_point guideNextCorrectionAt_{};
    int guideRaDivergenceCount_{};
    int guideDecDivergenceCount_{};
    GuidingController guidingController_;
    GuideDriftPath guideDrift_;
    QPointF guideLastAcceptedOffset_;
    QPointF guidePulseOffset_;
    QTimer* phd2DriftTimer_{};
    bool phd2DriftInitialized_{};
    bool phd2DriftWriting_{};
    quint64 guideRunId_{};
    quint64 phd2DriftStep_{};
    quint64 phd2DriftLockUpdate_{};
    QSize phd2DriftFrame_;
    double phd2MaximumGapSeconds_{};
    QPointF phd2LastLock_;
    SafetyInterlock safetyInterlock_;
    bool safetyReadPending_{false};
    bool safetyShutdownActive_{false};
    bool autoExposureApplying_{false};
    bool autofocusActive_{false};
    bool autofocusFinalizing_{false};
    bool autofocusClosePending_{false};
    std::size_t autofocusSampleIndex_{};
    std::int32_t autofocusOriginalPosition_{};
    std::int32_t autofocusMaximumPosition_{std::numeric_limits<std::int32_t>::max()};
    std::shared_ptr<AscomDeviceSession> autofocusSession_;
    FocusMetricGoal autofocusGoal_{FocusMetricGoal::Maximize};
    int autofocusMetricMode_{};
    std::uint64_t autofocusRunGeneration_{};
    std::vector<std::int32_t> autofocusPositions_;
    std::vector<FocusSample> autofocusSamples_;
    bool autoTuningActive_{false};
    bool autoTuningStarting_{false};
    bool autoTuningThresholdRun_{false};
    TuningThresholdMonitor tuningThresholdMonitor_;
    bool autoTuningFinalizing_{false};
    bool autoTuningClosePending_{false};
    std::size_t autoTuningSampleIndex_{};
    std::int32_t autoTuningOriginalPosition_{};
    std::int32_t autoTuningMaximumPosition_{std::numeric_limits<std::int32_t>::max()};
    std::shared_ptr<AscomDeviceSession> autoTuningSession_;
    std::uint64_t autoTuningRunGeneration_{};
    std::chrono::steady_clock::time_point autoTuningMeasurementNotBefore_{};
    std::vector<std::int32_t> autoTuningPositions_;
    std::vector<FocusSample> autoTuningSamples_;
    AnnularSymmetryMeasurement latestTuningMeasurement_;
    std::uint64_t lastTuningMeasurementSequence_{};
    std::chrono::steady_clock::time_point lastTuningInputAt_{};
    std::chrono::steady_clock::time_point tuningStreamStartedAt_{};
    // Protected by analysisMutex_: geometry and pixels always belong to the
    // SAME full-frame exposure, independently of preview/analysis queue lag.
    std::optional<Frame> tuningAnalysisFrame_;
    FrameAnalysis tuningAnalysisGeometry_;
    std::atomic_bool tuningAnalysisEnabled_{false};
    std::deque<double> tuningHistory_;
    double guideTargetX_{};
    double guideTargetY_{};
    std::uint64_t lastGuideSequence_{};
    std::uint64_t guideSamples_{};
    std::deque<std::pair<double, double>> guideHistory_;
    CalibrationPipeline calibrationPipeline_;
    std::optional<Frame> latestRawPreviewFrame_;
    // Same calibration/stacked pixels handed to PreviewWidget, before its
    // screen-only stretch, labels and other painted overlays.
    std::optional<Frame> latestProcessedPreviewFrame_;
    LiveStackAccumulator liveStack_;
    RemoteControlServer* remoteServer_{};
    QJsonObject launcherJob_;
    MultiCameraWorkspace* multiCameraWorkspace_{};
    MosaicCapturePanel* mosaicCapturePanel_{};
    QDialog* mosaicCaptureWindow_{};
    double mosaicBaseRightAscensionHours_{};
    double mosaicBaseDeclinationDegrees_{};
    bool mosaicBaseCoordinatesValid_{};
    MosaicPulseAxis mosaicPulseRa_;
    MosaicPulseAxis mosaicPulseDec_;
    MosaicPulseAxis mosaicAxisRa_;
    MosaicPulseAxis mosaicAxisDec_;
    double mosaicAxisRaRate_{};
    double mosaicAxisDecRate_{};
    bool mosaicAxisRatesReady_{};
    quint64 mosaicPulseGeneration_{};
    CameraControlPanel* cameraControlPanel_{};
    std::shared_ptr<AscomDeviceSession> primaryFilterSession_;
    std::shared_ptr<AscomDeviceSession> primaryFocuserSession_;
    FilterChannelPanel* filterChannelPanel_{};
    PreviewStreamPanel* previewStreamPanel_{};
    std::shared_ptr<AscomDeviceSession> primaryMountSession_;
    std::shared_ptr<AscomDeviceSession> primaryGuiderSession_;
    QHash<QString, std::shared_ptr<AscomDeviceSession>> primaryDeviceSessions_;
    QHash<int, std::shared_ptr<AscomDeviceSession>> focuserSessions_;
    std::deque<std::function<void()>> rememberedConnectionQueue_;
    int rememberedConnectionRequested_{};
    int rememberedConnectionSkipped_{};
    QMainWindow* captureWorkspace_{};
    QStackedWidget* primaryPages_{};
    QStackedWidget* devicePages_{};
    QWidget* deviceOverview_{};
    QTableWidget* deviceOverviewTable_{};
    QJsonObject selectedDeviceProfile_;
    QPushButton* disconnectDevicesButton_{};
    bool disconnectingDevices_{};
    QButtonGroup* primaryNavigation_{};
    QButtonGroup* deviceNavigation_{};
    QAction* workspaceConnectionAction_{};
    QLineEdit* panelSearchControl_{};
    QLineEdit* deviceSearchControl_{};
    QCheckBox* connectedDevicesOnly_{};
    std::vector<QDockWidget*> workspaceDocks_;
    QDockWidget* cameraInstancesDock_{};
    QHash<QWidget*, QDockWidget*> cameraInstancePreviewDocks_;
    QDockWidget* celestialAnnotationDock_{};
    QDockWidget* stellarAnnotationDock_{};
    QDockWidget* lunarObservingDock_{};
    QDockWidget* solarObservingDock_{};
    std::vector<QWidget*> cameraInstanceSections_;
    QTableWidget* additionalCameraList_{};
    std::function<void()> refreshCameraInstancesUi_;
    std::function<QWidget*(const QString&)> openAdditionalCamera_;
    TelescopeProfilePanel* telescopeProfilePanel_{};
    QByteArray defaultDockState_;

    QComboBox* cameraSelector_{};
    QLabel* connectedAdditionalCameras_{};
    QComboBox* profileSelector_{};
    QPushButton* connectButton_{};
    QCheckBox* rememberCameraConnection_{};
    QComboBox* deviceConnectionProfileSelector_{};
    QPushButton* saveDeviceConnectionProfileButton_{};
    QPushButton* connectRememberedDevicesButton_{};
    QLabel* rememberedDevicesStatus_{};
    QLabel* stateBadge_{};
    PreviewWidget* previewWidget_{};
    HistogramWidget* histogramWidget_{};
    HistogramWidget* stfHistogramWidget_{};
    MultiHandleSlider* stfTransferControl_{};
    QualityGraphWidget* qualityGraphWidget_{};
    QualityGraphWidget* focusAssistantGraph_{};
    FocusCurveWidget* autofocusCurveWidget_{};
    QualityGraphWidget* tuningGraphWidget_{};
    FocusCurveWidget* tuningCurveWidget_{};
    SpectrumWidget* spectrumWidget_{};
    SolarObservingPanel* solarObservingPanel_{};
    PlateSolvePanel* plateSolvePanel_{};
    TargetPlannerPanel* targetPlannerPanel_{};
    std::optional<PlateSolveResult> latestPlateSolution_;
    std::optional<PlateSolveResult> mountWcsAnchorSolution_;
    std::optional<PlateSolveResult> mountWcsMotionAnchorSolution_;
    std::vector<PlateImagePoint> mountWcsAnchorPointSources_;
    std::uint32_t mountWcsAnchorWidth_{};
    std::uint32_t mountWcsAnchorHeight_{};
    double mountWcsAnchorRightAscensionHours_{};
    double mountWcsAnchorDeclinationDegrees_{};
    double mountWcsLastMountRightAscensionHours_{};
    double mountWcsLastMountDeclinationDegrees_{};
    std::chrono::steady_clock::time_point mountWcsLastMountSampleAt_{};
    std::chrono::steady_clock::time_point mountWcsExternalMotionUntil_{};
    std::chrono::steady_clock::time_point mountWcsLastRejectedOpticalLogAt_{};
    std::chrono::steady_clock::time_point mountWcsLastUpdateLogAt_{};
    bool mountWcsLastMountValid_{};
    std::optional<int> mountWcsAnchorPierSide_;
    bool mountWcsAnchorValid_{};
    bool mountWcsCommandMotionActive_{};
    bool mountWcsCommandMotionPendingCompletion_{};
    bool mountWcsObservedSlewing_{};
    bool mountWcsQueryInFlight_{};
    std::uint64_t mountWcsGeneration_{};
    bool celestialCatalogCenterValid_{};
    double celestialCatalogCenterRightAscensionHours_{};
    double celestialCatalogCenterDeclinationDegrees_{};
    QString selectedCelestialTarget_;
    double selectedCelestialRightAscensionHours_{};
    double selectedCelestialDeclinationDegrees_{};
    bool selectedCelestialCoordinatesValid_{};
    QString celestialTargetCoordinateError_;
    std::vector<CelestialEphemerisRecord> celestialEphemerisRecords_;
    std::vector<CelestialEphemerisRecord> celestialCatalogRecords_;
    QNetworkAccessManager* celestialCatalogNetwork_{};
    LunarReferenceClient* lunarReferenceClient_{};
    QLabel* celestialCatalogStatus_{};
    QLabel* lunarReferenceStatus_{};
    QCheckBox* lunarReferenceAutomatic_{};
    QCheckBox* lunarReferenceOverlayEnabled_{};
    QCheckBox* lunarOrientationMirrored_{};
    QSpinBox* lunarReferenceOpacity_{};
    QString lunarReferenceRequestKey_;
    QString lunarReferenceLoadedKey_;
    QDateTime lunarReferenceRetryAfterUtc_;
    std::uint64_t lunarReferenceRequestGeneration_{};
    bool lunarSurfaceRegistrationInFlight_{};
    bool lunarSurfaceCalibrationActive_{};
    bool lunarSurfaceTrackingInFlight_{};
    std::uint64_t lunarSurfaceCalibrationGeneration_{};
    std::uint64_t celestialCatalogRequestGeneration_{};
    int celestialCatalogPendingRequests_{};
    bool lunarFeatureOrientationValid_{};
    double lunarFeatureOrientationDegrees_{};
    bool lunarFeatureOrientationMirrored_{};
    bool lunarFeatureCalibrationOverridesWcs_{};
    bool lunarFeatureGeometryCorrectionValid_{};
    QPointF lunarFeatureCenterCorrectionNormalized_;
    double lunarFeatureRadiusCorrectionScale_{1.0};
    double lunarEstimatedFocalLengthMillimeters_{};
    QImage lunarLastRegisteredImage_;
    QPointF lunarLastRegisteredCenterPixels_;
    double lunarLastRegisteredRadiusPixels_{};
    double lunarLastRegisteredReferenceRotationDegrees_{};
    QString lunarLastRegisteredReferenceKey_;
    ICameraDriver* lunarLastRegisteredCamera_{};
    QLabel* lunarEffectiveFocalLengthStatus_{};
    QPushButton* lunarApplyEffectiveFocalLengthButton_{};
    std::uint64_t lastLunarFallbackAnalysisSequence_{};
    QLineEdit* telescopeNameControl_{};
    QDoubleSpinBox* telescopeFocalLengthControl_{};
    QDoubleSpinBox* telescopeApertureControl_{};
    QLabel* telescopeFocalRatioLabel_{};
    IntensityProfileWidget* intensityProfileWidget_{};
    QComboBox* analysisRegionControl_{};
    QCheckBox* autoExposureControl_{};
    QComboBox* autoExposureMetricControl_{};
    QSpinBox* autoExposureTargetControl_{};
    QLabel* smartHistogramStatus_{};
    QSpinBox* displayBlackControl_{};
    QSpinBox* displayWhiteControl_{};
    QDoubleSpinBox* displayGammaControl_{};
    QLabel* lumaStatus_{};
    QLabel* focusStatus_{};
    QLabel* objectStatus_{};
    QLabel* rgbOffsetStatus_{};
    QLabel* exposureWarning_{};
    QCheckBox* qualityGateControl_{};
    QDoubleSpinBox* qualityThresholdControl_{};
    QComboBox* reticleControl_{};
    QSpinBox* reticleOpacityControl_{};
    QPushButton* previewReticleToggle_{};
    QLabel* seeingLiveStatus_{};
    QDoubleSpinBox* seeingTriggerThreshold_{};
    QSpinBox* seeingTriggerConsecutive_{};
    QSpinBox* seeingTriggerFrames_{};
    QDoubleSpinBox* seeingTriggerCooldown_{};
    QSpinBox* seeingTriggerMaximumCaptures_{};
    QPushButton* seeingTriggerButton_{};
    QLabel* seeingTriggerStatus_{};
    QComboBox* focusAssistantMode_{};
    QLabel* focusAssistantStatus_{};
    QLabel* adcAssistantStatus_{};
    QCheckBox* previewStabilizationControl_{};
    QComboBox* previewStabilizationSource_{};
    QDoubleSpinBox* previewStabilizationSmoothing_{};
    QSpinBox* previewStabilizationMaximum_{};
    QLabel* previewStabilizationStatus_{};
    QSpinBox* seeingTriggerPreRoll_{};
    QComboBox* previewColorMapControl_{};
    QCheckBox* previewMeasurementControl_{};
    QLabel* previewMeasurementStatus_{};
    QComboBox* previewReferenceMode_{};
    QSpinBox* previewReferenceOpacity_{};
    QCheckBox* previewFocusPeaking_{};
    QSpinBox* previewFocusPeakingThreshold_{};
    QCheckBox* previewSaturationOverlay_{};
    QLabel* previewReferenceStatus_{};
    QCheckBox* transientDetectionEnabled_{};
    QSpinBox* transientBaselineFrames_{};
    QDoubleSpinBox* transientThresholdSigma_{};
    QSpinBox* transientMinimumDelta_{};
    QSpinBox* transientClusterSamples_{};
    QCheckBox* transientRecordingMarker_{};
    QCheckBox* transientAutoCapture_{};
    QSpinBox* transientCaptureFrames_{};
    QLabel* transientStatus_{};
    bool transientTriggeredRecording_{};
    QComboBox* captureAdvisorTarget_{};
    QDoubleSpinBox* captureAdvisorDuration_{};
    QDoubleSpinBox* captureAdvisorRoiMargin_{};
    QDoubleSpinBox* captureAdvisorMaximumRotation_{};
    QLabel* captureAdvisorStatus_{};
    QLabel* captureAdvisorDerotationStatus_{};
    QLabel* targetDriftStatus_{};
    QSpinBox* flatTargetLevel_{};
    QSpinBox* flatTolerance_{};
    QLabel* flatExposureStatus_{};
    QCheckBox* scientificOverlayEnabled_{};
    QCheckBox* scientificOutlineEnabled_{};
    QDoubleSpinBox* scientificOutlineThreshold_{};
    QCheckBox* scientificPointSourcesEnabled_{};
    QCheckBox* scientificPointLabelsEnabled_{};
    QCheckBox* scientificCompassEnabled_{};
    QCheckBox* scientificScaleBarEnabled_{};
    QCheckBox* celestialCatalogOverlayEnabled_{};
    QCheckBox* celestialCatalogNamesEnabled_{};
    QCheckBox* celestialCatalogMagnitudesEnabled_{};
    QDoubleSpinBox* celestialStellarMagnitudeLimit_{};
    QCheckBox* celestialDeepSkyEnabled_{};
    QCheckBox* celestialCoordinateGridEnabled_{};
    QCheckBox* celestialTargetNavigatorEnabled_{};
    QLabel* celestialTargetNavigatorStatus_{};
    QComboBox* celestialBodyOutlineSizingMode_{};
    QCheckBox* celestialBodyGeometryEnabled_{};
    QCheckBox* celestialPlanetAxisEnabled_{};
    QCheckBox* celestialInnerPlanetPhaseEnabled_{};
    QCheckBox* celestialMarsFeaturesEnabled_{};
    QCheckBox* celestialJupiterBandsEnabled_{};
    QCheckBox* celestialJupiterRedSpotEnabled_{};
    QCheckBox* celestialSaturnRingsEnabled_{};
    QCheckBox* celestialIceGiantGridEnabled_{};
    QCheckBox* celestialLunarPhaseEnabled_{};
    QCheckBox* celestialLunarGeometryEnabled_{};
    QCheckBox* celestialLunarGridEnabled_{};
    QCheckBox* celestialLunarFeaturesEnabled_{};
    QSpinBox* celestialLunarFeatureMaximumCount_{};
    QDoubleSpinBox* celestialLunarFeatureMinimumSize_{};
    QPushButton* celestialLunarOrientationButton_{};
    QLabel* celestialLunarOrientationStatus_{};
    QCheckBox* celestialSatellitesEnabled_{};
    QDoubleSpinBox* scientificImageScale_{};
    QDoubleSpinBox* scientificOrientation_{};
    QCheckBox* scientificMirrorEast_{};
    QCheckBox* intensityProfileEnabled_{};
    QComboBox* intensityProfileAxis_{};
    QSpinBox* intensityProfileCenter_{};
    QSpinBox* intensityProfileWidth_{};
    QSpinBox* intensityProfileSmoothing_{};
    QCheckBox* scientificIsophotesEnabled_{};
    QSpinBox* scientificIsophoteLevels_{};
    QLabel* intensityProfileStatus_{};
    std::uint64_t lastIntensityProfileSequence_{};
    QCheckBox* diskRadialProfileEnabled_{};
    QSpinBox* diskRadialProfileBins_{};
    QLabel* diskRadialProfileStatus_{};
    DiskRadialProfile latestDiskRadialProfile_;
    QCheckBox* annularSymmetryEnabled_{};
    QLabel* annularSymmetryStatus_{};
    AnnularSymmetryMeasurement latestAnnularSymmetry_;
    std::uint64_t lastDiskRadialProfileSequence_{};
    QDoubleSpinBox* objectAngularDiameter_{};
    QDoubleSpinBox* objectPixelSize_{};
    QCheckBox* objectAutoPixelSize_{};
    QLabel* objectPixelSizeSource_{};
    QDoubleSpinBox* objectAperture_{};
    QLabel* objectGeometryStatus_{};
    QDoubleSpinBox* samplingPixelSize_{};
    QDoubleSpinBox* samplingFocalLength_{};
    QDoubleSpinBox* samplingAperture_{};
    QDoubleSpinBox* samplingWavelength_{};
    QLabel* samplingResult_{};
    QDoubleSpinBox* adcAltitude_{};
    QDoubleSpinBox* adcPressure_{};
    QDoubleSpinBox* adcTemperature_{};
    QDoubleSpinBox* adcHumidity_{};
    QDoubleSpinBox* adcBlueWavelength_{};
    QDoubleSpinBox* adcRedWavelength_{};
    QLabel* adcPredictionStatus_{};
    QCheckBox* adcOverlayEnabled_{};
    QCheckBox* spectrumEnabled_{};
    QComboBox* spectrumAxisControl_{};
    QSpinBox* spectrumTraceCenterControl_{};
    QSpinBox* spectrumApertureControl_{};
    QSpinBox* spectrumBackgroundGapControl_{};
    QSpinBox* spectrumBackgroundWidthControl_{};
    QSpinBox* spectrumSmoothingControl_{};
    QCheckBox* spectrumSubtractBackgroundControl_{};
    QDoubleSpinBox* spectrumCalibrationPixel0Control_{};
    QDoubleSpinBox* spectrumCalibrationWavelength0Control_{};
    QDoubleSpinBox* spectrumCalibrationPixel1Control_{};
    QDoubleSpinBox* spectrumCalibrationWavelength1Control_{};
    QDoubleSpinBox* spectrumPeakSigmaControl_{};
    QCheckBox* spectrumStackControl_{};
    QComboBox* spectrumReferencePreset_{};
    QLabel* spectrumStatus_{};
    QComboBox* sequenceControl_{};
    QTableWidget* sequenceSegmentsTable_{};
    QWidget* sequenceEditor_{};
    QSpinBox* sequenceCyclesControl_{};
    bool restoringAutorunEditorState_{false};
    QPushButton* autorunButton_{};
    QPushButton* safetyResetButton_{};
    QLabel* automationStatus_{};
    QSpinBox* autofocusStep_{};
    QComboBox* autofocusFocuserSelector_{};
    QComboBox* autofocusMetricSelector_{};
    QSpinBox* autofocusSettleMilliseconds_{};
    QDoubleSpinBox* autofocusReferenceTemperature_{};
    QDoubleSpinBox* autofocusCurrentTemperature_{};
    QDoubleSpinBox* autofocusStepsPerDegree_{};
    QSpinBox* autofocusFilterOffset_{};
    QPushButton* autofocusButton_{};
    QLabel* autofocusStatus_{};
    QCheckBox* tuningEnabled_{};
    QCheckBox* tuningOverlayEnabled_{};
    QComboBox* tuningFocuserSelector_{};
    QSpinBox* tuningStep_{};
    QSpinBox* tuningSettleFrames_{};
    QSpinBox* tuningSettleMilliseconds_{};
    QCheckBox* tuningThresholdEnabled_{};
    QDoubleSpinBox* tuningThreshold_{};
    QSpinBox* tuningThresholdRetrySeconds_{};
    QLabel* tuningThresholdStatus_{};
    QPushButton* autoTuningButton_{};
    QPushButton* resetTuningHistoryButton_{};
    QLabel* tuningStatus_{};
    QComboBox* guideDetectionControl_{};
    QWidget* guideDriftConfig_{};
    QCheckBox* guideDriftEnabled_{};
    QComboBox* guideDriftPattern_{};
    QDoubleSpinBox* guideDriftDistance_{};
    QDoubleSpinBox* guideDriftSpeed_{};
    QCheckBox* guideCentroidToFrameCenter_{};
    QDoubleSpinBox* guideRaAggressiveness_{};
    QDoubleSpinBox* guideDecAggressiveness_{};
    QDoubleSpinBox* guideMinimumMove_{};
    QDoubleSpinBox* guideMillisecondsPerPixel_{};
    QSpinBox* guideMaximumPulse_{};
    QSpinBox* guideFeatureRegionSize_{};
    QCheckBox* guideReverseRa_{};
    QCheckBox* guideReverseDec_{};
    QCheckBox* guideUseImageOrientation_{};
    QCheckBox* guideDivergenceProtection_{};
    QCheckBox* guideShowSearchRegion_{};
    QPushButton* guideButton_{};
    QLabel* guideStatus_{};
    GuidingGraphWidget* guidingGraphWidget_{};
    QCheckBox* liveStackControl_{};
    QCheckBox* previewSharpeningControl_{};
    QCheckBox* previewRgbAlignmentControl_{};
    QLabel* previewRgbAlignmentStatus_{};
    QSpinBox* previewSharpeningAmountControl_{};
    QSpinBox* previewSharpeningRadiusControl_{};
    QLabel* previewSharpeningStatus_{};
    QCheckBox* previewCalibrationControl_{};
    QDoubleSpinBox* hotPixelSigmaControl_{};
    QLabel* previewCalibrationStatus_{};
    QComboBox* liveStackModeControl_{};
    QDoubleSpinBox* liveStackSigmaControl_{};
    QSpinBox* liveStackWarmupControl_{};
    QCheckBox* liveStackLuckyControl_{};
    QSpinBox* liveStackKeepPercentControl_{};
    QCheckBox* liveStackAlignControl_{};
    QCheckBox* liveStackNormalizeControl_{};
    QDoubleSpinBox* liveStackMaximumNormalizationControl_{};
    QLabel* liveStackStatus_{};
    std::uint64_t liveStackRejectedFrames_{};
    double liveStackIntegratedExposureSeconds_{};
    QDoubleSpinBox* mosaicTargetWidth_{};
    QDoubleSpinBox* mosaicTargetHeight_{};
    QDoubleSpinBox* mosaicFieldWidth_{};
    QDoubleSpinBox* mosaicFieldHeight_{};
    QDoubleSpinBox* mosaicOverlap_{};
    QSpinBox* remotePortControl_{};
    QPushButton* remoteControlButton_{};
    QLabel* remoteControlStatus_{};
    QSpinBox* exposureControl_{};
    QSpinBox* gainControl_{};
    QDoubleSpinBox* fpsControl_{};
    QComboBox* formatControl_{};
    QComboBox* binningControl_{};
    QSpinBox* roiXControl_{};
    QSpinBox* roiYControl_{};
    QSpinBox* roiWidthControl_{};
    QSpinBox* roiHeightControl_{};
    QSpinBox* ramBufferControl_{};
    QSpinBox* preRecordSecondsControl_{};
    QPushButton* applyButton_{};
    QLineEdit* simulatorPlaybackPath_{};
    QLabel* simulatorPlaybackInfo_{};
    QCheckBox* simulatorPlaybackLoop_{};
    QPushButton* simulatorPlaybackBrowse_{};
    QPushButton* simulatorPlaybackClear_{};
    QLineEdit* outputPathControl_{};
    QLineEdit* captureOutputPathControl_{};
    QPushButton* captureDirectoryChooseButton_{};
    QPushButton* captureDirectoryOpenButton_{};
    QLineEdit* captureSubfolderPatternControl_{};
    QLineEdit* captureFilenamePatternControl_{};
    QLabel* captureFilenamePreview_{};
    QComboBox* captureLimitControl_{};
    QSpinBox* captureLimitValueControl_{};
    QComboBox* captureProfileControl_{};
    QComboBox* captureFilterControl_{};
    QComboBox* captureFormatControl_{};
    QPushButton* captureLimitButton_{};
    QPushButton* storageBenchmarkButton_{};
    QLabel* storageBenchmarkStatus_{};
    QLabel* captureLinkStatus_{};
    QPushButton* recordButton_{};
    QPushButton* recordingPauseButton_{};
    QPushButton* recordingStopButton_{};
    QLabel* captureProgressStatus_{};
    QLineEdit* sessionNoteControl_{};
    QLineEdit* captureMarkerControl_{};
    QPushButton* captureMarkerButton_{};
    QLabel* captureMarkerStatus_{};
    QTableWidget* recentSessionsTable_{};
    QLabel* recentSessionDetails_{};
    QTimer* recentSessionsRefreshTimer_{};
    std::uint64_t recentSessionsRefreshGeneration_{};
    QPlainTextEdit* scriptEditor_{};
    QPushButton* scriptRunButton_{};
    QPushButton* scriptResumeButton_{};
    QLabel* scriptStatus_{};
    QDateTimeEdit* scheduleEarliest_{};
    QDateTimeEdit* scheduleLatest_{};
    QDoubleSpinBox* scheduleMinimumTargetAltitude_{};
    QDoubleSpinBox* scheduleCurrentTargetAltitude_{};
    QDoubleSpinBox* scheduleMaximumSunAltitude_{};
    QDoubleSpinBox* scheduleCurrentSunAltitude_{};
    QDoubleSpinBox* scheduleMaximumMoonAltitude_{};
    QDoubleSpinBox* scheduleCurrentMoonAltitude_{};
    QDoubleSpinBox* scheduleMinimumFlipMinutes_{};
    QDoubleSpinBox* scheduleCurrentFlipMinutes_{};
    QCheckBox* scheduleUseMountAltitude_{};
    QCheckBox* scheduleManualConfirmation_{};
    QPushButton* scheduleButton_{};
    QLabel* scheduleStatus_{};
    QLabel* receivedStatus_{};
    QLabel* recordedStatus_{};
    QLabel* droppedStatus_{};
    QLabel* queueStatus_{};
    QLabel* mountMeridianWarning_{};
    QLabel* messageLabel_{};
    QTimer* previewTimer_{};
    QTimer* statisticsTimer_{};
    QTimer* autorunTimer_{};
    QTimer* autorunIntervalTimer_{};
    QTimer* scriptTimer_{};
    QTimer* observationScheduleTimer_{};
    QTimer* captureLimitTimer_{};
    QTimer* mountWcsTimer_{};
    std::chrono::steady_clock::time_point statsStartedAt_{};
    std::chrono::steady_clock::time_point lastDiagnosticsLogAt_{};
    std::chrono::steady_clock::time_point lastAutoExposureAt_{};
    std::deque<std::tuple<std::chrono::steady_clock::time_point,
                          std::uint64_t, std::uint64_t>> statsHistory_;
    std::deque<std::tuple<std::chrono::system_clock::time_point,
                          std::uint64_t, std::uint64_t, std::uint64_t>> dropHistory_;
};

} // namespace planetcapture::ui
