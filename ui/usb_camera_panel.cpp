#include "usb_camera_panel.hpp"

#include "planetcapture/core/logging.hpp"

#include <QCamera>
#include <QCameraDevice>
#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMediaCaptureSession>
#include <QMediaDevices>
#include <QPushButton>
#include <QSettings>
#include <QSizePolicy>
#include <QStyle>
#include <QTimer>
#include <QVideoWidget>
#include <QVBoxLayout>

#include <format>
#include <algorithm>

namespace planetcapture::ui {

UsbCameraPanel::UsbCameraPanel(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("usbCameraPanel"));
    rootLayout_ = new QVBoxLayout(this);
    rootLayout_->setContentsMargins(8, 8, 8, 8);
    rootLayout_->setSpacing(8);

    auto* hint = new QLabel(
        tr("用于监视设备、导星镜或现场环境的普通 UVC/USB 摄像头；不会占用天文相机采集通道。"),
        this);
    hint->setObjectName(QStringLiteral("mutedLabel"));
    hint->setWordWrap(true);
    rootLayout_->addWidget(hint);

    auto* controls = new QHBoxLayout;
    deviceSelector_ = new QComboBox(this);
    deviceSelector_->setObjectName(QStringLiteral("usbCameraSelector"));
    displayModeSelector_ = new QComboBox(this);
    displayModeSelector_->setObjectName(QStringLiteral("usbCameraDisplayMode"));
    displayModeSelector_->addItem(tr("填满窗口（保持比例裁切）"),
                                  static_cast<int>(Qt::KeepAspectRatioByExpanding));
    displayModeSelector_->addItem(tr("完整画面（可能留黑边）"),
                                  static_cast<int>(Qt::KeepAspectRatio));
    displayModeSelector_->setCurrentIndex(std::clamp(
        QSettings{}.value(QStringLiteral("usbCamera/displayMode"), 0).toInt(),
        0, displayModeSelector_->count() - 1));
    displayModeSelector_->setToolTip(
        tr("“填满窗口”不会拉伸图像，会等比例裁切超出窗口的边缘；“完整画面”会显示全部内容。"));
    auto* refreshButton = new QPushButton(tr("刷新"), this);
    previewButton_ = new QPushButton(tr("开始预览"), this);
    previewButton_->setObjectName(QStringLiteral("usbCameraPreviewButton"));
    controls->addWidget(deviceSelector_, 1);
    controls->addWidget(displayModeSelector_);
    controls->addWidget(refreshButton);
    controls->addWidget(previewButton_);
    rootLayout_->addLayout(controls);

    statusLabel_ = new QLabel(tr("摄像头未扫描；点击刷新后选择设备"), this);
    statusLabel_->setObjectName(QStringLiteral("usbCameraStatus"));
    statusLabel_->setWordWrap(true);
    rootLayout_->addWidget(statusLabel_);

    auto* placeholder = new QLabel(tr("USB 摄像头画面将在这里显示"), this);
    placeholder->setAlignment(Qt::AlignCenter);
    placeholder->setObjectName(QStringLiteral("usbCameraVideo"));
    placeholder->setMinimumSize(240, 160);
    videoSurface_ = placeholder;
    rootLayout_->addWidget(videoSurface_, 1);
    previewButton_->setEnabled(false);

    connect(refreshButton, &QPushButton::clicked, this,
            [this] { refreshDevices(); });
    connect(previewButton_, &QPushButton::clicked, this,
            [this] { togglePreview(); });
    connect(displayModeSelector_, &QComboBox::currentIndexChanged, this,
            [this] {
                QSettings{}.setValue(QStringLiteral("usbCamera/displayMode"),
                                     displayModeSelector_->currentIndex());
                if (!videoWidget_) return;
                videoWidget_->setAspectRatioMode(static_cast<Qt::AspectRatioMode>(
                    displayModeSelector_->currentData().toInt()));
            });
    connect(deviceSelector_, &QComboBox::currentIndexChanged, this, [this] {
        if (deviceSelector_->currentIndex() >= 0) {
            QSettings{}.setValue(QStringLiteral("usbCamera/deviceId"),
                                 deviceSelector_->currentData().toByteArray());
        }
    });
    QTimer::singleShot(0, this, [this] { refreshDevices(); });
}

UsbCameraPanel::~UsbCameraPanel()
{
    stopPreview();
}

void UsbCameraPanel::refreshDevices()
{
    if (!mediaDevices_) {
        mediaDevices_ = new QMediaDevices(this);
        connect(mediaDevices_, &QMediaDevices::videoInputsChanged, this,
                [this] { refreshDevices(); });
    }
    auto selectedId = deviceSelector_->currentData().toByteArray();
    if (selectedId.isEmpty()) {
        selectedId = QSettings{}.value(
            QStringLiteral("usbCamera/deviceId")).toByteArray();
    }
    deviceSelector_->clear();
    for (const auto& device : QMediaDevices::videoInputs()) {
        deviceSelector_->addItem(device.description(), device.id());
    }
    const auto restored = deviceSelector_->findData(selectedId);
    if (restored >= 0) deviceSelector_->setCurrentIndex(restored);
    deviceSelector_->setEnabled(camera_ == nullptr && deviceSelector_->count() > 0);
    previewButton_->setEnabled(camera_ != nullptr || deviceSelector_->count() > 0);
    if (!camera_) {
        setStatus(deviceSelector_->count() > 0
                      ? tr("发现 %1 个 USB/系统摄像头；选择后点击开始预览")
                            .arg(deviceSelector_->count())
                      : tr("未发现可用的 USB/系统摄像头"));
    }
}

void UsbCameraPanel::togglePreview()
{
    if (camera_) {
        stopPreview();
        return;
    }
    const auto selectedId = deviceSelector_->currentData().toByteArray();
    const auto devices = QMediaDevices::videoInputs();
    const auto found = std::find_if(devices.cbegin(), devices.cend(),
                                    [&selectedId](const QCameraDevice& device) {
                                        return device.id() == selectedId;
                                    });
    if (found == devices.cend()) {
        setStatus(tr("所选摄像头已不可用，请刷新后重试"), true);
        return;
    }
    if (!captureSession_) {
        videoWidget_ = new QVideoWidget(this);
        videoWidget_->setObjectName(QStringLiteral("usbCameraVideo"));
        videoWidget_->setAspectRatioMode(static_cast<Qt::AspectRatioMode>(
            displayModeSelector_->currentData().toInt()));
        videoWidget_->setMinimumSize(240, 160);
        videoWidget_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        rootLayout_->replaceWidget(videoSurface_, videoWidget_);
        videoSurface_->deleteLater();
        videoSurface_ = videoWidget_;
        captureSession_ = new QMediaCaptureSession(this);
        captureSession_->setVideoOutput(videoWidget_);
    }
    camera_ = new QCamera(*found, this);
    captureSession_->setCamera(camera_);
    connect(camera_, &QCamera::errorOccurred, this,
            [this](QCamera::Error, const QString& error) {
                setStatus(tr("USB 摄像头错误：%1").arg(error), true);
            });
    connect(camera_, &QCamera::activeChanged, this, [this](bool active) {
        if (active) setStatus(tr("USB 摄像头正在预览"));
    });
    deviceSelector_->setEnabled(false);
    previewButton_->setText(tr("停止预览"));
    camera_->start();
    setStatus(tr("正在启动 USB 摄像头…"));
    Logger::instance().write(LogLevel::Info, "usb.camera",
        std::format("device={} action=start", found->description().toStdString()));
}

void UsbCameraPanel::stopPreview()
{
    if (!camera_) return;
    const auto description = camera_->cameraDevice().description();
    camera_->stop();
    if (captureSession_) captureSession_->setCamera(nullptr);
    camera_->deleteLater();
    camera_ = nullptr;
    deviceSelector_->setEnabled(deviceSelector_->count() > 0);
    previewButton_->setText(tr("开始预览"));
    previewButton_->setEnabled(deviceSelector_->count() > 0);
    setStatus(tr("USB 摄像头预览已停止"));
    Logger::instance().write(LogLevel::Info, "usb.camera",
        std::format("device={} action=stop", description.toStdString()));
}

void UsbCameraPanel::setStatus(const QString& text, bool error)
{
    statusLabel_->setText(text);
    statusLabel_->setProperty("error", error);
    statusLabel_->style()->unpolish(statusLabel_);
    statusLabel_->style()->polish(statusLabel_);
}

} // namespace planetcapture::ui
