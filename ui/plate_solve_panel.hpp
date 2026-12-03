#pragma once

#include "planetcapture/core/camera_types.hpp"
#include "planetcapture/processing/plate_solver.hpp"
#include "plate_solve_input.hpp"

#include <QWidget>
#include <QString>

#include <functional>
#include <chrono>
#include <optional>
#include <set>
#include <tuple>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QProcess;
class QPushButton;
class QSpinBox;

namespace planetcapture::ui {

class PlateSolvePanel final : public QWidget {
public:
    using FrameProvider = std::function<std::optional<Frame>()>;
    using OpticsProvider = std::function<SolverOptics()>;
    using MountRead = std::function<void(std::function<void(bool, double, double, const QString&)>)>;
    using MountAction = std::function<void(double, double,
        std::function<void(bool, const QString&)>)>;
    using SolutionHandler = std::function<void(const PlateSolveResult&)>;
    using CenterCompletion = std::function<void(bool, const QString&)>;
    using DetectedTargetSync = std::function<void(CenterCompletion)>;

    explicit PlateSolvePanel(QWidget* parent = nullptr,
                             QString settingsPrefix = {},
                             bool mountActionsEnabled = true);
    void setFrameProvider(FrameProvider provider);
    void solveFile(const QString& path, CenterCompletion completion = {});
    QString solveDirectory() const { return workingDirectory_; }
    void setOpticsProvider(OpticsProvider provider);
    void setMountRead(MountRead reader);
    void setMountSync(MountAction action);
    void setMountSlew(MountAction action);
    void setSolutionHandler(SolutionHandler handler);
    void setDetectedTargetSync(DetectedTargetSync action);
    // The primary camera keeps solver installation/search preferences on the
    // Options page.  Auxiliary-camera panels can leave this embedded so each
    // finder camera remains self-contained.
    QWidget* takeConfigurationWidget(QWidget* newParent);
    void solveAndCenterTarget(double rightAscensionHours,
                              double declinationDegrees,
                              int maximumCorrections = 3,
                              double toleranceArcminutes = 1.0,
                              CenterCompletion completion = {});

private:
    void browseExecutable(QLineEdit* target, const QString& title);
    void chooseImage();
    void readMountHint();
    void solveCurrent(bool sync, bool reslew);
    void beginSolve(const QString& sourceImage, bool sync, bool reslew, bool privateCopy = false);
    void launchAttempt();
    void finishProcess(int exitCode);
    void showResult(bool success, const QString& message);
    void finishClosedLoopFailure(const QString& message);
    void waitForFreshClosedLoopFrame();
    void saveSettings() const;
    void restoreSettings();
    void saveLastResult(const PlateSolveResult& result) const;
    void restoreLastResult();

    FrameProvider frameProvider_;
    OpticsProvider opticsProvider_;
    MountRead mountRead_;
    MountAction mountSync_;
    MountAction mountSlew_;
    SolutionHandler solutionHandler_;
    DetectedTargetSync detectedTargetSync_;
    CenterCompletion centerCompletion_;
    CenterCompletion fileCompletion_;
    QString settingsPrefix_;
    bool mountActionsEnabled_{true};
    QComboBox* primarySolver_{};
    QComboBox* fallbackSolver_{};
    QCheckBox* fallbackEnabled_{};
    QLineEdit* astapPath_{};
    QLineEdit* astapCatalog_{};
    QLineEdit* plateSolve3Path_{};
    QLineEdit* sparseCatalog_{};
    QSpinBox* attempts_{};
    QSpinBox* timeoutSeconds_{};
    QDoubleSpinBox* searchRadius_{};
    QDoubleSpinBox* sparseRadius_{};
    QSpinBox* downsample_{};
    QSpinBox* maximumStars_{};
    QDoubleSpinBox* focalLength_{};
    QDoubleSpinBox* pixelSize_{};
    QLabel* fieldOfView_{};
    QDoubleSpinBox* raHint_{};
    QDoubleSpinBox* decHint_{};
    QCheckBox* blind_{};
    QLabel* status_{};
    QLabel* coordinates_{};
    QPlainTextEdit* log_{};
    QProcess* process_{};
    QPushButton* syncDetectedTargetButton_{};
    QWidget* configurationWidget_{};
    QLabel* externalConfigurationHint_{};
    QString workingDirectory_;
    QString workingImage_;
    SolverImageGeometry imageGeometry_;
    QString astapCatalogDirectory_;
    int currentSolver_{};
    int remainingAttempts_{};
    int effectiveDownsample_{};
    int recommendedDownsample_{1};
    std::set<int> attemptedAstapDownsamples_;
    bool fallbackTried_{};
    bool syncAfterSolve_{};
    bool reslewAfterSolve_{};
    double targetRa_{};
    double targetDec_{};
    int solveToken_{};
    bool closedLoopActive_{};
    int closedLoopCorrectionsRemaining_{};
    double closedLoopToleranceDegrees_{1.0 / 60.0};
    double closedLoopRightAscensionHours_{};
    double closedLoopDeclinationDegrees_{};
    std::uint64_t closedLoopLastFrameSequence_{};
    std::chrono::steady_clock::time_point closedLoopLastFrameReceivedAt_{};
    std::chrono::steady_clock::time_point closedLoopFreshFrameDeadline_{};
};

} // namespace planetcapture::ui
