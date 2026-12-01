#pragma once

#include <QWidget>

class QCamera;
class QComboBox;
class QLabel;
class QMediaCaptureSession;
class QMediaDevices;
class QPushButton;
class QVideoWidget;
class QVBoxLayout;

namespace planetcapture::ui {

class UsbCameraPanel final : public QWidget {
public:
    explicit UsbCameraPanel(QWidget* parent = nullptr);
    ~UsbCameraPanel() override;

private:
    void refreshDevices();
    void togglePreview();
    void stopPreview();
    void setStatus(const QString& text, bool error = false);

    QMediaDevices* mediaDevices_{};
    QMediaCaptureSession* captureSession_{};
    QCamera* camera_{};
    QComboBox* deviceSelector_{};
    QComboBox* displayModeSelector_{};
    QPushButton* previewButton_{};
    QLabel* statusLabel_{};
    QVBoxLayout* rootLayout_{};
    QWidget* videoSurface_{};
    QVideoWidget* videoWidget_{};
};

} // namespace planetcapture::ui
