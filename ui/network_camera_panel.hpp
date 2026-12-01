#pragma once

#include <QWidget>

class QAudioOutput;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QMediaPlayer;
class QNetworkAccessManager;
class QNetworkReply;
class QPushButton;
class QSpinBox;
class QTimer;
class QVideoWidget;

namespace planetcapture::ui {

class NetworkCameraPanel final : public QWidget {
public:
    explicit NetworkCameraPanel(QWidget* parent = nullptr);
    ~NetworkCameraPanel() override;

private:
    enum class RequestPurpose { LiveAddress, PtzStart, PtzStop };

    void restoreSettings();
    void saveSettings() const;
    void refreshModeVisibility();
    void togglePreview();
    void stopPreview();
    void requestEzvizLiveAddress();
    void startPtz(int direction);
    void stopPtz(int direction = -1);
    void postEzviz(const QString& path,
                   const QList<QPair<QString, QString>>& fields,
                   RequestPurpose purpose);
    void consumeEzvizReply(QNetworkReply* reply, RequestPurpose purpose);
    void setStatus(const QString& text, bool error = false);

    QComboBox* sourceMode_{};
    QComboBox* streamProtocol_{};
    QLineEdit* streamUrl_{};
    QLineEdit* streamUsername_{};
    QLineEdit* streamPassword_{};
    QLineEdit* accessToken_{};
    QLineEdit* deviceSerial_{};
    QSpinBox* channelNumber_{};
    QSpinBox* ptzSpeed_{};
    QCheckBox* rememberSecrets_{};
    QPushButton* previewButton_{};
    QPushButton* fetchAddressButton_{};
    QLabel* statusLabel_{};
    QWidget* cloudFields_{};
    QVideoWidget* videoWidget_{};
    QMediaPlayer* player_{};
    QAudioOutput* audioOutput_{};
    QNetworkAccessManager* network_{};
    QTimer* ptzWatchdog_{};
    int activePtzDirection_{-1};
};

} // namespace planetcapture::ui
