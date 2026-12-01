#include "multi_camera_workspace.hpp"

#include "camera_control_panel.hpp"
#include "camera_settings_persistence.hpp"
#include "collapsible_section.hpp"
#include "plate_solve_panel.hpp"
#include "preview_widget.hpp"
#include "planetcapture/core/camera_driver.hpp"
#include "planetcapture/core/frame_pipeline.hpp"
#include "planetcapture/core/logging.hpp"
#include "planetcapture/core/multi_camera_sync.hpp"
#include "planetcapture/recording/avi_writer.hpp"
#include "planetcapture/recording/fits_sequence_writer.hpp"
#include "planetcapture/recording/ser_writer.hpp"
#include "planetcapture/drivers/simulator_camera_driver.hpp"
#ifdef PLANETCAPTURE_WITH_ZWO
#include "planetcapture/drivers/zwo_camera_driver.hpp"
#endif
#ifdef PLANETCAPTURE_WITH_QHY
#include "planetcapture/drivers/qhy_camera_driver.hpp"
#endif
#ifdef PLANETCAPTURE_WITH_TOUPTEK
#include "planetcapture/drivers/touptek_camera_driver.hpp"
#endif

#include <QComboBox>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QDoubleSpinBox>
#include <QCheckBox>
#include <QElapsedTimer>
#include <QFormLayout>
#include <QDateTime>
#include <QDesktopServices>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHash>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMdiArea>
#include <QMdiSubWindow>
#include <QPushButton>
#include <QSettings>
#include <QSet>
#include <QSpinBox>
#include <QStandardPaths>
#include <QThreadPool>
#include <QTimer>
#include <QUuid>
#include <cmath>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <format>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <stdexcept>
#include <thread>
#include <utility>

namespace planetcapture::ui {
namespace {

constexpr auto kRememberedMultiCameraKey = "devices/multiCamera/connectionKeys";

struct BackgroundDiskSpaceProbe {
    std::atomic_bool running{false};
    std::atomic_bool valid{false};
    std::atomic_uint64_t availableBytes{0};
};

void requestDiskSpaceProbe(const std::shared_ptr<BackgroundDiskSpaceProbe>& state,
                           std::filesystem::path directory)
{
    if (!state || directory.empty()) return;
    bool expected = false;
    if (!state->running.compare_exchange_strong(expected, true)) return;
    QThreadPool::globalInstance()->start(
        [state, directory = std::move(directory)] {
            std::error_code error;
            const auto storage = std::filesystem::space(directory, error);
            if (error) {
                state->valid.store(false);
            } else {
                state->availableBytes.store(storage.available);
                state->valid.store(true);
            }
            state->running.store(false);
        });
}

void rememberMultiCameraConnection(const QString& key)
{
    if (key.isEmpty()) return;
    QSettings settings;
    auto keys = settings.value(QString::fromLatin1(kRememberedMultiCameraKey))
                    .toStringList();
    // Physical cameras can only have one live SDK handle.  Reconnecting one
    // must not append the same remembered entry indefinitely.  Simulator and
    // playback entries intentionally retain multiplicity.
    if (!key.startsWith(QStringLiteral("Simulator|")) &&
        !key.startsWith(QStringLiteral("Playback|")) && keys.contains(key)) {
        return;
    }
    keys.push_back(key);
    settings.setValue(QString::fromLatin1(kRememberedMultiCameraKey), keys);
}

QString formatName(PixelFormat format)
{
    switch (format) {
    case PixelFormat::Mono8: return QStringLiteral("Mono 8-bit");
    case PixelFormat::Mono16: return QStringLiteral("Mono 16-bit");
    case PixelFormat::Raw8: return QStringLiteral("RAW 8-bit");
    case PixelFormat::Raw16: return QStringLiteral("RAW 16-bit");
    case PixelFormat::Rgb24: return QStringLiteral("RGB 24-bit");
    case PixelFormat::Bgr24: return QStringLiteral("BGR 24-bit");
    }
    return QStringLiteral("Unknown");
}

std::string settingsSummary(const CameraSettings& settings)
{
    return std::format(
        "exposure_us={} gain={} roi={}x{}+{},{} bin={} format={} requested_fps={:.2f}",
        settings.exposureMicroseconds, settings.gain,
        settings.roi.width, settings.roi.height, settings.roi.x, settings.roi.y,
        settings.binning, formatName(settings.pixelFormat).toStdString(),
        settings.requestedFramesPerSecond);
}

std::uint64_t toSerTimestamp(std::chrono::system_clock::time_point time)
{
    constexpr std::int64_t ticksBetweenEpochs = 621355968000000000LL;
    const auto ticksSinceUnixEpoch =
        std::chrono::duration_cast<std::chrono::nanoseconds>(time.time_since_epoch()).count() / 100;
    return static_cast<std::uint64_t>(ticksBetweenEpochs + ticksSinceUnixEpoch);
}

SerFormat serFormatFor(const CameraSettings& settings, BayerPattern bayerPattern)
{
    SerFormat format;
    format.width = settings.roi.width;
    format.height = settings.roi.height;
    format.pixelDepthPerPlane =
        settings.pixelFormat == PixelFormat::Mono16 ||
                settings.pixelFormat == PixelFormat::Raw16 ? 16U : 8U;
    switch (settings.pixelFormat) {
    case PixelFormat::Mono8:
    case PixelFormat::Mono16: format.colorId = SerColorId::Mono; break;
    case PixelFormat::Raw8:
    case PixelFormat::Raw16:
        switch (bayerPattern) {
        case BayerPattern::Rggb: format.colorId = SerColorId::BayerRggb; break;
        case BayerPattern::Grbg: format.colorId = SerColorId::BayerGrbg; break;
        case BayerPattern::Gbrg: format.colorId = SerColorId::BayerGbrg; break;
        case BayerPattern::Bggr: format.colorId = SerColorId::BayerBggr; break;
        case BayerPattern::None: format.colorId = SerColorId::Mono; break;
        }
        break;
    case PixelFormat::Rgb24: format.colorId = SerColorId::Rgb; break;
    case PixelFormat::Bgr24: format.colorId = SerColorId::Bgr; break;
    }
    return format;
}

class CameraPane final : public QWidget {
public:
    CameraPane(std::unique_ptr<ICameraDriver> driver,
               std::string cameraId,
               QString cameraName,
               std::string sessionTag,
               QString rememberedConnectionKey,
               MultiCameraWorkspace::CapturePathResolver capturePathResolver,
               MultiCameraWorkspace::MainCameraFieldProvider mainCameraFieldProvider,
               std::function<void()> stateChangedHandler,
               QWidget* parent = nullptr,
               bool autoConnect = false,
               bool rememberOnFirstSuccess = true)
        : QWidget(parent),
          driver_(std::move(driver)),
          cameraId_(std::move(cameraId)),
          cameraName_(std::move(cameraName)),
          sessionTag_(std::move(sessionTag)),
          rememberedConnectionKey_(std::move(rememberedConnectionKey)),
          capturePathResolver_(std::move(capturePathResolver)),
          mainCameraFieldProvider_(std::move(mainCameraFieldProvider)),
          stateChangedHandler_(std::move(stateChangedHandler)),
          rememberOnFirstSuccess_(rememberOnFirstSuccess)
    {
        setObjectName(QStringLiteral("consoleCameraInstancePanel"));
        auto* root = new QVBoxLayout(this);
        root->setContentsMargins(6, 6, 6, 6);
        auto* toolbar = new QHBoxLayout;
        connectionButton_ = new QPushButton(tr("连接"), this);
        connectionButton_->setObjectName(QStringLiteral("cameraInstanceConnection"));
        applyButton_ = new QPushButton(tr("完整参数见下方"), this);
        applyButton_->setObjectName(QStringLiteral("cameraInstanceApplyParameters"));
        applyButton_->setEnabled(false);
        applyButton_->setVisible(false);
        status_ = new QLabel(tr("未连接"), this);
        toolbar->addWidget(connectionButton_);
        toolbar->addWidget(applyButton_);
        toolbar->addWidget(status_, 1);
        root->addLayout(toolbar);

        previewPanel_ = new QWidget(this);
        previewPanel_->setObjectName(QStringLiteral("cameraInstancePreviewPanel"));
        auto* previewLayout = new QVBoxLayout(previewPanel_);
        previewLayout->setContentsMargins(4, 4, 4, 4);
        previewLayout->setSpacing(2);
        const auto* simulatorDriver = dynamic_cast<const SimulatorCameraDriver*>(
            driver_.get());
        const bool simulatorSource = simulatorDriver != nullptr;
        const bool playbackSource = simulatorDriver && simulatorDriver->hasPlaybackFile();
        sourceBadge_ = new QLabel(
            playbackSource
                ? tr("录像回放来源 · %1").arg(cameraName_)
                : (simulatorSource
                    ? tr("测试模拟画面 · 不是相机实拍")
                    : tr("实拍来源 · %1").arg(cameraName_)),
            previewPanel_);
        sourceBadge_->setObjectName(QStringLiteral("cameraInstanceSourceBadge"));
        sourceBadge_->setProperty("simulatorSource", simulatorSource);
        sourceBadge_->setToolTip(
            tr("设备名称：%1\n设备 ID：%2")
                .arg(cameraName_, QString::fromStdString(cameraId_)));
        sourceBadge_->setStyleSheet(
            playbackSource
                ? QStringLiteral("QLabel { color:#72cfff; font-weight:600; padding:2px 4px; }")
                : (simulatorSource
                    ? QStringLiteral("QLabel { color:#ffb454; font-weight:600; padding:2px 4px; }")
                    : QStringLiteral("QLabel { color:#72d6a1; padding:2px 4px; }")));
        previewLayout->addWidget(sourceBadge_);

        preview_ = new PreviewWidget(previewPanel_);
        preview_->setObjectName(QStringLiteral("cameraInstancePreview"));
        preview_->setMinimumSize(0, 0);
        preview_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        previewLayout->addWidget(preview_, 1);

        controlsContainer_ = new QWidget(this);
        controlsContainer_->setObjectName(
            QStringLiteral("cameraInstanceControlsContainer"));
        auto* controlsContainerLayout = new QVBoxLayout(controlsContainer_);
        controlsContainerLayout->setContentsMargins(0, 0, 0, 0);
        controlsContainerLayout->setSpacing(6);
        cameraControlPanel_ = new CameraControlPanel(controlsContainer_);
        cameraControlPanel_->setObjectName(
            QStringLiteral("cameraInstanceFullControlPanel"));
        cameraControlPanel_->setPersistenceKey(rememberedConnectionKey_);
        cameraControlPanel_->setImageSettingsHandler(
            [this](const CameraSettings& requested) {
                return applySettings(requested);
            });
        cameraControlPanel_->setAppliedHandler(
            [this](const CameraControlDescriptor& descriptor,
                   const CameraControlValue&) {
                const bool transportRestartRequired =
                    descriptor.key == "readout_speed" ||
                    descriptor.key == "usb_bandwidth" ||
                    descriptor.key == "precise_frame_rate";
                if (transportRestartRequired && driver_->isStreaming()) {
                    status_->setText(
                        tr("正在应用 %1 并刷新数据流…")
                            .arg(QString::fromStdString(descriptor.displayName)));
                    QTimer::singleShot(0, this, [this] {
                        try {
                            static_cast<void>(applySettings(driver_->settings()));
                        } catch (const std::exception&) {
                            // applySettings has already reported the error.
                        }
                    });
                } else if (descriptor.momentary) {
                    status_->setText(
                        tr("已触发 %1；等待后续画面更新")
                            .arg(QString::fromStdString(descriptor.displayName)));
                }
            });
        cameraControlPanel_->setRoiSelectionHandler([this](bool enabled) {
            preview_->setRoiSelectionEnabled(enabled);
        });
        preview_->setRoiSelectionHandler([this](const QRect& selection) {
            QSize frameSize;
            {
                std::scoped_lock lock(frameMutex_);
                frameSize = latestFrameSize_;
            }
            cameraControlPanel_->applyPreviewRoi(selection, frameSize);
            preview_->resetView();
        });
        cameraControlPanel_->setErrorHandler([this](const QString& error) {
            status_->setText(tr("参数写入失败：%1").arg(error));
            status_->setStyleSheet(QStringLiteral("color:#ff6b6b;"));
        });
        controlsContainerLayout->addWidget(cameraControlPanel_);

        auto* recording = new QHBoxLayout;
        outputDirectory_ = new QLineEdit(
            QDir(QStandardPaths::writableLocation(QStandardPaths::PicturesLocation))
                .filePath(QStringLiteral("PlanetCapture")), this);
        auto* browseButton = new QPushButton(tr("选择文件夹…"), this);
        auto* openFolderButton = new QPushButton(tr("打开文件夹"), this);
        recordingFormat_ = new QComboBox(this);
        recordingFormat_->addItems({QStringLiteral("SER"), QStringLiteral("FITS"),
                                    QStringLiteral("AVI")});
        recordButton_ = new QPushButton(tr("开始拍摄"), this);
        recordButton_->setObjectName(QStringLiteral("cameraInstanceRecord"));
        recording->addWidget(outputDirectory_, 1);
        recording->addWidget(browseButton);
        recording->addWidget(openFolderButton);
        recording->addWidget(recordingFormat_);
        recording->addWidget(recordButton_);
        controlsContainerLayout->addLayout(recording);

        const auto solveScopeHash = QString::fromLatin1(
            QCryptographicHash::hash(rememberedConnectionKey_.toUtf8(),
                                     QCryptographicHash::Sha256)
                .toHex().left(16));
        linkMainCameraField_ = new QCheckBox(
            tr("在附加相机预览中显示主相机光轴与视场框"),
            controlsContainer_);
        linkMainCameraField_->setObjectName(
            QStringLiteral("additionalCameraMainFieldOverlay"));
        plateSolvePanel_ = new PlateSolvePanel(
            controlsContainer_,
            QStringLiteral("plateSolve/additional/%1").arg(solveScopeHash),
            false);
        plateSolvePanel_->setObjectName(
            QStringLiteral("additionalCameraPlateSolvePanel"));
        plateSolvePanel_->setFrameProvider([this]() -> std::optional<Frame> {
            std::scoped_lock lock(frameMutex_);
            if (latestPresentedFrame_) return latestPresentedFrame_;
            return latestFrame_;
        });
        plateSolvePanel_->setOpticsProvider([this] {
            double effectivePixelSize = 0.0;
            std::uint32_t width = 0;
            std::uint32_t height = 0;
            try {
                const auto capabilities = driver_->capabilities();
                const auto settings = driver_->settings();
                effectivePixelSize = capabilities.pixelSizeMicrometers *
                    std::max<std::uint32_t>(1, settings.binning);
                width = settings.roi.width;
                height = settings.roi.height;
            } catch (...) {
                std::scoped_lock lock(frameMutex_);
                if (latestPresentedFrame_) {
                    width = latestPresentedFrame_->descriptor.width;
                    height = latestPresentedFrame_->descriptor.height;
                }
            }
            // Zero focal length leaves the independently saved finder focal
            // length in the auxiliary PlateSolvePanel untouched.
            return std::tuple<double, double, std::uint32_t, std::uint32_t>{
                effectivePixelSize, 0.0, width, height};
        });
        plateSolvePanel_->setSolutionHandler([this](const PlateSolveResult& result) {
            auxiliaryPlateSolution_ = result;
            updateLinkedCameraOverlay();
        });
        controlsContainerLayout->addWidget(linkMainCameraField_);
        controlsContainerLayout->addWidget(new CollapsibleSection(
            tr("附加相机解析与主镜同轴"), plateSolvePanel_,
            QStringLiteral("additionalCameraPlateSolveSection"),
            QStringLiteral("camera/%1/sections/plateSolve").arg(solveScopeHash),
            false, controlsContainer_));
        root->addWidget(controlsContainer_, 1);

        {
            QSettings settings;
            settings.beginGroup(cameraPreferenceGroup(rememberedConnectionKey_));
            const auto savedDirectory = settings.value(
                QStringLiteral("pane/outputDirectory")).toString().trimmed();
            if (!savedDirectory.isEmpty()) outputDirectory_->setText(savedDirectory);
            recordingFormat_->setCurrentIndex(std::clamp(
                settings.value(QStringLiteral("pane/recordingFormat"), 0).toInt(),
                0, recordingFormat_->count() - 1));
            linkMainCameraField_->setChecked(settings.value(
                QStringLiteral("pane/showMainCameraField"), true).toBool());
            settings.endGroup();
        }

        previewTimer_ = new QTimer(this);
        previewTimer_->setInterval(33);
        connect(previewTimer_, &QTimer::timeout, this, [this] { presentLatestFrame(); });
        connect(connectionButton_, &QPushButton::clicked, this, [this] {
            if (driver_->isConnected()) {
                disconnectCamera();
            } else {
                connectCamera();
            }
        });
        connect(outputDirectory_, &QLineEdit::editingFinished, this, [this] {
            QSettings settings;
            settings.beginGroup(cameraPreferenceGroup(rememberedConnectionKey_));
            settings.setValue(QStringLiteral("pane/outputDirectory"),
                              outputDirectory_->text().trimmed());
            settings.endGroup();
        });
        connect(recordingFormat_, &QComboBox::currentIndexChanged, this,
                [this](int index) {
                    QSettings settings;
                    settings.beginGroup(cameraPreferenceGroup(rememberedConnectionKey_));
                    settings.setValue(QStringLiteral("pane/recordingFormat"), index);
                    settings.endGroup();
                });
        connect(linkMainCameraField_, &QCheckBox::toggled, this,
                [this](bool enabled) {
                    QSettings settings;
                    settings.beginGroup(cameraPreferenceGroup(
                        rememberedConnectionKey_));
                    settings.setValue(QStringLiteral("pane/showMainCameraField"),
                                      enabled);
                    settings.endGroup();
                    updateLinkedCameraOverlay();
                });
        connect(browseButton, &QPushButton::clicked, this, [this] {
            const auto path = QFileDialog::getExistingDirectory(
                this, tr("选择拍摄目录"), outputDirectory_->text());
            if (!path.isEmpty()) outputDirectory_->setText(path);
        });
        connect(openFolderButton, &QPushButton::clicked, this, [this] {
            QDir directory(outputDirectory_->text().trimmed());
            if (!directory.exists() && !directory.mkpath(QStringLiteral("."))) {
                status_->setText(tr("无法创建拍摄文件夹"));
                status_->setStyleSheet(QStringLiteral("color:#ff6b6b;"));
                return;
            }
            if (!QDesktopServices::openUrl(
                    QUrl::fromLocalFile(directory.absolutePath()))) {
                status_->setText(tr("无法打开拍摄文件夹"));
                status_->setStyleSheet(QStringLiteral("color:#ff6b6b;"));
            }
        });
        connect(recordButton_, &QPushButton::clicked, this, [this] {
            if (isRecording()) {
                stopRecording();
            } else {
                const auto runId = QDateTime::currentDateTimeUtc().toString("yyyyMMdd-HHmmss-zzz");
                QString error;
                if (!startRecording(runId, &error)) {
                    QMessageBox::warning(this, tr("拍摄失败"), error);
                }
            }
        });

        if (autoConnect) connectCamera();
    }

    ~CameraPane() override
    {
        QSettings settings;
        settings.beginGroup(cameraPreferenceGroup(rememberedConnectionKey_));
        if (outputDirectory_) {
            settings.setValue(QStringLiteral("pane/outputDirectory"),
                              outputDirectory_->text().trimmed());
        }
        if (recordingFormat_) {
            settings.setValue(QStringLiteral("pane/recordingFormat"),
                              recordingFormat_->currentIndex());
        }
        if (linkMainCameraField_) {
            settings.setValue(QStringLiteral("pane/showMainCameraField"),
                              linkMainCameraField_->isChecked());
        }
        settings.endGroup();
        shutdownRecordingBlocking();
        disconnectCameraNow();
    }

    [[nodiscard]] QJsonObject diagnostics() const
    {
        const auto statistics = driver_->statistics();
        CameraSettings settings;
        bool settingsAvailable = false;
        try {
            settings = driver_->settings();
            settingsAvailable = true;
        } catch (const std::exception&) {
            // A disconnected panel is a valid UI state.  Diagnostics must be
            // exportable before first connection and after a failed connect.
        }
        QString recorderError;
        {
            std::scoped_lock lock(recordingMutex_);
            recorderError = recorderError_;
        }
        return {
            {QStringLiteral("session"), QString::fromStdString(sessionTag_)},
            {QStringLiteral("camera"), cameraName_},
            {QStringLiteral("cameraId"), QString::fromStdString(cameraId_)},
            {QStringLiteral("sourceKind"),
             sourceBadge_->text().startsWith(tr("录像回放来源"))
                 ? QStringLiteral("playback")
                 : (cameraId_.starts_with("simulator") ? QStringLiteral("simulator")
                                                        : QStringLiteral("physical"))},
            {QStringLiteral("controlsExpanded"), true},
            {QStringLiteral("recordingFinalizing"), recordingFinalizing_.load()},
            {QStringLiteral("connected"), driver_->isConnected()},
            {QStringLiteral("streaming"), driver_->isStreaming()},
            {QStringLiteral("settingsAvailable"), settingsAvailable},
            {QStringLiteral("receivedFrames"), static_cast<double>(received_.load())},
            {QStringLiteral("presentedFrames"), static_cast<double>(presented_.load())},
            {QStringLiteral("driverDroppedFrames"),
             static_cast<double>(statistics.framesDroppedByDriver)},
            {QStringLiteral("sdkDroppedFrames"),
             static_cast<double>(statistics.framesDroppedBySdk)},
            {QStringLiteral("error"), QString::fromStdString(statistics.lastError)},
            {QStringLiteral("exposureMicroseconds"),
             static_cast<double>(settings.exposureMicroseconds)},
            {QStringLiteral("gain"), static_cast<double>(settings.gain)},
            {QStringLiteral("roiWidth"), static_cast<double>(settings.roi.width)},
            {QStringLiteral("roiHeight"), static_cast<double>(settings.roi.height)},
            {QStringLiteral("binning"), static_cast<double>(settings.binning)},
            {QStringLiteral("pixelFormat"), formatName(settings.pixelFormat)},
            {QStringLiteral("requestedFramesPerSecond"), settings.requestedFramesPerSecond},
            {QStringLiteral("recording"), isRecording()},
            {QStringLiteral("recordedFrames"), static_cast<double>(recordedFrames_.load())},
            {QStringLiteral("recorderDroppedFrames"),
             static_cast<double>(recorderDroppedFrames_.load())},
            {QStringLiteral("recordingPath"), activePath_},
            {QStringLiteral("recordingError"), recorderError},
            {QStringLiteral("additionalPlateSolved"),
             auxiliaryPlateSolution_.has_value() &&
                 auxiliaryPlateSolution_->success},
            {QStringLiteral("mainCameraFieldLinked"),
             linkMainCameraField_ && linkMainCameraField_->isChecked()},
        };
    }

    [[nodiscard]] bool isRecording() const noexcept
    {
        return recording_.load() || recordingFinalizing_.load();
    }

    bool prepareRemoval(QString* error)
    {
        if (isRecording()) {
            if (error) *error = tr("该相机正在拍摄或写入缓存。请停止拍摄并等待缓存保存完毕后再删除。");
            return false;
        }
        rememberOnFirstSuccess_ = false;
        setEnabled(false);
        disconnectCameraNow();
        return true;
    }

    [[nodiscard]] QWidget* previewPanel() const noexcept
    {
        return previewPanel_.data();
    }

    [[nodiscard]] bool isFinalizing() const noexcept
    {
        return recordingFinalizing_.load();
    }

    void requestDisconnect() { if (property("connected").toBool()) disconnectCamera(); }

    [[nodiscard]] std::string timingId() const { return sessionTag_; }

    [[nodiscard]] CameraTimingSeries timingSeries() const
    {
        std::scoped_lock lock(timingMutex_);
        return timingSeries_;
    }

    void setCapturePathResolver(
        MultiCameraWorkspace::CapturePathResolver resolver)
    {
        if (!isRecording()) capturePathResolver_ = std::move(resolver);
    }

    void setMainCameraFieldProvider(
        MultiCameraWorkspace::MainCameraFieldProvider provider)
    {
        mainCameraFieldProvider_ = std::move(provider);
        updateLinkedCameraOverlay();
    }

    void configureRecording(const QString& outputDirectory, int formatIndex)
    {
        if (isRecording()) return;
        outputDirectory_->setText(outputDirectory);
        recordingFormat_->setCurrentIndex(std::clamp(formatIndex, 0, 2));
    }

    bool startRecording(const QString& runId, QString* error)
    {
        if (recordingFinalizing_.load()) {
            if (error) *error = tr("%1 正在写完上一段缓存，请稍候").arg(cameraName_);
            return false;
        }
        if (recording_.load()) return true;
        if (!driver_->isConnected() || !driver_->isStreaming()) {
            if (error) *error = tr("%1 未连接或未在预览").arg(cameraName_);
            return false;
        }
        try {
            const auto suffix = recordingFormat_->currentIndex() == 0 ? ".ser" :
                                recordingFormat_->currentIndex() == 1 ? ".fits" : ".avi";
            const auto rootDirectory = outputDirectory_->text().trimmed();
            const auto now = QDateTime::currentDateTime();
            activePath_ = capturePathResolver_
                ? capturePathResolver_(
                      rootDirectory, cameraName_, QString::fromStdString(sessionTag_),
                      recordingFormat_->currentIndex(), now)
                : QDir(rootDirectory).filePath(
                      QStringLiteral("%1-%2%3")
                          .arg(runId, QString::fromStdString(sessionTag_),
                               QString::fromLatin1(suffix)));
            if (activePath_.trimmed().isEmpty()) {
                throw std::runtime_error("附加相机拍摄路径为空");
            }
            QDir directory = QFileInfo(activePath_).absoluteDir();
            if (!directory.exists() && !directory.mkpath(QStringLiteral("."))) {
                throw std::runtime_error("无法创建附加相机拍摄子文件夹");
            }
            const auto nativePath = std::filesystem::path(activePath_.toStdWString());
            if (std::filesystem::exists(nativePath) ||
                (recordingFormat_->currentIndex() == 1 &&
                 std::filesystem::exists(
                     nativePath.parent_path() /
                     (nativePath.stem().wstring() + L"_000001.fits")))) {
                throw std::runtime_error("附加相机拍摄文件已存在，已拒绝覆盖");
            }
            const auto settings = driver_->settings();
            if (recordingFormat_->currentIndex() == 0) {
                serWriter_ = std::make_unique<SerWriter>();
                const auto utc = std::chrono::system_clock::now();
                serWriter_->open(nativePath,
                    serFormatFor(settings, driver_->capabilities().bayerPattern),
                    {"", cameraName_.toStdString(), "", toSerTimestamp(utc), toSerTimestamp(utc)});
            } else if (recordingFormat_->currentIndex() == 1) {
                fitsWriter_ = std::make_unique<FitsSequenceWriter>();
                fitsWriter_->open(nativePath, settings.roi.width, settings.roi.height,
                                  settings.pixelFormat, {"", cameraName_.toStdString(), ""});
            } else {
                aviWriter_ = std::make_unique<AviWriter>();
                aviWriter_->open(nativePath, settings.roi.width, settings.roi.height,
                                 settings.pixelFormat, settings.requestedFramesPerSecond);
            }
            auto channel = std::make_shared<FrameChannel>(
                sessionTag_ + ".recorder", 256, OverflowPolicy::DropNewest);
            {
                std::scoped_lock lock(recordingMutex_);
                recordingChannel_ = channel;
            }
            {
                std::scoped_lock lock(timingMutex_);
                timingSeries_ = {};
                timingSeries_.startedUtc = std::chrono::system_clock::now();
            }
            recordedFrames_.store(0);
            recorderDroppedFrames_.store(0);
            lastRuntimeReceived_ = received_.load();
            lastRuntimeRecorded_ = 0;
            measuredRecordingFramesPerSecond_ = 0.0;
            runtimeStatisticsTimer_.restart();
            recorderError_.clear();
            recording_.store(true);
            recorderWorkerRunning_.store(true);
            cameraControlPanel_->setEditingEnabled(false);
            cameraControlPanel_->setImageEditingEnabled(false);
            recorderThread_ = std::jthread([this, channel](std::stop_token stopToken) {
                try {
                    while (true) {
                        auto frame = channel->waitPopFor(std::chrono::milliseconds(100));
                        if (!frame) {
                            if (channel->statistics().closed || stopToken.stop_requested()) break;
                            continue;
                        }
                        const auto bytes = std::span<const std::byte>(
                            frame->data->data(), frame->data->size());
                        if (serWriter_) {
                            serWriter_->appendFrame(bytes,
                                toSerTimestamp(frame->descriptor.utcReceivedAt));
                        } else if (fitsWriter_) {
                            fitsWriter_->appendFrame(bytes, frame->descriptor.utcReceivedAt);
                        } else if (aviWriter_) {
                            aviWriter_->appendFrame(bytes);
                        }
                        {
                            std::scoped_lock lock(timingMutex_);
                            if (timingSeries_.frameTimes.size() < 100'000) {
                                timingSeries_.frameTimes.push_back(frame->descriptor.utcReceivedAt);
                            }
                        }
                        ++recordedFrames_;
                    }
                } catch (const std::exception& caught) {
                    std::scoped_lock lock(recordingMutex_);
                    recorderError_ = QString::fromUtf8(caught.what());
                }
                try {
                    if (serWriter_) serWriter_->close();
                    if (fitsWriter_) fitsWriter_->close();
                    if (aviWriter_) aviWriter_->close();
                } catch (const std::exception& caught) {
                    std::scoped_lock lock(recordingMutex_);
                    if (recorderError_.isEmpty()) {
                        recorderError_ = QString::fromUtf8(caught.what());
                    }
                }
                recorderWorkerRunning_.store(false);
            });
            recordButton_->setText(tr("停止拍摄"));
            recordingFormat_->setEnabled(false);
            outputDirectory_->setEnabled(false);
            Logger::instance().write(LogLevel::Info, sessionTag_,
                                     "recording started file=" + nativePath.string());
            if (stateChangedHandler_) stateChangedHandler_();
            return true;
        } catch (const std::exception& caught) {
            recorderWorkerRunning_.store(false);
            serWriter_.reset();
            fitsWriter_.reset();
            aviWriter_.reset();
            recording_.store(false);
            cameraControlPanel_->setEditingEnabled(driver_->isConnected());
            cameraControlPanel_->setImageEditingEnabled(driver_->isConnected());
            if (error) *error = QString::fromUtf8(caught.what());
            return false;
        }
    }

    void stopRecording()
    {
        if (recordingFinalizing_.load()) return;
        std::shared_ptr<FrameChannel> channel;
        {
            std::scoped_lock lock(recordingMutex_);
            channel = recordingChannel_;
        }
        if (!recorderThread_.joinable() && !serWriter_ && !fitsWriter_ && !aviWriter_) {
            return;
        }
        recording_.store(false);
        recordingFinalizing_.store(true);
        if (stateChangedHandler_) stateChangedHandler_();
        if (channel) channel->close();
        if (recorderThread_.joinable()) {
            recorderThread_.request_stop();
        }
        const auto remaining = channel ? channel->statistics().depth : std::size_t{};
        recordButton_->setText(tr("正在写完 %1 帧…").arg(remaining));
        recordButton_->setEnabled(false);
        connectionButton_->setEnabled(false);
        status_->setText(tr("正在完成拍摄 · 缓冲区剩余 %1 帧 · 界面可继续操作")
                             .arg(remaining));
        QTimer::singleShot(0, this, [this] { pollRecordingFinalization(); });
    }

private:
    void pollRecordingFinalization()
    {
        if (!recordingFinalizing_.load()) return;
        if (recorderWorkerRunning_.load()) {
            std::shared_ptr<FrameChannel> channel;
            {
                std::scoped_lock lock(recordingMutex_);
                channel = recordingChannel_;
            }
            const auto remaining = channel ? channel->statistics().depth : std::size_t{};
            recordButton_->setText(tr("正在写完 %1 帧…").arg(remaining));
            status_->setText(tr("正在完成拍摄 · 缓冲区剩余 %1 帧 · 界面可继续操作")
                                 .arg(remaining));
            QTimer::singleShot(25, this, [this] { pollRecordingFinalization(); });
            return;
        }
        if (recorderThread_.joinable()) recorderThread_.join();
        serWriter_.reset();
        fitsWriter_.reset();
        aviWriter_.reset();
        {
            std::scoped_lock lock(recordingMutex_);
            recordingChannel_.reset();
        }
        recordingFinalizing_.store(false);
        recordButton_->setText(tr("开始拍摄"));
        recordButton_->setEnabled(true);
        recordingFormat_->setEnabled(true);
        outputDirectory_->setEnabled(true);
        connectionButton_->setEnabled(true);
        cameraControlPanel_->setEditingEnabled(driver_->isConnected());
        cameraControlPanel_->setImageEditingEnabled(driver_->isConnected());
        Logger::instance().write(
            recorderError_.isEmpty() ? LogLevel::Info : LogLevel::Error,
            sessionTag_,
            std::format("recording stopped frames={}{}", recordedFrames_.load(),
                        recorderError_.isEmpty() ? std::string{} :
                            " error=" + recorderError_.toStdString()));
        if (disconnectAfterRecordingFinalized_) {
            disconnectAfterRecordingFinalized_ = false;
            disconnectCameraNow();
        } else {
            status_->setText(recorderError_.isEmpty()
                                 ? tr("拍摄已完成 · 缓冲区已清空，文件已安全关闭")
                                 : tr("拍摄结束但文件写入失败：%1").arg(recorderError_));
            status_->setStyleSheet(recorderError_.isEmpty()
                                       ? QString{}
                                       : QStringLiteral("color:#ff6b6b;"));
        }
        if (stateChangedHandler_) stateChangedHandler_();
    }

    void shutdownRecordingBlocking() noexcept
    {
        recording_.store(false);
        std::shared_ptr<FrameChannel> channel;
        {
            std::scoped_lock lock(recordingMutex_);
            channel = recordingChannel_;
        }
        if (channel) channel->close();
        if (recorderThread_.joinable()) {
            recorderThread_.request_stop();
            recorderThread_.join();
        }
        recorderWorkerRunning_.store(false);
        recordingFinalizing_.store(false);
        serWriter_.reset();
        fitsWriter_.reset();
        aviWriter_.reset();
        {
            std::scoped_lock lock(recordingMutex_);
            recordingChannel_.reset();
        }
    }

    void connectCamera()
    {
        try {
            Logger::instance().write(
                LogLevel::Info, sessionTag_, "connect requested model=" + cameraName_.toStdString());
            driver_->connect(cameraId_);
            static_cast<void>(driver_->capabilities());
            if (const auto historical = loadCameraSettings(
                    rememberedConnectionKey_)) {
                try {
                    const auto accepted = driver_->applySettings(*historical);
                    saveCameraSettings(rememberedConnectionKey_, accepted);
                    Logger::instance().write(
                        LogLevel::Info, sessionTag_,
                        "restored historical settings " + settingsSummary(accepted));
                } catch (const std::exception& error) {
                    Logger::instance().write(
                        LogLevel::Warning, sessionTag_,
                        std::string("historical settings rejected: ") + error.what());
                }
            }
            cameraControlPanel_->setCamera(driver_.get(), cameraName_);
            cameraControlPanel_->setEditingEnabled(true);
            cameraControlPanel_->setImageEditingEnabled(true);
            {
                std::scoped_lock lock(frameMutex_);
                latestFrame_.reset();
                latestFrameSize_ = {};
            }
            received_.store(0);
            presented_.store(0);
            runtimeStatisticsTimer_.restart();
            lastRuntimeReceived_ = 0;
            lastRuntimeRecorded_ = 0;
            measuredFramesPerSecond_ = 0.0;
            measuredRecordingFramesPerSecond_ = 0.0;
            firstFrameWait_.restart();
            startStreaming();
            connectionButton_->setText(tr("断开"));
            setProperty("connected", true);
            previewPanel_->setProperty("connected", true);
            applyButton_->setEnabled(true);
            status_->setText(tr("已连接 · 正在等待首帧…"));
            status_->setStyleSheet({});
            Logger::instance().write(
                LogLevel::Info, sessionTag_, "connected " + settingsSummary(driver_->settings()));
            if (rememberOnFirstSuccess_) {
                rememberMultiCameraConnection(rememberedConnectionKey_);
                rememberOnFirstSuccess_ = false;
            }
            if (stateChangedHandler_) stateChangedHandler_();
        } catch (const std::exception& error) {
            driver_->disconnect();
            setProperty("connected", false);
            status_->setText(tr("连接失败：%1").arg(QString::fromUtf8(error.what())));
            status_->setStyleSheet(QStringLiteral("color:#ff6b6b;"));
            Logger::instance().write(LogLevel::Error, sessionTag_, error.what());
            if (stateChangedHandler_) stateChangedHandler_();
        }
    }

    void disconnectCamera() noexcept
    {
        if (isRecording()) {
            disconnectAfterRecordingFinalized_ = true;
            stopRecording();
            return;
        }
        disconnectCameraNow();
    }

    void disconnectCameraNow() noexcept
    {
        previewTimer_->stop();
        if (cameraControlPanel_) cameraControlPanel_->clearCamera();
        const bool wasConnected = driver_->isConnected();
        const bool wasStreaming = driver_->isStreaming();
        if (wasStreaming) driver_->stopStreaming();
        if (wasConnected) driver_->disconnect();
        if (wasConnected) {
            Logger::instance().write(
                LogLevel::Info, sessionTag_,
                std::format("disconnected received={} presented={}",
                            received_.load(), presented_.load()));
        }
        connectionButton_->setText(tr("连接"));
        setProperty("connected", false);
        if (previewPanel_) previewPanel_->setProperty("connected", false);
        applyButton_->setEnabled(false);
        status_->setText(tr("未连接"));
        status_->setStyleSheet({});
        {
            std::scoped_lock lock(frameMutex_);
            latestFrame_.reset();
            latestPresentedFrame_.reset();
            latestFrameSize_ = {};
        }
        auxiliaryPlateSolution_.reset();
        if (preview_) {
            preview_->clearFrame();
            preview_->setCelestialOverlay({});
        }
        if (stateChangedHandler_) stateChangedHandler_();
    }

    void startStreaming()
    {
        driver_->startStreaming([this](Frame frame) {
            std::shared_ptr<FrameChannel> recordingChannel;
            if (recording_.load()) {
                std::scoped_lock lock(recordingMutex_);
                recordingChannel = recordingChannel_;
            }
            if (recordingChannel && !recordingChannel->publish(frame)) {
                ++recorderDroppedFrames_;
            }
            {
                std::scoped_lock lock(frameMutex_);
                latestFrameSize_ = QSize(
                    static_cast<int>(frame.descriptor.width),
                    static_cast<int>(frame.descriptor.height));
                latestFrame_ = std::move(frame);
            }
            ++received_;
        });
        previewTimer_->start();
    }

    CameraSettings applySettings(const CameraSettings& requested)
    {
        try {
            driver_->stopStreaming();
            Logger::instance().write(
                LogLevel::Info, sessionTag_, "settings requested " + settingsSummary(requested));
            const auto accepted = driver_->applySettings(requested);
            saveCameraSettings(rememberedConnectionKey_, accepted);
            Logger::instance().write(
                LogLevel::Info, sessionTag_, "settings accepted " + settingsSummary(accepted));
            startStreaming();
            status_->setStyleSheet({});
            return accepted;
        } catch (const std::exception& error) {
            status_->setText(tr("设置失败：%1").arg(QString::fromUtf8(error.what())));
            status_->setStyleSheet(QStringLiteral("color:#ff6b6b;"));
            Logger::instance().write(LogLevel::Error, sessionTag_, error.what());
            if (driver_->isConnected() && !driver_->isStreaming()) {
                try {
                    startStreaming();
                } catch (...) {
                }
            }
            throw;
        }
    }

    void presentLatestFrame()
    {
        std::optional<Frame> frame;
        {
            std::scoped_lock lock(frameMutex_);
            frame.swap(latestFrame_);
        }
        if (frame) {
            {
                std::scoped_lock lock(frameMutex_);
                latestPresentedFrame_ = *frame;
            }
            if (preview_) preview_->setFrame(*frame);
            ++presented_;
        }
        updateLinkedCameraOverlay();
        const auto statistics = driver_->statistics();
        if (cameraControlPanel_) {
            CameraPanelRuntimeStatus panelStatus;
            if (!runtimeStatisticsTimer_.isValid()) runtimeStatisticsTimer_.start();
            const auto elapsedMilliseconds = runtimeStatisticsTimer_.elapsed();
            if (elapsedMilliseconds >= 750) {
                const auto received = received_.load();
                const auto recorded = recordedFrames_.load();
                measuredFramesPerSecond_ =
                    static_cast<double>(received - lastRuntimeReceived_) * 1000.0 /
                    elapsedMilliseconds;
                measuredRecordingFramesPerSecond_ =
                    static_cast<double>(recorded - lastRuntimeRecorded_) * 1000.0 /
                    elapsedMilliseconds;
                lastRuntimeReceived_ = received;
                lastRuntimeRecorded_ = recorded;
                runtimeStatisticsTimer_.restart();
            }
            if (!diskProbeTimer_.isValid() || diskProbeTimer_.elapsed() >= 2000) {
                const auto outputPathText = outputDirectory_->text().trimmed();
                if (!outputPathText.isEmpty()) {
                    requestDiskSpaceProbe(
                        diskSpaceProbe_,
                        std::filesystem::path(outputPathText.toStdWString()));
                }
                if (diskProbeTimer_.isValid()) diskProbeTimer_.restart();
                else diskProbeTimer_.start();
            }
            if (diskSpaceProbe_ && diskSpaceProbe_->valid.load()) {
                diskAvailableBytes_ = diskSpaceProbe_->availableBytes.load();
            }
            std::shared_ptr<FrameChannel> recordingChannel;
            {
                std::scoped_lock lock(recordingMutex_);
                recordingChannel = recordingChannel_;
            }
            if (recordingChannel) {
                const auto queue = recordingChannel->statistics();
                panelStatus.bufferCapacityFrames = queue.capacity;
                panelStatus.bufferAvailableFrames = queue.capacity > queue.depth
                    ? queue.capacity - queue.depth : 0;
            } else {
                try {
                    const auto settings = driver_->settings();
                    const auto frameBytes = static_cast<std::size_t>(settings.roi.width) *
                        settings.roi.height * bytesPerPixel(settings.pixelFormat);
                    panelStatus.bufferCapacityFrames = std::clamp<std::size_t>(
                        frameBytes == 0 ? 6 : driver_->frameBufferBudgetBytes() / frameBytes,
                        6, 65'536);
                    panelStatus.bufferAvailableFrames = panelStatus.bufferCapacityFrames;
                } catch (const std::exception&) {
                }
            }
            panelStatus.diskAvailableBytes = diskAvailableBytes_;
            panelStatus.cameraFramesPerSecond = measuredFramesPerSecond_;
            panelStatus.recordingFramesPerSecond = measuredRecordingFramesPerSecond_;
            panelStatus.recordedFrames = recordedFrames_.load();
            panelStatus.droppedFrames =
                statistics.framesDroppedByDriver + statistics.framesDroppedBySdk;
            panelStatus.connected = driver_->isConnected();
            panelStatus.recording = isRecording();
            cameraControlPanel_->setRuntimeStatus(panelStatus);
        }
        if (recordingFinalizing_.load()) {
            std::shared_ptr<FrameChannel> channel;
            {
                std::scoped_lock lock(recordingMutex_);
                channel = recordingChannel_;
            }
            const auto remaining = channel ? channel->statistics().depth : std::size_t{};
            status_->setText(tr("正在完成拍摄 · 缓冲区剩余 %1 帧 · 界面可继续操作")
                                 .arg(remaining));
        } else {
            status_->setText(
                received_.load() == 0
                    ? (firstFrameWait_.isValid() && firstFrameWait_.elapsed() >= 6000
                           ? tr("未收到首帧 · 正在自动恢复取流…")
                           : tr("已连接 · 正在等待首帧…"))
                    : tr("预览中 · 接收 %1 · SDK/驱动丢帧 %2")
                          .arg(received_.load())
                          .arg(statistics.framesDroppedByDriver +
                               statistics.framesDroppedBySdk));
        }
        if (!statistics.lastError.empty()) {
            status_->setText(QString::fromStdString(statistics.lastError));
            status_->setStyleSheet(QStringLiteral("color:#ff6b6b;"));
        }
    }

    std::unique_ptr<ICameraDriver> driver_;
    std::string cameraId_;
    QString cameraName_;
    std::string sessionTag_;
    QString rememberedConnectionKey_;
    MultiCameraWorkspace::CapturePathResolver capturePathResolver_;
    MultiCameraWorkspace::MainCameraFieldProvider mainCameraFieldProvider_;
    std::function<void()> stateChangedHandler_;
    bool rememberOnFirstSuccess_{true};
    QPointer<QWidget> previewPanel_;
    QPointer<PreviewWidget> preview_;
    QPushButton* connectionButton_{};
    QPushButton* applyButton_{};
    QWidget* controlsContainer_{};
    QLabel* sourceBadge_{};
    QLabel* status_{};
    CameraControlPanel* cameraControlPanel_{};
    PlateSolvePanel* plateSolvePanel_{};
    QCheckBox* linkMainCameraField_{};
    QLineEdit* outputDirectory_{};
    QComboBox* recordingFormat_{};
    QPushButton* recordButton_{};
    QTimer* previewTimer_{};
    mutable std::mutex frameMutex_;
    std::optional<Frame> latestFrame_;
    std::optional<Frame> latestPresentedFrame_;
    QSize latestFrameSize_;
    std::atomic_uint64_t received_{0};
    std::atomic_uint64_t presented_{0};
    QElapsedTimer firstFrameWait_;
    QElapsedTimer runtimeStatisticsTimer_;
    std::uint64_t lastRuntimeReceived_{};
    std::uint64_t lastRuntimeRecorded_{};
    double measuredFramesPerSecond_{};
    double measuredRecordingFramesPerSecond_{};
    QElapsedTimer diskProbeTimer_;
    std::shared_ptr<BackgroundDiskSpaceProbe> diskSpaceProbe_{
        std::make_shared<BackgroundDiskSpaceProbe>()};
    std::uint64_t diskAvailableBytes_{};
    mutable std::mutex recordingMutex_;
    std::shared_ptr<FrameChannel> recordingChannel_;
    std::jthread recorderThread_;
    std::unique_ptr<SerWriter> serWriter_;
    std::unique_ptr<FitsSequenceWriter> fitsWriter_;
    std::unique_ptr<AviWriter> aviWriter_;
    std::atomic_bool recording_{false};
    std::atomic_bool recordingFinalizing_{false};
    std::atomic_bool recorderWorkerRunning_{false};
    bool disconnectAfterRecordingFinalized_{};
    std::atomic_uint64_t recordedFrames_{0};
    std::atomic_uint64_t recorderDroppedFrames_{0};
    QString activePath_;
    QString recorderError_;
    mutable std::mutex timingMutex_;
    CameraTimingSeries timingSeries_;
    std::optional<PlateSolveResult> auxiliaryPlateSolution_;

    void updateLinkedCameraOverlay()
    {
        if (!preview_) return;
        CelestialOverlayState overlay;
        if (!auxiliaryPlateSolution_ || !auxiliaryPlateSolution_->success) {
            preview_->setCelestialOverlay(overlay);
            return;
        }
        overlay.enabled = true;
        overlay.fieldSolutionValid = true;
        overlay.fieldSolution = *auxiliaryPlateSolution_;
        overlay.solution = *auxiliaryPlateSolution_;
        overlay.showTargetNavigator = false;
        overlay.showCatalogStars = false;
        overlay.showNames = false;
        overlay.showMagnitudes = false;
        overlay.showDeepSky = false;
        overlay.showCoordinateGrid = true;
        overlay.showSolarSystemGeometry = false;
        overlay.showSatellites = false;
        if (linkMainCameraField_ && linkMainCameraField_->isChecked() &&
            mainCameraFieldProvider_) {
            const auto main = mainCameraFieldProvider_();
            if (main && main->solution.success &&
                main->solution.pixelScaleArcseconds > 0.0 &&
                main->widthPixels > 0 && main->heightPixels > 0) {
                overlay.showLinkedCameraFootprint = true;
                overlay.linkedCameraName = main->cameraName;
                overlay.linkedCameraSolution = main->solution;
                overlay.linkedCameraWidthPixels = main->widthPixels;
                overlay.linkedCameraHeightPixels = main->heightPixels;
            }
        }
        preview_->setCelestialOverlay(overlay);
    }
};

} // namespace

MultiCameraWorkspace::MultiCameraWorkspace(QWidget* parent)
    : QWidget(parent)
{
    auto* layout = new QVBoxLayout(this);
    auto* toolbar = new QHBoxLayout;
    selector_ = new QComboBox(this);
    auto* refreshButton = new QPushButton(tr("刷新设备"), this);
    auto* addButton = new QPushButton(tr("添加相机"), this);
    auto* simulatorButton = new QPushButton(tr("添加模拟相机副本"), this);
    auto* playbackButton = new QPushButton(tr("添加录像回放相机…"), this);
    playbackButton->setObjectName(QStringLiteral("addPlaybackCamera"));
    auto* tileButton = new QPushButton(tr("平铺预览"), this);
    auto* cascadeButton = new QPushButton(tr("层叠"), this);
    syncRecordButton_ = new QPushButton(tr("同步开始拍摄"), this);
    summary_ = new QLabel(this);
    toolbar->addWidget(selector_, 1);
    toolbar->addWidget(refreshButton);
    toolbar->addWidget(addButton);
    toolbar->addWidget(simulatorButton);
    toolbar->addWidget(playbackButton);
    toolbar->addWidget(tileButton);
    toolbar->addWidget(cascadeButton);
    toolbar->addWidget(syncRecordButton_);
    toolbar->addWidget(summary_);
    layout->addLayout(toolbar);

    area_ = new QMdiArea(this);
    area_->setViewMode(QMdiArea::SubWindowView);
    area_->setOption(QMdiArea::DontMaximizeSubWindowOnActivation);
    layout->addWidget(area_, 1);

    connect(refreshButton, &QPushButton::clicked, this, [this] { refreshDevices(); });
    connect(addButton, &QPushButton::clicked, this, [this] { addSelectedCamera(); });
    connect(simulatorButton, &QPushButton::clicked, this, [this] { addSimulatorCopy(); });
    connect(playbackButton, &QPushButton::clicked, this, [this] { choosePlaybackFile(); });
    connect(tileButton, &QPushButton::clicked, area_, &QMdiArea::tileSubWindows);
    connect(cascadeButton, &QPushButton::clicked, area_, &QMdiArea::cascadeSubWindows);
    connect(syncRecordButton_, &QPushButton::clicked,
            this, [this] { toggleSynchronizedRecording(); });
    connect(area_, &QMdiArea::subWindowActivated, this, [this](QMdiSubWindow*) { updateSummary(); });

    refreshDevices();
}

void MultiCameraWorkspace::setCapturePathResolver(CapturePathResolver resolver)
{
    capturePathResolver_ = std::move(resolver);
    for (auto* window : area_->subWindowList()) {
        if (auto* pane = dynamic_cast<CameraPane*>(window->widget())) {
            pane->setCapturePathResolver(capturePathResolver_);
        }
    }
    for (const auto& guarded : consolePanels_) {
        if (auto* pane = dynamic_cast<CameraPane*>(guarded.data())) {
            pane->setCapturePathResolver(capturePathResolver_);
        }
    }
}

void MultiCameraWorkspace::setMainCameraFieldProvider(
    MainCameraFieldProvider provider)
{
    mainCameraFieldProvider_ = std::move(provider);
    for (auto* window : area_->subWindowList()) {
        if (auto* pane = dynamic_cast<CameraPane*>(window->widget())) {
            pane->setMainCameraFieldProvider(mainCameraFieldProvider_);
        }
    }
    for (const auto& guarded : consolePanels_) {
        if (auto* pane = dynamic_cast<CameraPane*>(guarded.data())) {
            pane->setMainCameraFieldProvider(mainCameraFieldProvider_);
        }
    }
}

void MultiCameraWorkspace::setCameraStateChangedHandler(
    std::function<void()> handler)
{
    cameraStateChangedHandler_ = std::move(handler);
}

void MultiCameraWorkspace::refreshDevices()
{
    devices_.clear();
    selector_->clear();
    const auto append = [this](const QString& driverName, const ICameraDriver& driver) {
        try {
            for (const auto& descriptor : driver.enumerate()) {
                devices_.push_back({driverName, descriptor.id,
                                    QString::fromStdString(descriptor.displayName)});
                selector_->addItem(
                    QStringLiteral("%1 · %2").arg(driverName, devices_.back().name),
                    static_cast<int>(devices_.size() - 1));
            }
        } catch (const std::exception& error) {
            Logger::instance().write(LogLevel::Error, "multicamera.discovery", error.what());
        }
    };
    SimulatorCameraDriver simulator;
    append(QStringLiteral("Simulator"), simulator);
#ifdef PLANETCAPTURE_WITH_ZWO
    const auto arguments = QCoreApplication::arguments();
    const bool softwareOnly = qEnvironmentVariableIsSet("PLANETCAPTURE_SOFTWARE_ONLY") ||
        std::ranges::any_of(arguments, [](const QString& argument) {
            return argument.startsWith(QStringLiteral("--")) &&
                   argument.contains(QStringLiteral("smoke"), Qt::CaseInsensitive);
        });
    if (!softwareOnly) {
        ZwoCameraDriver zwo;
        append(QStringLiteral("ZWO ASI"), zwo);
    }
#endif
#ifdef PLANETCAPTURE_WITH_QHY
    if (!softwareOnly) {
        QhyCameraDriver qhy;
        append(QStringLiteral("QHYCCD"), qhy);
    }
#endif
#ifdef PLANETCAPTURE_WITH_TOUPTEK
    if (!softwareOnly) {
        TouptekCameraDriver touptek;
        append(QStringLiteral("ToupTek"), touptek);
    }
#endif
    updateSummary();
}

void MultiCameraWorkspace::addSelectedCamera()
{
    const auto index = selector_->currentData().toInt();
    if (index >= 0 && index < static_cast<int>(devices_.size())) {
        addCamera(devices_.at(static_cast<std::size_t>(index)), false);
    }
}

void MultiCameraWorkspace::addSimulatorCopy()
{
    const auto found = std::find_if(devices_.begin(), devices_.end(), [](const DeviceEntry& entry) {
        return entry.driver == QStringLiteral("Simulator");
    });
    if (found != devices_.end()) {
        addCamera(*found, true);
    }
}

void MultiCameraWorkspace::addSimulatorCopies(int count)
{
    for (int index = 0; index < std::max(0, count); ++index) {
        addSimulatorCopy();
    }
}

void MultiCameraWorkspace::choosePlaybackFile()
{
    const auto path = QFileDialog::getOpenFileName(
        this, tr("添加录像回放相机"),
        QStandardPaths::writableLocation(QStandardPaths::MoviesLocation),
        tr("天文录像 (*.ser *.avi);;SER 录像 (*.ser);;无压缩 AVI (*.avi)"));
    if (path.isEmpty()) return;
    QString error;
    if (!addPlaybackFile(path, &error)) {
        QMessageBox::warning(this, tr("无法添加录像回放相机"), error);
    }
}

bool MultiCameraWorkspace::addPlaybackFile(const QString& path, QString* error,
                                           bool rememberOnFirstSuccess)
{
    try {
        auto driver = std::make_unique<SimulatorCameraDriver>();
        driver->loadPlaybackFile(std::filesystem::path(
            QDir::toNativeSeparators(path).toStdWString()));
        driver->setPlaybackLoop(true);
        const auto info = driver->playbackInfo();
        if (!info) {
            throw std::runtime_error("录像头信息为空");
        }
        const auto cameraName = tr("回放 · %1 · %2×%3")
            .arg(QFileInfo(path).fileName()).arg(info->width).arg(info->height);
        const auto sessionTag = std::format("camera.playback.{}", nextSessionNumber_++);
        const QString connectionKey =
            QStringLiteral("Playback|") + QFileInfo(path).absoluteFilePath();
        auto* pane = new CameraPane(
            std::move(driver), "simulator-0", cameraName, sessionTag,
            connectionKey, capturePathResolver_, mainCameraFieldProvider_,
            cameraStateChangedHandler_,
            nullptr, true,
            rememberOnFirstSuccess);
        auto* subWindow = area_->addSubWindow(pane);
        subWindow->setAttribute(Qt::WA_DeleteOnClose);
        subWindow->setWindowTitle(
            QStringLiteral("%1 · %2").arg(QString::fromStdString(sessionTag), cameraName));
        subWindow->setProperty(
            "deviceKey", connectionKey);
        subWindow->setProperty("baseDeviceKey", connectionKey);
        subWindow->resize(620, 600);
        subWindow->show();
        connect(subWindow, &QObject::destroyed, this, [this] {
            QTimer::singleShot(0, this, [this] { updateSummary(); });
        });
        area_->tileSubWindows();
        updateSummary();
        return true;
    } catch (const std::exception& exception) {
        if (error) *error = QString::fromUtf8(exception.what());
        return false;
    }
}

void MultiCameraWorkspace::addCamera(const DeviceEntry& entry, bool allowDuplicate,
                                     bool rememberOnFirstSuccess)
{
    const QString key = entry.driver + QStringLiteral("|") + QString::fromStdString(entry.id);
    if (!allowDuplicate) {
        for (auto* subWindow : area_->subWindowList()) {
            if (subWindow->property("deviceKey").toString() == key) {
                area_->setActiveSubWindow(subWindow);
                return;
            }
        }
    }

    std::unique_ptr<ICameraDriver> driver;
    if (entry.driver == QStringLiteral("Simulator")) {
        driver = std::make_unique<SimulatorCameraDriver>();
    }
#ifdef PLANETCAPTURE_WITH_ZWO
    else if (entry.driver == QStringLiteral("ZWO ASI")) {
        driver = std::make_unique<ZwoCameraDriver>();
    }
#endif
#ifdef PLANETCAPTURE_WITH_QHY
    else if (entry.driver == QStringLiteral("QHYCCD")) {
        driver = std::make_unique<QhyCameraDriver>();
    }
#endif
#ifdef PLANETCAPTURE_WITH_TOUPTEK
    else if (entry.driver == QStringLiteral("ToupTek")) {
        driver = std::make_unique<TouptekCameraDriver>();
    }
#endif
    if (!driver) {
        return;
    }

    const auto sessionTag = std::format("camera.session.{}", nextSessionNumber_++);
    const auto savedKeys = QSettings{}.value(
        QString::fromLatin1(kRememberedMultiCameraKey)).toStringList();
    const bool shouldRemember = rememberOnFirstSuccess &&
        (allowDuplicate || !savedKeys.contains(key));
    auto* pane = new CameraPane(
        std::move(driver), entry.id, entry.name, sessionTag, key,
        capturePathResolver_, mainCameraFieldProvider_, cameraStateChangedHandler_,
        nullptr, true,
        shouldRemember);
    auto* subWindow = area_->addSubWindow(pane);
    subWindow->setAttribute(Qt::WA_DeleteOnClose);
    subWindow->setWindowTitle(
        QStringLiteral("%1 · %2").arg(QString::fromStdString(sessionTag), entry.name));
    subWindow->setProperty("deviceKey", allowDuplicate
                                            ? key + QString::number(nextSessionNumber_)
                                            : key);
    subWindow->setProperty("baseDeviceKey", key);
    subWindow->resize(520, 520);
    subWindow->show();
    connect(subWindow, &QObject::destroyed, this, [this] {
        QTimer::singleShot(0, this, [this] { updateSummary(); });
    });
    area_->tileSubWindows();
    updateSummary();
}

int MultiCameraWorkspace::rememberedCameraCount() const
{
    return rememberedCameraKeys().size();
}

QStringList MultiCameraWorkspace::rememberedCameraKeys() const
{
    const auto stored = QSettings{}.value(
        QString::fromLatin1(kRememberedMultiCameraKey)).toStringList();
    QStringList result;
    QSet<QString> physicalKeys;
    for (const auto& key : stored) {
        if (key.isEmpty()) continue;
        const bool repeatable = key.startsWith(QStringLiteral("Simulator|")) ||
            key.startsWith(QStringLiteral("Playback|"));
        if (!repeatable && physicalKeys.contains(key)) continue;
        if (!repeatable) physicalKeys.insert(key);
        result.push_back(key);
    }
    return result;
}

void MultiCameraWorkspace::setRememberedCameraKeys(const QStringList& keys)
{
    QStringList normalized;
    QSet<QString> physicalKeys;
    for (const auto& key : keys) {
        if (key.isEmpty()) continue;
        const bool repeatable = key.startsWith(QStringLiteral("Simulator|")) ||
            key.startsWith(QStringLiteral("Playback|"));
        if (!repeatable && physicalKeys.contains(key)) continue;
        if (!repeatable) physicalKeys.insert(key);
        normalized.push_back(key);
    }
    QSettings{}.setValue(QString::fromLatin1(kRememberedMultiCameraKey), normalized);
}

int MultiCameraWorkspace::cameraIndexForConnectionKey(const QString& key) const
{
    for (std::size_t index = 0; index < devices_.size(); ++index) {
        const auto& entry = devices_[index];
        const auto candidate = entry.driver + QStringLiteral("|") +
            QString::fromStdString(entry.id);
        if (candidate == key) return static_cast<int>(index);
    }
    return -1;
}

int MultiCameraWorkspace::connectRememberedCameras()
{
    const auto remembered = QSettings{}.value(
        QString::fromLatin1(kRememberedMultiCameraKey)).toStringList();
    if (remembered.isEmpty()) return 0;

    QHash<QString, int> desiredCounts;
    for (const auto& key : remembered) ++desiredCounts[key];
    QHash<QString, QList<QMdiSubWindow*>> existing;
    for (auto* window : area_->subWindowList()) {
        existing[window->property("baseDeviceKey").toString()].push_back(window);
    }

    int requested = 0;
    for (auto it = desiredCounts.cbegin(); it != desiredCounts.cend(); ++it) {
        auto current = existing.value(it.key());
        for (auto* window : current) {
            auto* pane = window ? window->widget() : nullptr;
            auto* connection = pane ? pane->findChild<QPushButton*>(
                QStringLiteral("cameraInstanceConnection")) : nullptr;
            const auto connected = pane ? pane->property("connected").toBool() : false;
            if (connection && !connected) {
                connection->click();
                ++requested;
            }
        }
        for (int missing = current.size(); missing < it.value(); ++missing) {
            const auto separator = it.key().indexOf(QLatin1Char('|'));
            const auto driverName = separator >= 0 ? it.key().left(separator) : QString{};
            const auto deviceId = separator >= 0 ? it.key().mid(separator + 1) : QString{};
            if (driverName == QStringLiteral("Playback")) {
                QString error;
                if (QFileInfo::exists(deviceId) &&
                    addPlaybackFile(deviceId, &error, false)) {
                    ++requested;
                }
                continue;
            }
            const auto found = std::find_if(
                devices_.cbegin(), devices_.cend(),
                [&driverName, &deviceId](const DeviceEntry& entry) {
                    return entry.driver == driverName &&
                           QString::fromStdString(entry.id) == deviceId;
                });
            if (found != devices_.cend()) {
                addCamera(*found, missing > 0, false);
                ++requested;
            }
        }
    }
    return requested;
}

QJsonArray MultiCameraWorkspace::diagnostics() const
{
    QJsonArray result;
    for (auto* window : area_->subWindowList()) {
        if (const auto* pane = dynamic_cast<const CameraPane*>(window->widget())) {
            result.append(pane->diagnostics());
        }
    }
    for (const auto& guarded : consolePanels_) {
        if (const auto* pane = dynamic_cast<const CameraPane*>(guarded.data())) {
            result.append(pane->diagnostics());
        }
    }
    return result;
}

int MultiCameraWorkspace::sessionCount() const noexcept
{
    return area_ ? area_->subWindowList().size() : 0;
}

QStringList MultiCameraWorkspace::availableCameraLabels() const
{
    QStringList labels;
    labels.reserve(static_cast<qsizetype>(devices_.size()));
    for (const auto& device : devices_) {
        labels.push_back(QStringLiteral("%1 · %2").arg(device.driver, device.name));
    }
    return labels;
}

QStringList MultiCameraWorkspace::connectedCameraLabels() const
{
    QStringList labels;
    for (const auto& guarded : consolePanels_) {
        const auto* pane = guarded.data();
        if (!pane || !pane->property("connected").toBool()) continue;
        const auto label = pane->property("cameraDisplayName").toString();
        if (!label.isEmpty()) labels.push_back(label);
    }
    return labels;
}

void MultiCameraWorkspace::disconnectCameras()
{
    for (auto* sub : area_->subWindowList()) {
        if (auto* pane = dynamic_cast<CameraPane*>(sub->widget())) pane->requestDisconnect();
    }
    for (const auto& panel : consolePanels_) {
        if (auto* pane = dynamic_cast<CameraPane*>(panel.data())) pane->requestDisconnect();
    }
}

QWidget* MultiCameraWorkspace::previewPanelFor(QWidget* consolePanel) const
{
    const auto* pane = dynamic_cast<const CameraPane*>(consolePanel);
    return pane ? pane->previewPanel() : nullptr;
}

bool MultiCameraWorkspace::consoleCameraBusy(QWidget* consolePanel) const
{
    const auto* pane = dynamic_cast<const CameraPane*>(consolePanel);
    return pane && pane->isRecording();
}

bool MultiCameraWorkspace::prepareConsoleCameraRemoval(QWidget* consolePanel, QString* error)
{
    const auto found = std::find_if(consolePanels_.begin(), consolePanels_.end(),
        [consolePanel](const auto& item) { return item.data() == consolePanel; });
    auto* pane = found == consolePanels_.end() ? nullptr : dynamic_cast<CameraPane*>(consolePanel);
    if (!pane) { if (error) *error = tr("未找到该附加相机实例。"); return false; }
    if (!pane->prepareRemoval(error)) return false;
    const auto key = consolePanel->property("cameraDeviceKey").toString();
    auto keys = rememberedCameraKeys();
    if (key.startsWith("Simulator|") || key.startsWith("Playback|")) keys.removeOne(key);
    else keys.removeAll(key);
    setRememberedCameraKeys(keys);
    consolePanels_.erase(found);
    if (cameraStateChangedHandler_) cameraStateChangedHandler_();
    return true;
}

QWidget* MultiCameraWorkspace::createConsoleCameraPanel(
    int deviceIndex, QWidget* parent, QString* displayName, QString* deviceKey,
    bool rememberOnFirstSuccess)
{
    if (deviceIndex < 0 || deviceIndex >= static_cast<int>(devices_.size())) return nullptr;
    const auto& entry = devices_.at(static_cast<std::size_t>(deviceIndex));
    std::unique_ptr<ICameraDriver> driver;
    if (entry.driver == QStringLiteral("Simulator")) {
        driver = std::make_unique<SimulatorCameraDriver>();
    }
#ifdef PLANETCAPTURE_WITH_ZWO
    else if (entry.driver == QStringLiteral("ZWO ASI")) {
        driver = std::make_unique<ZwoCameraDriver>();
    }
#endif
#ifdef PLANETCAPTURE_WITH_QHY
    else if (entry.driver == QStringLiteral("QHYCCD")) {
        driver = std::make_unique<QhyCameraDriver>();
    }
#endif
#ifdef PLANETCAPTURE_WITH_TOUPTEK
    else if (entry.driver == QStringLiteral("ToupTek")) {
        driver = std::make_unique<TouptekCameraDriver>();
    }
#endif
    if (!driver) return nullptr;

    const auto key = entry.driver + QStringLiteral("|") + QString::fromStdString(entry.id);
    const auto sessionTag = std::format("camera.console.{}", nextSessionNumber_++);
    auto* pane = new CameraPane(
        std::move(driver), entry.id, entry.name, sessionTag, key,
        capturePathResolver_, mainCameraFieldProvider_, cameraStateChangedHandler_,
        parent, false,
        rememberOnFirstSuccess);
    consolePanels_.push_back(QPointer<QWidget>(pane));
    pane->setProperty("cameraDeviceKey", key);
    pane->setProperty("cameraDriver", entry.driver);
    pane->setProperty("cameraDisplayName",
                      QStringLiteral("%1 · %2").arg(entry.driver, entry.name));
    if (displayName) *displayName = QStringLiteral("%1 · %2").arg(entry.driver, entry.name);
    if (deviceKey) *deviceKey = key;
    return pane;
}

void MultiCameraWorkspace::refreshDeviceList()
{
    refreshDevices();
}

void MultiCameraWorkspace::updateSummary()
{
    summary_->setText(tr("已打开 %1 台%2")
        .arg(sessionCount())
        .arg(synchronizedRecording_ ? tr("，同步拍摄中") : QString{}));
}

void MultiCameraWorkspace::toggleSynchronizedRecording()
{
    if (!synchronizedRecording_) {
        QString error;
        if (!startSynchronizedRecording({}, -1, &error)) {
            QMessageBox::warning(this, tr("同步拍摄失败"), error);
        }
    } else {
        const auto report = stopSynchronizedRecording();
        QMessageBox::information(
            this, tr("同步拍摄正在安全收尾"),
            tr("相机 %1 台已停止接收新帧，现有缓存正在后台写完。界面不会等待或卡住，缓存清空前不能开始下一段。\n\n当前已写入并对比 %2 帧\n启动偏差：%3 ms\n最大帧偏差：%4 ms\n平均帧偏差：%5 ms")
                .arg(report.value(QStringLiteral("cameraCount")).toInt())
                .arg(report.value(QStringLiteral("comparedFrames")).toInt())
                .arg(report.value(QStringLiteral("maximumStartSkewMilliseconds")).toDouble(), 0, 'f', 3)
                .arg(report.value(QStringLiteral("maximumFrameSkewMilliseconds")).toDouble(), 0, 'f', 3)
                .arg(report.value(QStringLiteral("meanFrameSkewMilliseconds")).toDouble(), 0, 'f', 3));
    }
    updateSummary();
}

bool MultiCameraWorkspace::startSynchronizedRecording(
    const QString& outputDirectory, int formatIndex, QString* error)
{
    std::vector<CameraPane*> panes;
    for (auto* window : area_->subWindowList()) {
        if (auto* pane = dynamic_cast<CameraPane*>(window->widget());
            pane && pane->property("connected").toBool()) {
            panes.push_back(pane);
        }
    }
    for (const auto& guarded : consolePanels_) {
        if (auto* pane = dynamic_cast<CameraPane*>(guarded.data());
            pane && pane->property("connected").toBool()) {
            panes.push_back(pane);
        }
    }
    if (panes.empty()) {
        if (error) *error = tr("请先添加并连接至少一台附加相机。");
        return false;
    }
    if (synchronizedRecording_) return true;

    synchronizedRunId_ = QDateTime::currentDateTimeUtc().toString("yyyyMMdd-HHmmss-zzz");
    std::vector<CameraPane*> started;
    for (auto* pane : panes) {
        if (!outputDirectory.isEmpty() && formatIndex >= 0)
            pane->configureRecording(outputDirectory, formatIndex);
        QString paneError;
        if (!pane->startRecording(synchronizedRunId_, &paneError)) {
            for (auto* active : started) {
                active->stopRecording();
                active->setProperty("synchronizedRunId", {});
            }
            if (error) *error = paneError;
            return false;
        }
        pane->setProperty("synchronizedRunId", synchronizedRunId_);
        started.push_back(pane);
    }
    synchronizedRecording_ = true;
    syncRecordButton_->setText(tr("同步停止拍摄"));
    updateSummary();
    return true;
}

QJsonObject MultiCameraWorkspace::stopSynchronizedRecording()
{
    std::map<std::string, CameraTimingSeries> timings;
    QJsonArray sessions;
    for (auto* window : area_->subWindowList()) {
        if (auto* pane = dynamic_cast<CameraPane*>(window->widget());
            pane && pane->property("synchronizedRunId").toString() == synchronizedRunId_) {
            pane->stopRecording();
            timings.emplace(pane->timingId(), pane->timingSeries());
            sessions.append(pane->diagnostics());
        }
    }
    for (const auto& guarded : consolePanels_) {
        if (auto* pane = dynamic_cast<CameraPane*>(guarded.data());
            pane && pane->property("synchronizedRunId").toString() == synchronizedRunId_) {
            pane->stopRecording();
            timings.emplace(pane->timingId(), pane->timingSeries());
            sessions.append(pane->diagnostics());
        }
    }
    const auto summary = analyzeMultiCameraTiming(timings, std::chrono::milliseconds(50));
    synchronizedRecording_ = false;
    syncRecordButton_->setText(tr("同步开始拍摄"));
    updateSummary();
    const auto milliseconds = [](std::chrono::nanoseconds value) {
        return std::chrono::duration<double, std::milli>(value).count();
    };
    return {
        {QStringLiteral("runId"), synchronizedRunId_},
        {QStringLiteral("cameraCount"), static_cast<int>(summary.cameraCount)},
        {QStringLiteral("comparedFrames"), static_cast<double>(summary.comparedFrames)},
        {QStringLiteral("maximumStartSkewMilliseconds"), milliseconds(summary.maximumStartSkew)},
        {QStringLiteral("maximumFrameSkewMilliseconds"), milliseconds(summary.maximumFrameSkew)},
        {QStringLiteral("meanFrameSkewMilliseconds"), milliseconds(summary.meanFrameSkew)},
        {QStringLiteral("within50Milliseconds"), summary.withinTolerance},
        {QStringLiteral("finalizing"), recordingsFinalizing()},
        {QStringLiteral("sessions"), sessions},
    };
}

bool MultiCameraWorkspace::recordingsFinalizing() const
{
    for (auto* window : area_->subWindowList()) {
        if (const auto* pane = dynamic_cast<const CameraPane*>(window->widget());
            pane && pane->isFinalizing()) {
            return true;
        }
    }
    for (const auto& guarded : consolePanels_) {
        if (const auto* pane = dynamic_cast<const CameraPane*>(guarded.data());
            pane && pane->isFinalizing()) {
            return true;
        }
    }
    return false;
}

QJsonArray MultiCameraWorkspace::automationActions() const
{
    QJsonArray result;
    QHash<QString,int> occurrences;
    for(const auto& widget:consolePanels_) {
        const auto* pane=dynamic_cast<CameraPane*>(widget.data());if(!pane)continue;
        const auto key=widget->property("cameraDeviceKey").toString();
        const auto identity=key+"#"+QString::number(++occurrences[key]);
        const auto prefix="additional-camera/"+QString::fromLatin1(QCryptographicHash::hash(identity.toUtf8(),QCryptographicHash::Sha256).toHex().left(20))+"/";
        for(const auto& command:QStringList{"connect","disconnect","capture"}) {
            QJsonArray fields;
            if(command=="capture")fields.append(QJsonObject{{"name","seconds"},{"label",tr("拍摄时长（秒）")},{"type","number"},{"minimum",1},{"maximum",86400},{"decimals",0},{"value",60}});
            result.append(QJsonObject{{"id",prefix+command},{"label",widget->property("cameraDisplayName").toString()+" · "+
                (command=="connect"?tr("连接并预览"):command=="disconnect"?tr("断开"):tr("定时拍摄"))},{"fields",fields},{"available",true}});
        }
    }
    return result;
}
void MultiCameraWorkspace::runAutomationAction(const QString& action,const QJsonObject& parameters,
    std::function<void(bool,const QString&)> completion)
{
    QHash<QString,int> occurrences;
    for(const auto& widget:consolePanels_) {
        auto* pane=dynamic_cast<CameraPane*>(widget.data());if(!pane)continue;
        const auto key=widget->property("cameraDeviceKey").toString();
        const auto identity=key+"#"+QString::number(++occurrences[key]);
        const auto prefix="additional-camera/"+QString::fromLatin1(QCryptographicHash::hash(identity.toUtf8(),QCryptographicHash::Sha256).toHex().left(20))+"/";
        if(!action.startsWith(prefix))continue;
        const auto command=action.mid(prefix.size());
        if(pane->isRecording()){completion(false,tr("附加相机正在拍摄或写完缓存"));return;}
        if(command=="connect"||command=="disconnect") {
            const bool desired=command=="connect";
            if(pane->property("connected").toBool()!=desired) {
                auto* button=pane->findChild<QPushButton*>("cameraInstanceConnection");
                if(!button||!button->isEnabled()){completion(false,tr("附加相机连接按钮不可用"));return;}
                button->click();
            }
            const bool ok=pane->property("connected").toBool()==desired;completion(ok,ok?tr("连接状态已更新"):tr("附加相机连接失败"));return;
        }
        if(command!="capture"){completion(false,tr("未知附加相机动作"));return;}
        const double seconds=parameters.value("seconds").toDouble(-1);
        if(!std::isfinite(seconds)||seconds<1||seconds>86400||std::floor(seconds)!=seconds){completion(false,tr("附加相机拍摄秒数无效"));return;}
        QString error;if(!pane->startRecording(QUuid::createUuid().toString(QUuid::WithoutBraces),&error)){completion(false,error);return;}
        const QPointer<QWidget> guarded(pane);auto ended=std::make_shared<bool>(false);
        QTimer::singleShot(static_cast<int>(seconds*1000),this,[guarded,ended]{*ended=true;if(auto* p=dynamic_cast<CameraPane*>(guarded.data()))p->stopRecording();});
        auto* timer=new QTimer(this);timer->setInterval(200);auto waited=std::make_shared<int>(0);
        connect(timer,&QTimer::timeout,this,[timer,guarded,ended,completion,waited,seconds]{
            *waited+=200;auto* p=dynamic_cast<CameraPane*>(guarded.data());
            if(!p){timer->deleteLater();completion(false,QStringLiteral("附加相机窗口已关闭"));return;}
            if(p->isRecording()&&*waited<seconds*1000+900'000)return;
            timer->deleteLater();const auto status=p->diagnostics();const auto error=status.value("recordingError").toString();
            const bool ok=*ended&&!p->isRecording()&&error.isEmpty()&&status.value("recordedFrames").toDouble()>0;
            completion(ok,ok?QStringLiteral("附加相机拍摄完成，缓存已写完"):error.isEmpty()?QStringLiteral("附加相机拍摄提前结束、无有效帧或保存超时"):error);
        });timer->start();return;
    }
    completion(false,tr("附加相机不存在，请重新读取动作列表"));
}
} // namespace planetcapture::ui
