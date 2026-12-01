#include "network_camera_panel.hpp"

#include "planetcapture/core/logging.hpp"

#include <QAudioOutput>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMediaPlayer>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QStyle>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>
#include <QVBoxLayout>
#include <QVideoWidget>

#include <format>

namespace planetcapture::ui {
namespace {

bool softwareOnlyMode()
{
    return qEnvironmentVariableIsSet("PLANETCAPTURE_SOFTWARE_ONLY") ||
           QCoreApplication::arguments().contains(QStringLiteral("--workspace-smoke"));
}

bool ezvizSucceeded(const QJsonObject& root)
{
    const auto code = root.value(QStringLiteral("code"));
    return code.toString() == QStringLiteral("200") || code.toInt() == 200;
}

QString ezvizMessage(const QJsonObject& root)
{
    auto message = root.value(QStringLiteral("msg")).toString();
    if (message.isEmpty()) message = root.value(QStringLiteral("message")).toString();
    if (message.isEmpty()) message = QObject::tr("萤石云接口返回失败");
    return message;
}

bool isSensitiveStreamQueryKey(const QString& key)
{
    const auto normalized = key.trimmed().toLower();
    return normalized == QStringLiteral("accesstoken") ||
           normalized == QStringLiteral("access_token") ||
           normalized == QStringLiteral("token") ||
           normalized == QStringLiteral("auth") ||
           normalized == QStringLiteral("authorization") ||
           normalized == QStringLiteral("signature") ||
           normalized == QStringLiteral("sig") ||
           normalized == QStringLiteral("secret") ||
           normalized == QStringLiteral("apikey") ||
           normalized == QStringLiteral("api_key") ||
           normalized == QStringLiteral("key");
}

void removeSensitiveStreamQueryItems(QUrl& url)
{
    QUrlQuery source(url);
    QUrlQuery sanitized;
    for (const auto& [key, value] : source.queryItems(QUrl::FullyDecoded)) {
        if (!isSensitiveStreamQueryKey(key)) sanitized.addQueryItem(key, value);
    }
    url.setQuery(sanitized);
}

} // namespace

NetworkCameraPanel::NetworkCameraPanel(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("networkCameraPanel"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 8, 8, 8);
    layout->setSpacing(6);

    auto* hint = new QLabel(
        tr("可预览 RTSP/HLS/HTTP-FLV 等网络流；萤石云模式可获取直播地址并控制支持云台的通道。"),
        this);
    hint->setObjectName(QStringLiteral("mutedLabel"));
    hint->setWordWrap(true);
    layout->addWidget(hint);

    auto* connectionGroup = new QGroupBox(tr("连接"), this);
    connectionGroup->setObjectName(QStringLiteral("networkCameraConnection"));
    auto* connectionForm = new QFormLayout(connectionGroup);
    sourceMode_ = new QComboBox(connectionGroup);
    sourceMode_->setObjectName(QStringLiteral("networkCameraSourceMode"));
    sourceMode_->addItem(tr("通用网络流"), QStringLiteral("generic"));
    sourceMode_->addItem(tr("萤石云"), QStringLiteral("ezviz"));
    streamUrl_ = new QLineEdit(connectionGroup);
    streamUrl_->setObjectName(QStringLiteral("networkCameraStreamUrl"));
    streamUrl_->setPlaceholderText(
        tr("rtsp://地址/路径，或 HLS / HTTP-FLV 直播地址"));
    streamUsername_ = new QLineEdit(connectionGroup);
    streamUsername_->setObjectName(QStringLiteral("networkCameraUsername"));
    streamPassword_ = new QLineEdit(connectionGroup);
    streamPassword_->setObjectName(QStringLiteral("networkCameraPassword"));
    streamPassword_->setEchoMode(QLineEdit::Password);
    connectionForm->addRow(tr("来源"), sourceMode_);
    connectionForm->addRow(tr("视频地址"), streamUrl_);
    connectionForm->addRow(tr("用户名"), streamUsername_);
    connectionForm->addRow(tr("密码"), streamPassword_);
    layout->addWidget(connectionGroup);

    cloudFields_ = new QWidget(this);
    cloudFields_->setObjectName(QStringLiteral("ezvizCloudFields"));
    auto* cloudForm = new QFormLayout(cloudFields_);
    cloudForm->setContentsMargins(0, 0, 0, 0);
    accessToken_ = new QLineEdit(cloudFields_);
    accessToken_->setObjectName(QStringLiteral("ezvizAccessToken"));
    accessToken_->setEchoMode(QLineEdit::Password);
    deviceSerial_ = new QLineEdit(cloudFields_);
    deviceSerial_->setObjectName(QStringLiteral("ezvizDeviceSerial"));
    channelNumber_ = new QSpinBox(cloudFields_);
    channelNumber_->setObjectName(QStringLiteral("ezvizChannelNumber"));
    channelNumber_->setRange(1, 256);
    streamProtocol_ = new QComboBox(cloudFields_);
    streamProtocol_->setObjectName(QStringLiteral("ezvizStreamProtocol"));
    streamProtocol_->addItem(tr("HLS"), 2);
    streamProtocol_->addItem(tr("HTTP-FLV"), 4);
    fetchAddressButton_ = new QPushButton(tr("获取直播地址"), cloudFields_);
    fetchAddressButton_->setObjectName(QStringLiteral("ezvizFetchAddressButton"));
    rememberSecrets_ = new QCheckBox(
        tr("在本机设置文件中记住令牌与密码"), cloudFields_);
    rememberSecrets_->setObjectName(QStringLiteral("networkCameraRememberSecrets"));
    rememberSecrets_->setToolTip(
        tr("关闭时仍会保存设备号、通道、地址等窗口参数，但不会保存密码或访问令牌。"));
    cloudForm->addRow(tr("访问令牌"), accessToken_);
    cloudForm->addRow(tr("设备序列号"), deviceSerial_);
    cloudForm->addRow(tr("通道"), channelNumber_);
    cloudForm->addRow(tr("直播协议"), streamProtocol_);
    cloudForm->addRow(fetchAddressButton_);
    cloudForm->addRow(rememberSecrets_);
    layout->addWidget(cloudFields_);

    auto* previewControls = new QHBoxLayout;
    previewButton_ = new QPushButton(tr("开始预览"), this);
    previewButton_->setObjectName(QStringLiteral("networkCameraPreviewButton"));
    previewControls->addWidget(previewButton_);
    previewControls->addStretch();
    layout->addLayout(previewControls);

    statusLabel_ = new QLabel(tr("尚未连接网络摄像头"), this);
    statusLabel_->setObjectName(QStringLiteral("networkCameraStatus"));
    statusLabel_->setWordWrap(true);
    layout->addWidget(statusLabel_);

    videoWidget_ = new QVideoWidget(this);
    videoWidget_->setObjectName(QStringLiteral("networkCameraVideo"));
    videoWidget_->setMinimumSize(320, 180);
    videoWidget_->setAspectRatioMode(Qt::KeepAspectRatio);
    layout->addWidget(videoWidget_, 1);

    auto* ptzGroup = new QGroupBox(tr("云台方向"), this);
    ptzGroup->setObjectName(QStringLiteral("ezvizPtzControls"));
    auto* ptzLayout = new QGridLayout(ptzGroup);
    ptzSpeed_ = new QSpinBox(ptzGroup);
    ptzSpeed_->setObjectName(QStringLiteral("ezvizPtzSpeed"));
    ptzSpeed_->setRange(0, 2);
    ptzSpeed_->setToolTip(tr("萤石云开放接口速度档：0 慢、1 中、2 快"));
    ptzLayout->addWidget(new QLabel(tr("速度"), ptzGroup), 0, 0);
    ptzLayout->addWidget(ptzSpeed_, 0, 1, 1, 2);
    const auto addDirection = [this, ptzGroup, ptzLayout](
                                  const QString& text, int row, int column,
                                  int direction) {
        auto* button = new QPushButton(text, ptzGroup);
        button->setObjectName(
            QStringLiteral("ezvizPtzDirection%1").arg(direction));
        button->setAutoRepeat(false);
        ptzLayout->addWidget(button, row, column);
        connect(button, &QPushButton::pressed, this,
                [this, direction] { startPtz(direction); });
        connect(button, &QPushButton::released, this,
                [this, direction] { stopPtz(direction); });
    };
    addDirection(QStringLiteral("↖"), 1, 0, 4);
    addDirection(QStringLiteral("↑"), 1, 1, 0);
    addDirection(QStringLiteral("↗"), 1, 2, 6);
    addDirection(QStringLiteral("←"), 2, 0, 2);
    auto* stopButton = new QPushButton(QStringLiteral("■"), ptzGroup);
    stopButton->setObjectName(QStringLiteral("ezvizPtzStop"));
    ptzLayout->addWidget(stopButton, 2, 1);
    addDirection(QStringLiteral("→"), 2, 2, 3);
    addDirection(QStringLiteral("↙"), 3, 0, 5);
    addDirection(QStringLiteral("↓"), 3, 1, 1);
    addDirection(QStringLiteral("↘"), 3, 2, 7);
    connect(stopButton, &QPushButton::clicked, this, [this] { stopPtz(); });
    layout->addWidget(ptzGroup);

    player_ = new QMediaPlayer(this);
    audioOutput_ = new QAudioOutput(this);
    audioOutput_->setMuted(true);
    player_->setAudioOutput(audioOutput_);
    player_->setVideoOutput(videoWidget_);
    network_ = new QNetworkAccessManager(this);
    ptzWatchdog_ = new QTimer(this);
    ptzWatchdog_->setObjectName(QStringLiteral("ezvizPtzWatchdog"));
    ptzWatchdog_->setSingleShot(true);
    ptzWatchdog_->setInterval(5'000);
    connect(ptzWatchdog_, &QTimer::timeout, this, [this] {
        if (activePtzDirection_ >= 0) {
            setStatus(tr("云台连续移动已达到 5 秒安全上限，正在自动停止。"));
            stopPtz();
        }
    });
    connect(qApp, &QGuiApplication::applicationStateChanged, this,
            [this](Qt::ApplicationState state) {
                if (state != Qt::ApplicationActive && activePtzDirection_ >= 0)
                    stopPtz();
            });

    restoreSettings();
    refreshModeVisibility();
    connect(sourceMode_, &QComboBox::currentIndexChanged, this, [this] {
        refreshModeVisibility();
        saveSettings();
    });
    connect(previewButton_, &QPushButton::clicked, this,
            [this] { togglePreview(); });
    connect(fetchAddressButton_, &QPushButton::clicked, this,
            [this] { requestEzvizLiveAddress(); });
    connect(player_, &QMediaPlayer::playbackStateChanged, this,
            [this](QMediaPlayer::PlaybackState state) {
                if (state == QMediaPlayer::PlayingState) {
                    previewButton_->setText(tr("停止预览"));
                    setStatus(tr("网络摄像头正在预览"));
                } else if (state == QMediaPlayer::StoppedState) {
                    previewButton_->setText(tr("开始预览"));
                }
            });
    connect(player_, &QMediaPlayer::errorOccurred, this,
            [this](QMediaPlayer::Error, const QString& error) {
                setStatus(tr("网络视频错误：%1").arg(error), true);
            });
    const auto persist = [this] { saveSettings(); };
    connect(streamUrl_, &QLineEdit::editingFinished, this, persist);
    connect(streamUsername_, &QLineEdit::editingFinished, this, persist);
    connect(streamPassword_, &QLineEdit::editingFinished, this, persist);
    connect(accessToken_, &QLineEdit::editingFinished, this, persist);
    connect(deviceSerial_, &QLineEdit::editingFinished, this, persist);
    connect(channelNumber_, &QSpinBox::valueChanged, this, persist);
    connect(ptzSpeed_, &QSpinBox::valueChanged, this, persist);
    connect(streamProtocol_, &QComboBox::currentIndexChanged, this, persist);
    connect(rememberSecrets_, &QCheckBox::toggled, this, persist);
}

NetworkCameraPanel::~NetworkCameraPanel()
{
    stopPtz();
    stopPreview();
    saveSettings();
}

void NetworkCameraPanel::restoreSettings()
{
    QSettings settings;
    settings.beginGroup(QStringLiteral("networkCamera"));
    const auto source = settings.value(QStringLiteral("source"),
                                       QStringLiteral("generic")).toString();
    const int sourceIndex = sourceMode_->findData(source);
    sourceMode_->setCurrentIndex(sourceIndex >= 0 ? sourceIndex : 0);
    streamUrl_->setText(settings.value(QStringLiteral("url")).toString());
    streamUsername_->setText(settings.value(QStringLiteral("username")).toString());
    deviceSerial_->setText(settings.value(QStringLiteral("deviceSerial")).toString());
    channelNumber_->setValue(settings.value(QStringLiteral("channel"), 1).toInt());
    ptzSpeed_->setValue(settings.value(QStringLiteral("ptzSpeed"), 1).toInt());
    const int protocol = settings.value(QStringLiteral("protocol"), 2).toInt();
    const int protocolIndex = streamProtocol_->findData(protocol);
    streamProtocol_->setCurrentIndex(protocolIndex >= 0 ? protocolIndex : 0);
    rememberSecrets_->setChecked(
        settings.value(QStringLiteral("rememberSecrets"), false).toBool());
    if (rememberSecrets_->isChecked()) {
        streamPassword_->setText(settings.value(QStringLiteral("password")).toString());
        accessToken_->setText(settings.value(QStringLiteral("accessToken")).toString());
    }
    settings.endGroup();
}

void NetworkCameraPanel::saveSettings() const
{
    QSettings settings;
    settings.beginGroup(QStringLiteral("networkCamera"));
    auto persistedUrlText = streamUrl_->text().trimmed();
    auto persistedUsername = streamUsername_->text().trimmed();
    auto persistedPassword = streamPassword_->text();
    QUrl persistedUrl(persistedUrlText);
    if (persistedUrl.isValid() && !persistedUrl.scheme().isEmpty()) {
        if (persistedUsername.isEmpty())
            persistedUsername = persistedUrl.userName();
        if (persistedPassword.isEmpty())
            persistedPassword = persistedUrl.password();
        // Credentials embedded in an RTSP URL must follow the same opt-in rule
        // as the dedicated password field. Keep them out of the stored URL.
        persistedUrl.setUserName({});
        persistedUrl.setPassword({});
        // Signed HLS/RTSP addresses often carry the cloud credential in the
        // query string. Honor the same explicit opt-in policy for those forms.
        if (!rememberSecrets_->isChecked())
            removeSensitiveStreamQueryItems(persistedUrl);
        persistedUrlText = persistedUrl.toString(QUrl::FullyEncoded);
    }
    settings.setValue(QStringLiteral("source"), sourceMode_->currentData());
    settings.setValue(QStringLiteral("url"), persistedUrlText);
    settings.setValue(QStringLiteral("username"), persistedUsername);
    settings.setValue(QStringLiteral("deviceSerial"), deviceSerial_->text().trimmed());
    settings.setValue(QStringLiteral("channel"), channelNumber_->value());
    settings.setValue(QStringLiteral("ptzSpeed"), ptzSpeed_->value());
    settings.setValue(QStringLiteral("protocol"), streamProtocol_->currentData());
    settings.setValue(QStringLiteral("rememberSecrets"),
                      rememberSecrets_->isChecked());
    if (rememberSecrets_->isChecked()) {
        settings.setValue(QStringLiteral("password"), persistedPassword);
        settings.setValue(QStringLiteral("accessToken"), accessToken_->text());
    } else {
        settings.remove(QStringLiteral("password"));
        settings.remove(QStringLiteral("accessToken"));
    }
    settings.endGroup();
}

void NetworkCameraPanel::refreshModeVisibility()
{
    const bool cloud = sourceMode_->currentData().toString() ==
                       QStringLiteral("ezviz");
    cloudFields_->setVisible(cloud);
    if (auto* ptz = findChild<QGroupBox*>(QStringLiteral("ezvizPtzControls")))
        ptz->setVisible(cloud);
}

void NetworkCameraPanel::togglePreview()
{
    if (player_->playbackState() != QMediaPlayer::StoppedState) {
        stopPreview();
        return;
    }
    const auto rawUrl = streamUrl_->text().trimmed();
    QUrl url(rawUrl);
    if (rawUrl.isEmpty() || !url.isValid() || url.scheme().isEmpty()) {
        setStatus(tr("请先填写完整的网络视频地址"), true);
        return;
    }
    if (!streamUsername_->text().trimmed().isEmpty())
        url.setUserName(streamUsername_->text().trimmed());
    if (!streamPassword_->text().isEmpty()) url.setPassword(streamPassword_->text());
    saveSettings();
    player_->setSource(url);
    player_->play();
    setStatus(tr("正在打开网络视频流…"));
    Logger::instance().write(LogLevel::Info, "network.camera",
        std::format("action=preview-start scheme={}",
                    url.scheme().toStdString()));
}

void NetworkCameraPanel::stopPreview()
{
    if (!player_) return;
    player_->stop();
    player_->setSource({});
    if (previewButton_) previewButton_->setText(tr("开始预览"));
    if (statusLabel_) setStatus(tr("网络摄像头预览已停止"));
}

void NetworkCameraPanel::requestEzvizLiveAddress()
{
    if (softwareOnlyMode()) {
        setStatus(tr("软件模拟测试模式不会访问萤石云；界面与参数保存已就绪。"));
        return;
    }
    if (accessToken_->text().trimmed().isEmpty() ||
        deviceSerial_->text().trimmed().isEmpty()) {
        setStatus(tr("获取直播地址需要访问令牌和设备序列号"), true);
        return;
    }
    fetchAddressButton_->setEnabled(false);
    postEzviz(QStringLiteral("/api/lapp/v2/live/address/get"),
        {{QStringLiteral("accessToken"), accessToken_->text().trimmed()},
         {QStringLiteral("deviceSerial"), deviceSerial_->text().trimmed()},
         {QStringLiteral("channelNo"), QString::number(channelNumber_->value())},
         {QStringLiteral("protocol"), streamProtocol_->currentData().toString()},
         {QStringLiteral("quality"), QStringLiteral("2")}},
        RequestPurpose::LiveAddress);
    setStatus(tr("正在向萤石云请求直播地址…"));
}

void NetworkCameraPanel::startPtz(int direction)
{
    if (softwareOnlyMode()) {
        activePtzDirection_ = -1;
        if (ptzWatchdog_) ptzWatchdog_->stop();
        setStatus(tr("软件模拟测试模式已阻止云台命令。"));
        return;
    }
    if (accessToken_->text().trimmed().isEmpty() ||
        deviceSerial_->text().trimmed().isEmpty()) {
        setStatus(tr("云台控制需要访问令牌和设备序列号"), true);
        return;
    }
    if (activePtzDirection_ >= 0 && activePtzDirection_ != direction)
        stopPtz(activePtzDirection_);
    activePtzDirection_ = direction;
    if (ptzWatchdog_) ptzWatchdog_->start();
    postEzviz(QStringLiteral("/api/lapp/device/ptz/start"),
        {{QStringLiteral("accessToken"), accessToken_->text().trimmed()},
         {QStringLiteral("deviceSerial"), deviceSerial_->text().trimmed()},
         {QStringLiteral("channelNo"), QString::number(channelNumber_->value())},
         {QStringLiteral("direction"), QString::number(direction)},
         {QStringLiteral("speed"), QString::number(ptzSpeed_->value())}},
        RequestPurpose::PtzStart);
}

void NetworkCameraPanel::stopPtz(int direction)
{
    if (ptzWatchdog_) ptzWatchdog_->stop();
    if (softwareOnlyMode()) {
        activePtzDirection_ = -1;
        return;
    }
    if (direction < 0) direction = activePtzDirection_;
    if (direction < 0 || accessToken_->text().trimmed().isEmpty() ||
        deviceSerial_->text().trimmed().isEmpty()) return;
    postEzviz(QStringLiteral("/api/lapp/device/ptz/stop"),
        {{QStringLiteral("accessToken"), accessToken_->text().trimmed()},
         {QStringLiteral("deviceSerial"), deviceSerial_->text().trimmed()},
         {QStringLiteral("channelNo"), QString::number(channelNumber_->value())},
         {QStringLiteral("direction"), QString::number(direction)}},
        RequestPurpose::PtzStop);
    activePtzDirection_ = -1;
}

void NetworkCameraPanel::postEzviz(
    const QString& path, const QList<QPair<QString, QString>>& fields,
    RequestPurpose purpose)
{
    QUrlQuery form;
    for (const auto& field : fields) form.addQueryItem(field.first, field.second);
    QNetworkRequest request(QUrl(QStringLiteral("https://open.ys7.com") + path));
    request.setHeader(QNetworkRequest::ContentTypeHeader,
                      QStringLiteral("application/x-www-form-urlencoded"));
    request.setTransferTimeout(15'000);
    auto* reply = network_->post(
        request, form.query(QUrl::FullyEncoded).toUtf8());
    if (purpose == RequestPurpose::PtzStart ||
        purpose == RequestPurpose::PtzStop) {
        for (const auto& field : fields) {
            if (field.first == QStringLiteral("direction")) {
                reply->setProperty("ptzDirection", field.second.toInt());
                break;
            }
        }
    }
    connect(reply, &QNetworkReply::finished, this,
            [this, reply, purpose] { consumeEzvizReply(reply, purpose); });
}

void NetworkCameraPanel::consumeEzvizReply(QNetworkReply* reply,
                                            RequestPurpose purpose)
{
    const auto networkError = reply->error();
    const auto networkMessage = reply->errorString();
    const auto document = QJsonDocument::fromJson(reply->readAll());
    const int replyDirection = reply->property("ptzDirection").toInt();
    reply->deleteLater();
    if (purpose == RequestPurpose::LiveAddress) fetchAddressButton_->setEnabled(true);
    if (networkError != QNetworkReply::NoError) {
        setStatus(tr("萤石云网络请求失败：%1").arg(networkMessage), true);
        return;
    }
    const auto root = document.object();
    if (!ezvizSucceeded(root)) {
        setStatus(tr("萤石云返回失败：%1").arg(ezvizMessage(root)), true);
        return;
    }
    if (purpose == RequestPurpose::LiveAddress) {
        const auto responseData = root.value(QStringLiteral("data")).toObject();
        auto url = responseData.value(QStringLiteral("url")).toString();
        if (url.isEmpty())
            url = responseData.value(QStringLiteral("playUrl")).toString();
        if (url.isEmpty()) {
            setStatus(tr("萤石云已响应，但没有返回可播放地址"), true);
            return;
        }
        streamUrl_->setText(url);
        saveSettings();
        setStatus(tr("已取得直播地址，可以开始预览。"));
    } else if (purpose == RequestPurpose::PtzStart) {
        if (activePtzDirection_ == replyDirection) {
            setStatus(tr("云台正在移动；松开方向键即停止，连续 5 秒会自动停止。"));
        } else if (!accessToken_->text().trimmed().isEmpty() &&
                   !deviceSerial_->text().trimmed().isEmpty()) {
            // A release can race an in-flight start request. Sending another
            // stop only after that start has been acknowledged guarantees the
            // final cloud-side command is the safe one.
            postEzviz(QStringLiteral("/api/lapp/device/ptz/stop"),
                {{QStringLiteral("accessToken"), accessToken_->text().trimmed()},
                 {QStringLiteral("deviceSerial"), deviceSerial_->text().trimmed()},
                 {QStringLiteral("channelNo"), QString::number(channelNumber_->value())},
                 {QStringLiteral("direction"), QString::number(replyDirection)}},
                RequestPurpose::PtzStop);
            setStatus(tr("方向键已松开，正在确认云台停止。"));
        }
    } else if (activePtzDirection_ < 0 ||
               activePtzDirection_ == replyDirection) {
        setStatus(tr("云台已停止。"));
    }
}

void NetworkCameraPanel::setStatus(const QString& text, bool error)
{
    statusLabel_->setText(text);
    statusLabel_->setProperty("error", error);
    statusLabel_->style()->unpolish(statusLabel_);
    statusLabel_->style()->polish(statusLabel_);
}

} // namespace planetcapture::ui
