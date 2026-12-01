#include "mosaic_capture_panel.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QEventLoop>
#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

using planetcapture::ui::MosaicCapturePanel;
using planetcapture::ui::MosaicCoverageWidget;

namespace {

constexpr double trueFieldDegrees = 0.155;
constexpr int imageWidth = 256;
constexpr double bodyRadiusPixels = 470.7;

double valueNoise(double x, double y, double cell)
{
    x /= cell;
    y /= cell;
    const int ix = static_cast<int>(std::floor(x));
    const int iy = static_cast<int>(std::floor(y));
    const double fx = x - ix;
    const double fy = y - iy;
    const auto hash = [](int a, int b) {
        unsigned value = static_cast<unsigned>(a) * 0x9e3779b9U ^
            static_cast<unsigned>(b) * 0x85ebca6bU ^ 0xc2b2ae35U;
        value ^= value >> 16;
        value *= 0x7feb352dU;
        value ^= value >> 15;
        return static_cast<double>(value & 0xffffU) / 32767.5 - 1.0;
    };
    const double top = hash(ix, iy) * (1.0 - fx) + hash(ix + 1, iy) * fx;
    const double bottom = hash(ix, iy + 1) * (1.0 - fx) +
        hash(ix + 1, iy + 1) * fx;
    return top * (1.0 - fy) + bottom * fy;
}

struct VirtualRig {
    QPointF startingCameraCentrePixels{-560.0, -80.0};
    QPointF mountDegrees;
    QPointF imageDriftDegrees;
    double motionGain{1.0};
    std::vector<QPointF> moves;
    int captures{};
    int refineAttempts{};
    bool geometryReady{};
    bool stoppedAtCaptureLimit{};
    MosaicCapturePanel* panel{};

    [[nodiscard]] QPointF cameraCentrePixels() const
    {
        return startingCameraCentrePixels + QPointF(
            (mountDegrees.x() * motionGain + imageDriftDegrees.x()) / trueFieldDegrees * imageWidth,
            (mountDegrees.y() * motionGain + imageDriftDegrees.y()) / trueFieldDegrees * imageWidth);
    }

    [[nodiscard]] QImage snapshot() const
    {
        QImage frame(imageWidth, imageWidth, QImage::Format_Grayscale8);
        const QPointF centre = cameraCentrePixels();
        for (int y = 0; y < imageWidth; ++y) {
            auto* row = frame.scanLine(y);
            for (int x = 0; x < imageWidth; ++x) {
                const double worldX = centre.x() + x - imageWidth * 0.5;
                const double worldY = centre.y() + y - imageWidth * 0.5;
                if (std::hypot(worldX, worldY) >= bodyRadiusPixels) {
                    row[x] = 4;
                    continue;
                }
                const double texture = 147.0 +
                    44.0 * valueNoise(worldX, worldY, 19.0) +
                    25.0 * valueNoise(worldX, worldY, 6.0) +
                    12.0 * valueNoise(worldX, worldY, 43.0);
                row[x] = static_cast<uchar>(std::clamp(
                    texture, 35.0, 238.0));
            }
        }
        return frame;
    }
};

bool require(bool condition, const char* message)
{
    if (!condition) std::fprintf(stderr, "FAILED: %s\n", message);
    return condition;
}

bool followingErrorRegression(bool stuck)
{
    VirtualRig rig;
    rig.startingCameraCentrePixels = {};
    rig.geometryReady = true;
    rig.motionGain = stuck ? 0.0 : 0.65;
    std::vector<QPointF> capturedPositions;
    std::vector<QPointF> recordedEndpoints;
    bool captureLimit = false;
    MosaicCapturePanel::Hooks hooks;
    hooks.begin = [](MosaicCapturePanel::Completion done) { done(true, {}); };
    hooks.previewSnapshot = [&] { return rig.snapshot(); };
    hooks.currentFieldOfView = [] { return std::optional<QSizeF>(QSizeF(trueFieldDegrees, trueFieldDegrees)); };
    hooks.currentObjectGeometry = [&]() -> std::optional<MosaicCapturePanel::ObjectGeometry> {
        return MosaicCapturePanel::ObjectGeometry{
            true, false, true, QPointF(imageWidth * 0.5, imageWidth * 0.5),
            bodyRadiusPixels * 2.0, QSize(imageWidth, imageWidth), true, 0.0, false};
    };
    const auto move = [&](double x, double y, MosaicCapturePanel::Completion done) {
        rig.moves.emplace_back(x, y);
        rig.mountDegrees = QPointF(x, y);
        done(true, {});
    };
    hooks.moveToSkyOffset = move;
    hooks.moveToOffset = [&](int, double x, double y, MosaicCapturePanel::Completion done) { move(x, y, done); };
    hooks.captureFrames = [&](int, int, MosaicCapturePanel::Completion done) {
        capturedPositions.push_back(rig.cameraCentrePixels());
        ++rig.captures;
        // The live SERs drifted during recording. Test that the post-recording
        // reference image retains coordinates for the same instant.
        rig.imageDriftDegrees += QPointF(0.004, -0.002);
        recordedEndpoints.push_back(rig.cameraCentrePixels());
        done(true, {});
        if (rig.captures >= 18 && rig.panel) {
            captureLimit = true;
            QTimer::singleShot(0, rig.panel, [&] {
                rig.panel->findChild<QPushButton*>(QStringLiteral("mosaicStop"))->click();
            });
        }
    };
    MosaicCapturePanel panel(std::move(hooks));
    rig.panel = &panel;
    panel.findChild<QCheckBox*>(QStringLiteral("mosaicCalibrateMountAxes"))->setChecked(false);
    panel.findChild<QDoubleSpinBox*>(QStringLiteral("mosaicSettlingSeconds"))->setValue(0.0);
    panel.findChild<QDoubleSpinBox*>(QStringLiteral("mosaicFieldWidth"))->setValue(trueFieldDegrees);
    panel.findChild<QDoubleSpinBox*>(QStringLiteral("mosaicFieldHeight"))->setValue(trueFieldDegrees);
    panel.findChild<QDoubleSpinBox*>(QStringLiteral("mosaicTargetWidth"))->setValue(0.32);
    panel.findChild<QDoubleSpinBox*>(QStringLiteral("mosaicTargetHeight"))->setValue(0.32);
    panel.findChild<QPushButton*>(QStringLiteral("mosaicRun"))->click();
    QEventLoop loop;
    QTimer poll;
    QObject::connect(&poll, &QTimer::timeout, &loop, [&] { if (!panel.isRunning()) loop.quit(); });
    poll.start(5);
    QTimer::singleShot(20000, &loop, &QEventLoop::quit);
    loop.exec();
    const auto status = panel.findChild<QLabel*>(QStringLiteral("mosaicStatus"))->text();
    std::printf("following-error stuck=%d moves=%zu captures=%d status=%s\n",
        stuck, rig.moves.size(), rig.captures, status.toUtf8().constData());
    bool okay = require(!panel.isRunning(), "following-error workflow finishes before watchdog");
    if (stuck) {
        okay &= require(rig.captures == 0 && status.contains(QStringLiteral("没有可测位移")),
                        "stationary mount stops without photographing a repeated tile");
    } else {
        okay &= require(!captureLimit && rig.captures >= 4 &&
                        status.contains(QStringLiteral("没有检测到剩余缺块")),
                        "following error and recording drift close the whole mosaic without repeated targets");
        for (std::size_t i = 1; i < capturedPositions.size(); ++i)
            okay &= require(std::hypot(capturedPositions[i].x() - capturedPositions[i - 1].x(),
                                       capturedPositions[i].y() - capturedPositions[i - 1].y()) > imageWidth * 0.25,
                            "successive recordings photograph distinct areas");
        const auto* coverage = dynamic_cast<MosaicCoverageWidget*>(
            panel.findChild<QWidget*>(QStringLiteral("mosaicFullDiskCoverage")));
        okay &= require(coverage && coverage->capturedTiles().size() == recordedEndpoints.size(),
                        "every recording retains an endpoint on the coverage map");
        if (coverage && coverage->capturedTiles().size() == recordedEndpoints.size()) {
            for (std::size_t i = 0; i < recordedEndpoints.size(); ++i) {
                const auto& tile = coverage->capturedTiles()[i].tile;
                const QPointF mapPixels((tile.centerX - 0.16) / trueFieldDegrees * imageWidth,
                                        (tile.centerY - 0.16) / trueFieldDegrees * imageWidth);
                okay &= require(std::hypot(mapPixels.x() - recordedEndpoints[i].x(),
                                           mapPixels.y() - recordedEndpoints[i].y()) < 5.0,
                                "coverage coordinates follow the post-recording image including drift");
            }
        }
    }
    QPointF previous;
    for (const auto& command : rig.moves) {
        okay &= require(std::abs(command.x() - previous.x()) <= 0.0151 &&
                        std::abs(command.y() - previous.y()) <= 0.0151,
                        "feedback corrections preserve the mount step limit");
        previous = command;
    }
    if (panel.isRunning()) panel.findChild<QPushButton*>(QStringLiteral("mosaicStop"))->click();
    return okay;
}

} // namespace

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    QTemporaryDir settingsRoot;
    if (!require(settingsRoot.isValid(), "temporary settings directory")) return 1;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                       settingsRoot.path());
    QCoreApplication::setOrganizationName(QStringLiteral("PlanetCaptureTests"));
    QCoreApplication::setApplicationName(QStringLiteral("MosaicWorkflow"));

    VirtualRig rig;
    int stopRequests = 0;
    MosaicCapturePanel::Hooks hooks;
    hooks.begin = [](MosaicCapturePanel::Completion done) { done(true, {}); };
    hooks.stopMotion = [&] { ++stopRequests; };
    hooks.moveToSkyOffset = [&rig](double east, double north,
                                   MosaicCapturePanel::Completion done) {
        rig.moves.emplace_back(east, north);
        rig.mountDegrees = QPointF(east, north);
        done(true, {});
    };
    hooks.moveToOffset = [&rig](int, double east, double north,
                               MosaicCapturePanel::Completion done) {
        rig.moves.emplace_back(east, north);
        rig.mountDegrees = QPointF(east, north);
        done(true, {});
    };
    hooks.previewSnapshot = [&rig] { return rig.snapshot(); };
    hooks.captureFrames = [&rig](int, int,
                                 MosaicCapturePanel::Completion done) {
        ++rig.captures;
        done(true, {});
        if (rig.captures >= 2 && rig.panel) {
            rig.stoppedAtCaptureLimit = true;
            QTimer::singleShot(0, rig.panel, [&rig] {
                auto* stop = rig.panel->findChild<QPushButton*>(
                    QStringLiteral("mosaicStop"));
                if (stop) stop->click();
            });
        }
    };
    hooks.currentFieldOfView = [&rig]() -> std::optional<QSizeF> {
        const double field = rig.geometryReady ? trueFieldDegrees : 0.60;
        return QSizeF(field, field);
    };
    hooks.currentObjectGeometry = [&rig]()
        -> std::optional<MosaicCapturePanel::ObjectGeometry> {
        const QPointF centre = rig.cameraCentrePixels();
        return MosaicCapturePanel::ObjectGeometry{
            true, true, rig.geometryReady,
            QPointF(imageWidth * 0.5 - centre.x(),
                    imageWidth * 0.5 - centre.y()),
            bodyRadiusPixels * 2.0, QSize(imageWidth, imageWidth),
            rig.geometryReady, 0.0, false};
    };
    hooks.refineObjectGeometry = [&rig] {
        ++rig.refineAttempts;
        // Reference features become unambiguous only after several short
        // moves bring substantially more of the lunar surface into view.
        if (rig.mountDegrees.x() > 0.050) rig.geometryReady = true;
    };

    MosaicCapturePanel panel(std::move(hooks));
    rig.panel = &panel;
    auto* target = panel.findChild<QComboBox*>(QStringLiteral("mosaicTarget"));
    auto* settle = panel.findChild<QDoubleSpinBox*>(
        QStringLiteral("mosaicSettlingSeconds"));
    auto* frameCount = panel.findChild<QSpinBox*>(
        QStringLiteral("mosaicFramesPerTile"));
    auto* calibrate = panel.findChild<QCheckBox*>(
        QStringLiteral("mosaicCalibrateMountAxes"));
    auto* run = panel.findChild<QPushButton*>(QStringLiteral("mosaicRun"));
    auto* field = panel.findChild<QDoubleSpinBox*>(
        QStringLiteral("mosaicFieldWidth"));
    auto* coverage = dynamic_cast<MosaicCoverageWidget*>(
        panel.findChild<QWidget*>(QStringLiteral("mosaicFullDiskCoverage")));
    auto* status = panel.findChild<QLabel*>(QStringLiteral("mosaicStatus"));
    if (!require(target && settle && frameCount && calibrate && run && field && coverage,
                 "mosaic test controls present")) return 1;
    target->setCurrentIndex(1);
    // The synthetic rig renders a full illuminated sphere, not the current
    // wall-clock Moon phase. Keep coverage deterministic near new Moon too.
    panel.findChild<QDoubleSpinBox*>(QStringLiteral("mosaicLunarIllumination"))->setValue(100.0);
    settle->setValue(0.0);
    frameCount->setValue(1);
    calibrate->setChecked(true);
    if (!require(std::abs(field->value() - 0.60) < 0.0001,
                 "test starts with deliberately wrong FOV")) return 1;

    run->click();
    QEventLoop loop;
    QTimer poll;
    poll.setInterval(20);
    QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
        if (!panel.isRunning()) loop.quit();
    });
    poll.start();
    QTimer::singleShot(30000, &loop, &QEventLoop::quit);
    loop.exec();

    std::printf("moves=%zu captures=%d refine=%d fov=%.4f capturedTiles=%zu running=%d status=%s\n",
                rig.moves.size(), rig.captures, rig.refineAttempts,
                field->value(), coverage->capturedTiles().size(),
                panel.isRunning(), status ? status->text().toUtf8().constData() : "?");
    bool okay = require(!panel.isRunning(), "workflow finishes before watchdog");
    okay &= require(stopRequests == 1, "planner stop must request mount cancellation exactly once");
    okay &= require(rig.refineAttempts >= 1,
                    "provisional exploration attempts reference geometry");
    okay &= require(rig.geometryReady, "workflow reaches reliable local texture");
    okay &= require(std::abs(field->value() - trueFieldDegrees) < 0.0001,
                    "validated lunar scale replaces wrong equipment FOV");
    okay &= require(rig.captures >= 2,
                    "workflow continues after initial one-tile plan");
    okay &= require(rig.stoppedAtCaptureLimit,
                    "workflow reaches the simulation capture limit");
    okay &= require(coverage->capturedTiles().size() >= 2,
                    "recorded tiles survive geometric replanning");
    bool bounded = true;
    QPointF previous;
    for (std::size_t index = 0; index < rig.moves.size(); ++index) {
        const QPointF move = rig.moves[index] - previous;
        previous = rig.moves[index];
        if (std::abs(move.x()) > 0.0151 ||
            std::abs(move.y()) > 0.0151) bounded = false;
    }
    okay &= require(bounded, "all mount target increments stay below 0.9 arcmin");
    auto* clearManual = panel.findChild<QPushButton*>(
        QStringLiteral("mosaicClearManualTiles"));
    auto* recordManual = panel.findChild<QPushButton*>(
        QStringLiteral("mosaicRecordManualTile"));
    okay &= require(clearManual && recordManual,
                    "manual stitching controls present");
    if (clearManual && recordManual) {
        clearManual->click();
        rig.geometryReady = false;
        rig.mountDegrees = {};
        recordManual->click();
        okay &= require(coverage->capturedTiles().size() == 1,
                        "thin first lunar sliver is recorded provisionally");
        rig.mountDegrees = QPointF(0.012, 0.0);
        recordManual->click();
        okay &= require(coverage->capturedTiles().size() == 2,
                        "second manual tile follows overlapping texture");
    }

    // The other hard start condition is a completely interior lunar view:
    // there is no limb and no brightness-centroid direction, yet a surface
    // reference may anchor it before any exploration movement.
    VirtualRig interior;
    interior.startingCameraCentrePixels = {};
    MosaicCapturePanel::Hooks interiorHooks;
    interiorHooks.begin = [](MosaicCapturePanel::Completion done) {
        done(true, {});
    };
    interiorHooks.previewSnapshot = [&interior] { return interior.snapshot(); };
    interiorHooks.currentFieldOfView = [&interior]()
        -> std::optional<QSizeF> {
        const double field = interior.geometryReady ? trueFieldDegrees : 0.60;
        return QSizeF(field, field);
    };
    interiorHooks.currentObjectGeometry = [&interior]()
        -> std::optional<MosaicCapturePanel::ObjectGeometry> {
        if (!interior.geometryReady)
            return MosaicCapturePanel::ObjectGeometry{
                false, true, false, {}, 0.0,
                QSize(imageWidth, imageWidth), false, 0.0, false};
        return MosaicCapturePanel::ObjectGeometry{
            true, true, true, QPointF(128.0, 128.0),
            bodyRadiusPixels * 2.0, QSize(imageWidth, imageWidth),
            true, 0.0, false};
    };
    interiorHooks.refineObjectGeometry = [&interior] {
        ++interior.refineAttempts;
        interior.geometryReady = true;
    };
    MosaicCapturePanel* interiorPanel = nullptr;
    interiorHooks.captureFrames = [&interior, &interiorPanel](
        int, int, MosaicCapturePanel::Completion done) {
        ++interior.captures;
        done(true, {});
        if (interiorPanel) QTimer::singleShot(0, interiorPanel,
            [interiorPanel] {
                if (auto* stop = interiorPanel->findChild<QPushButton*>(
                        QStringLiteral("mosaicStop"))) stop->click();
            });
    };
    MosaicCapturePanel interiorPanelObject(std::move(interiorHooks));
    interiorPanel = &interiorPanelObject;
    auto* interiorTarget = interiorPanel->findChild<QComboBox*>(
        QStringLiteral("mosaicTarget"));
    auto* interiorCalibrate = interiorPanel->findChild<QCheckBox*>(
        QStringLiteral("mosaicCalibrateMountAxes"));
    auto* interiorSettle = interiorPanel->findChild<QDoubleSpinBox*>(
        QStringLiteral("mosaicSettlingSeconds"));
    auto* interiorField = interiorPanel->findChild<QDoubleSpinBox*>(
        QStringLiteral("mosaicFieldWidth"));
    auto* interiorRun = interiorPanel->findChild<QPushButton*>(
        QStringLiteral("mosaicRun"));
    if (interiorTarget && interiorCalibrate && interiorSettle &&
        interiorField && interiorRun) {
        interiorTarget->setCurrentIndex(1);
        interiorPanel->findChild<QDoubleSpinBox*>(QStringLiteral("mosaicLunarIllumination"))->setValue(100.0);
        interiorCalibrate->setChecked(false);
        interiorSettle->setValue(0.0);
        interiorRun->click();
        QEventLoop interiorLoop;
        QTimer interiorPoll;
        interiorPoll.setInterval(20);
        QObject::connect(&interiorPoll, &QTimer::timeout, &interiorLoop, [&] {
            if (!interiorPanel->isRunning()) interiorLoop.quit();
        });
        interiorPoll.start();
        QTimer::singleShot(5000, &interiorLoop, &QEventLoop::quit);
        interiorLoop.exec();
        okay &= require(!interiorPanel->isRunning() && interior.captures == 1,
                        "interior lunar field is captured without blind motion");
        okay &= require(interior.refineAttempts >= 1 && interior.geometryReady &&
                        std::abs(interiorField->value() - trueFieldDegrees) < 0.0001,
                        "limb-free first tile anchors from surface reference");
    } else {
        okay &= require(false, "interior mosaic test controls present");
    }
    okay &= followingErrorRegression(false);
    okay &= followingErrorRegression(true);
    return okay ? 0 : 1;
}
