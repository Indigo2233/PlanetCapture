#include "preview_stream_panel.hpp"
#include "preview_acme_client.hpp"
#include "preview_viewer_assets.hpp"
#include "collapsible_section.hpp"
#include "planetcapture/core/logging.hpp"
#include <QApplication>
#include <QBuffer>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDateTime>
#include <QFileDialog>
#include <QFutureWatcher>
#include <QGridLayout>
#include <QGroupBox>
#include <QHostAddress>
#include <QLabel>
#include <QLineEdit>
#include <QNetworkInterface>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QSaveFile>
#include <QSslServer>
#include <QSslSocket>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QVBoxLayout>
#include <QUrlQuery>
#include <QtConcurrentRun>
#include <algorithm>

namespace planetcapture::ui {
namespace {
constexpr qint64 SessionLifetime = 8 * 60 * 60 * 1000;
const QByteArray securityHeaders =
    // Fetch serializes a navigation form POST's Origin as null under
    // no-referrer. Keep same-origin form metadata for our CSRF check, while
    // still never sending referrers to other origins (WHATWG Fetch 3.2).
    "Cache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nReferrer-Policy: same-origin\r\n"
    "Content-Security-Policy: default-src 'none'; img-src 'self'; connect-src 'self'; script-src 'self'; style-src 'unsafe-inline'; form-action 'self'; frame-ancestors 'none'\r\n";
void reply(QTcpSocket* socket, const QByteArray& status, const QByteArray& body = {},
           const QByteArray& type = "text/plain; charset=utf-8", const QByteArray& extra = {}) {
    socket->setProperty("handled", true);
    socket->setProperty("responded", true);
    socket->write("HTTP/1.1 " + status + "\r\nContent-Type: " + type + "\r\n" + securityHeaders + extra +
        "Content-Length: " + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
    socket->disconnectFromHost();
}
QByteArray loginPage() {
    return QString::fromUtf8(R"HTML(<!doctype html><html><head><meta charset="utf-8"><meta name="viewport" content="width=device-width"><title>PlanetCapture 登录</title><style>body{background:#101820;color:#dce7ef;font:16px sans-serif;max-width:360px;margin:12vh auto;padding:20px}input,button{box-sizing:border-box;width:100%;padding:12px;margin-top:14px}p{color:#9baaba}</style></head><body><h2>PlanetCapture 预览</h2><p>请输入观测电脑设置的访问密码。只提供预览，不开放设备控制。</p><form method="post" action="/login"><input type="password" name="password" autocomplete="current-password" maxlength="256" required autofocus placeholder="访问密码"><button type="submit">登录查看</button></form></body></html>)HTML").toUtf8();
}
QByteArray loginWaitPage(const QString& message, int seconds) {
    return QString::fromUtf8(R"HTML(<!doctype html><html lang="zh-CN"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width"><meta http-equiv="refresh" content="%1;url=/"><title>PlanetCapture 登录</title><style>body{background:#101820;color:#dce7ef;font:16px sans-serif;max-width:420px;margin:12vh auto;padding:20px}a{color:#8dc8ff}</style></head><body><h2>PlanetCapture 预览</h2><p>%2</p><p>%1 秒后自动返回登录页；不会重新提交上一次的密码。</p><p><a href="/">返回登录首页</a></p></body></html>)HTML")
        .arg(seconds).arg(message.toHtmlEscaped()).toUtf8();
}
struct LayerSetting { const char* key; const char* label; };
constexpr LayerSetting layerSettings[] = {
    {"frameInfo", "帧信息 / 时间 / WCS 数据"}, {"reticle", "预览中心线 / 同心圆"},
    {"bodyOutline", "日月行星圆面轮廓"}, {"coordinateGrid", "经纬度 / WCS 网格"},
    {"axisCompass", "自转轴 / 北向罗盘"}, {"scaleBar", "角距离比例尺"},
    {"lunarFeatures", "月面地貌标点 / 标签 / 选择轮廓"}, {"planetDetails", "月相 / 行星表面 / 光环"},
    {"catalogStars", "星表恒星标点与标签"}, {"deepSky", "深空天体标点与标签"},
    {"satellites", "行星卫星标点与标签"}, {"solarActiveRegions", "太阳活动区"},
    {"solarFlares", "太阳耀斑"}, {"solarBrightRegion", "日面实时最亮区 / GOES 强度"},
    {"solarProminences", "日珥"}, {"solarEruptions", "日珥爆发"},
    {"guiding", "导星搜索区 / 特征点"}, {"tuning", "调谐中心 / 亮度重心"},
    {"analysisAids", "SNR / 对焦峰值 / 饱和 / 等亮度 / 瞬变"}, {"measurementTools", "测量 / ROI / ADC / 光谱选区"},
    {"referenceImages", "日月参考图 / 其他波段 / 对比图"}, {"targetNavigator", "视场外目标导航器"},
    {"linkedCameraFootprint", "主相机光轴 / 联动视场"}, {"calibrationMatches", "参考匹配点 / 校准连线"}
};
static_assert(std::size(layerSettings) == static_cast<std::size_t>(PreviewExportLayer::Count));
constexpr quint32 AllLayers = (quint32{1} << std::size(layerSettings)) - 1;
quint32 layerMask(const PreviewExportOptions& options) {
    quint32 result = 0;
    for (std::size_t index = 0; index < options.layers.size(); ++index)
        if (options.includeOverlays && options.layers[index]) result |= quint32{1} << index;
    return result;
}
bool requestedLayers(const QByteArray& target, quint32* mask) {
    const QUrlQuery query(QUrl::fromEncoded(target));
    const auto values = query.allQueryItemValues("layers", QUrl::FullyDecoded);
    *mask = AllLayers;
    if (values.isEmpty()) return true;
    if (values.size() != 1 || values.front().isEmpty() || values.front().size() > 6) return false;
    for (const auto ch : values.front())
        if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F'))) return false;
    bool okay = false;
    *mask = values.front().toUInt(&okay, 16);
    return okay && *mask <= AllLayers;
}
constexpr QSize VisitorSizes[] = {{}, {640,480}, {1280,720}, {1920,1080}, {2560,1440}, {3840,2160}};
constexpr const char* VisitorResolutionNames[] = {"source", "640", "1280", "1920", "2560", "3840"};
struct VisitorSettings { quint32 layers{AllLayers}; int resolution{}, text{100}, stroke{100}; DisplayTone tone; };
bool requestedVisitorSettings(const QByteArray& target, VisitorSettings* settings) {
    if (!requestedLayers(target, &settings->layers)) return false;
    const QUrlQuery query(QUrl::fromEncoded(target));
    const auto sizes = query.allQueryItemValues("res", QUrl::FullyDecoded);
    if (!sizes.isEmpty()) {
        if (sizes.size() != 1) return false;
        bool found = false;
        for (std::size_t index = 0; index < std::size(VisitorResolutionNames); ++index)
            if (sizes.front() == QLatin1String(VisitorResolutionNames[index])) { settings->resolution = static_cast<int>(index); found = true; break; }
        if (!found) return false;
    }
    const auto scale = [&query](const QString& name, int maximum, int* result) {
        const auto values = query.allQueryItemValues(name, QUrl::FullyDecoded);
        if (values.isEmpty()) return true;
        if (values.size() != 1 || values.front().isEmpty() || values.front().size() > 3) return false;
        for (const auto ch : values.front()) if (ch < '0' || ch > '9') return false;
        bool okay = false; const int value = values.front().toInt(&okay);
        if (!okay || value < 50 || value > maximum || value % 25 != 0) return false;
        *result = value; return true;
    };
    const auto toneValues = query.allQueryItemValues("tone", QUrl::FullyDecoded);
    if (!toneValues.isEmpty()) {
        if (toneValues.size()!=1 || toneValues[0].isEmpty() || toneValues[0].size()>4000) return false;
        for (const auto ch : toneValues[0]) if (!ch.isLetterOrNumber() && ch!='_' && ch!='-') return false;
        const auto json=QJsonDocument::fromJson(QByteArray::fromBase64(toneValues[0].toLatin1(),QByteArray::Base64UrlEncoding));
        if (!json.isObject() || !toneFromJson(json.object(),&settings->tone)) return false;
    }
    return scale("text", 250, &settings->text) && scale("stroke", 300, &settings->stroke);
}
QByteArray viewerPage(const PreviewExportOptions& limits, const VisitorSettings& visitor,
                      const QByteArray& target, bool passwordRequired) {
    const quint32 allowed = layerMask(limits), selected = visitor.layers;
    const QUrlQuery query(QUrl::fromEncoded(target));
    const bool explicitSelection = query.hasQueryItem("layers"), embed = query.queryItemValue("embed") == "1";
    QString choices;
    for (std::size_t index = 0; index < std::size(layerSettings); ++index) {
        const auto bit = quint32{1} << index;
        choices += QStringLiteral("<label><input type='checkbox' data-layer='%1'%2%3>%4</label>")
            .arg(bit).arg((selected & allowed & bit) ? " checked" : "", (allowed & bit) ? "" : " disabled",
                         QString::fromUtf8(layerSettings[index].label).toHtmlEscaped());
    }
    QUrlQuery streamQuery;
    if (explicitSelection) streamQuery.addQueryItem("layers", QString::number(selected, 16));
    if (query.hasQueryItem("res")) streamQuery.addQueryItem("res", QLatin1String(VisitorResolutionNames[visitor.resolution]));
    if (query.hasQueryItem("text")) streamQuery.addQueryItem("text", QString::number(visitor.text));
    if (query.hasQueryItem("stroke")) streamQuery.addQueryItem("stroke", QString::number(visitor.stroke));
    if (query.hasQueryItem("tone")) streamQuery.addQueryItem("tone", QString::fromLatin1(toneKey(visitor.tone)));
    const auto stream = QStringLiteral("/stream.mjpg") + (streamQuery.isEmpty() ? QString{} : "?" + streamQuery.toString());
    return QString::fromUtf8(PreviewViewerHtml)
        .arg(embed ? " class=\"embed\"" : "").arg(allowed).arg(selected).arg(explicitSelection ? "1" : "0")
        .arg(passwordRequired ? "<form method='post' action='/logout'><button>退出</button></form>" : "", stream.toHtmlEscaped(), choices)
        .arg(QLatin1String(VisitorResolutionNames[visitor.resolution])).arg(visitor.text).arg(visitor.stroke)
        .arg(limits.maximumSize.width()).arg(limits.maximumSize.height()).arg(QString::fromLatin1(toneKey(visitor.tone))).toUtf8();
}
QByteArray viewerScript() {
    return QByteArray(PreviewViewerScript);
}

bool privateIpv4(const QHostAddress& address) {
    if (address.protocol() != QAbstractSocket::IPv4Protocol) return false;
    const auto value = address.toIPv4Address();
    return (value >> 24) == 10 || (value >> 20) == 0xac1 || (value >> 16) == 0xc0a8;
}
QList<QNetworkAddressEntry> lanAddresses() {
    QList<QNetworkAddressEntry> result;
    for (const auto& interface : QNetworkInterface::allInterfaces()) {
        if (!interface.flags().testFlag(QNetworkInterface::IsUp) ||
            interface.flags().testFlag(QNetworkInterface::IsLoopBack)) continue;
        for (const auto& entry : interface.addressEntries())
            if (privateIpv4(entry.ip()) && entry.prefixLength() > 0) result.push_back(entry);
    }
    return result;
}
bool allowedPeer(const QHostAddress& peer, bool lanEnabled) {
    if (peer.isLoopback()) return true;
    if (!lanEnabled || !privateIpv4(peer)) return false;
    const auto entries = lanAddresses();
    return std::any_of(entries.begin(), entries.end(), [&peer](const auto& entry) {
        return peer.isInSubnet(entry.ip(), entry.prefixLength());
    });
}
} // namespace

PreviewStreamPanel::PreviewStreamPanel(QWidget* parent)
    : QWidget(parent), server_(new QTcpServer(this)), timer_(new QTimer(this)) {
    passwordPool_.setMaxThreadCount(2);
    imagePool_.setMaxThreadCount(1);
    loginClock_.start();
    setObjectName("previewStreamPanel");
    auto* layout = new QVBoxLayout(this);
    auto* hint = new QLabel(tr("只读展示，不开放任何设备控制。公开展示无需密码；访客可在网页中独立选择标记，OBS 使用网页里的“纯画面”地址。公网仍使用 HTTPS。"), this);
    hint->setWordWrap(true); layout->addWidget(hint);
    auto* controls = new QHBoxLayout;
    port_ = new QSpinBox(this); port_->setObjectName("previewStreamPort");
    port_->setRange(1024, 65535); port_->setValue(QSettings{}.value("previewStream/port", 8767).toInt());
    port_->setPrefix(tr("端口 ")); controls->addWidget(port_);
    fps_ = new QSpinBox(this); fps_->setObjectName("previewStreamFps"); fps_->setRange(1, 30);
    fps_->setValue(QSettings{}.value("previewStream/fps", 10).toInt());
    fps_->setSuffix(" FPS"); controls->addWidget(fps_); layout->addLayout(controls);
    lan_ = new QCheckBox(tr("允许局域网访问（更改后重新开启外显）"), this);
    lan_->setObjectName("previewStreamLan");
    lan_->setChecked(QSettings{}.value("previewStream/lan", false).toBool()); layout->addWidget(lan_);
    address_ = new QComboBox(this); address_->setObjectName("previewStreamAddress");
    layout->addWidget(address_); refreshAddresses();
    publicAccess_ = new QCheckBox(tr("允许公网访问（HTTPS 只读展示）"), this);
    publicAccess_->setObjectName("previewStreamPublicAccess");
    publicAccess_->setChecked(QSettings{}.value("previewStream/publicAccess", false).toBool());
    layout->addWidget(publicAccess_);
    publicHost_ = new QLineEdit(this); publicHost_->setObjectName("previewStreamPublicHost");
    publicHost_->setPlaceholderText(tr("访问域名或公网 IP，例如 live.example.com（不含 https:// 和端口）"));
    publicHost_->setMaxLength(253);
    publicHost_->setText(QSettings{}.value("previewStream/publicHost").toString()); layout->addWidget(publicHost_);
    publicPort_ = new QSpinBox(this); publicPort_->setObjectName("previewStreamPublicPort");
    publicPort_->setRange(1, 65535); publicPort_->setPrefix(tr("公网访问端口 "));
    publicPort_->setValue(QSettings{}.value("previewStream/publicPort", port_->value()).toInt());
    publicPort_->setToolTip(tr("填写路由器对外的端口，不会改变本机监听端口。公网 443 映射到本机预览端口后，网址无需带端口。"));
    layout->addWidget(publicPort_);
    auto* domainHint = new QLabel(tr("域名需先添加 A 记录指向公网 IP。公网 443 → 本机预览端口即可使用 https://域名/；证书也需对应此域名。不会自动修改 DNS 或路由器。"), this);
    domainHint->setWordWrap(true); layout->addWidget(domainHint);
    acme_ = new PreviewAcmeClient(this);
    certificateMode_ = new QComboBox(this); certificateMode_->setObjectName("previewStreamCertificateMode");
    certificateMode_->addItem(tr("本机自签名证书（远端需要手动信任）"), false);
    certificateMode_->addItem(tr("Let’s Encrypt 正规证书（远端免导入，推荐）"), true);
    certificateMode_->setCurrentIndex(QSettings{}.value("previewStream/acme/useTrusted", false).toBool() ? 1 : 0);
    layout->addWidget(certificateMode_);
    auto* certificateContent = new QWidget(this);
    auto* certificateLayout = new QVBoxLayout(certificateContent); certificateLayout->setContentsMargins(2, 2, 2, 2);
    validationPort_ = new QSpinBox(this); validationPort_->setObjectName("previewStreamValidationPort");
    validationPort_->setRange(1024, 65535); validationPort_->setPrefix(tr("本机验证端口 "));
    validationPort_->setValue(QSettings{}.value("previewStream/acme/validationPort", 8768).toInt()); certificateLayout->addWidget(validationPort_);
    certificateMapping_ = new QLabel(this); certificateMapping_->setWordWrap(true); certificateMapping_->setTextFormat(Qt::PlainText);
    certificateLayout->addWidget(certificateMapping_);
    auto* termsLink = new QLabel(tr("<a href='https://letsencrypt.org/repository/'>阅读 Let’s Encrypt 服务条款</a>（域名 / 公网 IP 将进入公开证书透明度记录）"), this);
    termsLink->setOpenExternalLinks(true); termsLink->setWordWrap(true); certificateLayout->addWidget(termsLink);
    certificateTerms_ = new QCheckBox(tr("我已阅读并同意 Let’s Encrypt 当前服务条款"), this);
    certificateTerms_->setObjectName("previewStreamCertificateTerms");
    certificateTerms_->setChecked(QSettings{}.value("previewStream/acme/termsConsent", false).toBool()); certificateLayout->addWidget(certificateTerms_);
    certificateRenew_ = new QCheckBox(tr("软件运行时自动续期（到期前约 64 小时）"), this);
    certificateRenew_->setObjectName("previewStreamCertificateRenew");
    certificateRenew_->setChecked(QSettings{}.value("previewStream/acme/autoRenew", true).toBool()); certificateLayout->addWidget(certificateRenew_);
    auto* certificateButtons = new QHBoxLayout;
    testCertificate_ = new QPushButton(tr("测试公网验证"), this); testCertificate_->setObjectName("previewStreamTestCertificate");
    requestCertificate_ = new QPushButton(tr("申请 / 续期正规证书"), this); requestCertificate_->setObjectName("previewStreamRequestCertificate");
    cancelCertificate_ = new QPushButton(tr("取消"), this); cancelCertificate_->setObjectName("previewStreamCancelCertificate"); cancelCertificate_->setEnabled(false);
    certificateButtons->addWidget(testCertificate_); certificateButtons->addWidget(requestCertificate_); certificateButtons->addWidget(cancelCertificate_);
    certificateLayout->addLayout(certificateButtons);
    certificateJobStatus_ = new QLabel(tr("尚未申请。验证端口只在申请期间开启；软件关闭期间不能续期。"), this);
    certificateJobStatus_->setObjectName("previewStreamCertificateJobStatus"); certificateJobStatus_->setWordWrap(true);
    certificateJobStatus_->setTextFormat(Qt::PlainText); certificateJobStatus_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    certificateLayout->addWidget(certificateJobStatus_);
    auto* certificateSection = new CollapsibleSection(tr("自动申请 / 续期正规证书"), certificateContent,
        "previewStreamCertificateSection", "previewStream/acme/expanded", false, this);
    layout->addWidget(certificateSection);
    verifier_.salt = QSettings{}.value("previewStream/auth/salt").toByteArray();
    verifier_.digest = QSettings{}.value("previewStream/auth/digest").toByteArray();
    if (QSettings{}.value("previewStream/auth/iterations").toInt() != PreviewPasswordVerifier::Iterations) verifier_ = {};
    requirePassword_ = new QCheckBox(tr("需要访问密码（可选；不勾选即公开展示）"), this);
    requirePassword_->setObjectName("previewStreamRequirePassword");
    requirePassword_->setChecked(QSettings{}.value("previewStream/requirePassword", false).toBool());
    requirePassword_->setToolTip(tr("公开展示时，任何知道地址的人均可观看，但无法控制设备。更改访问模式需停止并重新开启外显。"));
    layout->addWidget(requirePassword_);
    password_ = new QLineEdit(this); password_->setObjectName("previewStreamAccessPassword");
    password_->setEchoMode(QLineEdit::Password); password_->setMaxLength(256);
    password_->setPlaceholderText(verifier_.valid() ? tr("密码已保存；留空保持不变") : tr("设置访问密码，至少 12 位"));
    layout->addWidget(password_);
    auto* authButtons = new QHBoxLayout;
    generatePassword_ = new QPushButton(tr("生成并复制密码"), this);
    generatePassword_->setObjectName("previewStreamGeneratePassword");
    savePassword_ = new QPushButton(tr("保存访问密码"), this); savePassword_->setObjectName("previewStreamSavePassword");
    authButtons->addWidget(generatePassword_); authButtons->addWidget(savePassword_); layout->addLayout(authButtons);
    const auto showPasswordControls = [this](bool required) {
        password_->setVisible(required); generatePassword_->setVisible(required); savePassword_->setVisible(required);
    };
    showPasswordControls(requirePassword_->isChecked());
    connect(requirePassword_, &QCheckBox::toggled, this, [this, showPasswordControls](bool checked) {
        QSettings{}.setValue("previewStream/requirePassword", checked); showPasswordControls(checked); updateStatus();
    });
    auto* exportCertificateButton = new QPushButton(tr("导出 HTTPS 公钥证书（供远端信任）"), this);
    exportCertificateButton->setObjectName("previewStreamExportCertificate"); layout->addWidget(exportCertificateButton);
    certificateStatus_ = new QLabel(this); certificateStatus_->setWordWrap(true);
    certificateStatus_->setTextFormat(Qt::PlainText);
    certificateStatus_->setTextInteractionFlags(Qt::TextSelectableByMouse); layout->addWidget(certificateStatus_);
    resolution_ = new QComboBox(this); resolution_->setObjectName("previewStreamResolution");
    resolution_->addItem(tr("原始分辨率（相机画面尺寸）"), QSize{});
    resolution_->addItem(tr("最大 640 × 480"), QSize(640, 480));
    resolution_->addItem(tr("最大 1280 × 720"), QSize(1280, 720));
    resolution_->addItem(tr("最大 1920 × 1080"), QSize(1920, 1080));
    resolution_->addItem(tr("最大 2560 × 1440"), QSize(2560, 1440));
    resolution_->addItem(tr("最大 3840 × 2160"), QSize(3840, 2160));
    resolution_->setCurrentIndex(std::clamp(QSettings{}.value("previewStream/resolution", 3).toInt(), 0, resolution_->count() - 1));
    layout->addWidget(resolution_);
    view_ = new QComboBox(this); view_->setObjectName("previewStreamView");
    view_->addItem(tr("跟随主预览（缩放与查看位置）"), true);
    view_->addItem(tr("完整画面（不跟随缩放 / 移动）"), false);
    view_->setToolTip(tr("跟随模式保持主预览视图和黑边。完整画面模式直接绘制全部处理后像素；原始分辨率时为逐像素输出。"));
    view_->setCurrentIndex(QSettings{}.value("previewStream/followView", true).toBool() ? 0 : 1);
    layout->addWidget(view_);
    resolution_->setToolTip(tr("这是观测端允许的输出上限；网页访客可独立选择更低分辨率。选择原始分辨率可开放相机原尺寸。"));
    dimensions_ = new QLabel(tr("网页可独立缩放、选择分辨率与标注字号/线宽；不超过本机上限。不同组合共享总 FPS，最多 8 路观看；原始分辨率建议降低 FPS。"), this);
    dimensions_->setObjectName("previewStreamDimensions"); dimensions_->setWordWrap(true);
    layout->addWidget(dimensions_);
    overlays_ = new QGroupBox(tr("允许网页显示的标注（访客可自行隐藏）"), this);
    overlays_->setObjectName("previewStreamOverlays"); overlays_->setCheckable(true);
    overlays_->setChecked(QSettings{}.value("previewStream/overlays", true).toBool());
    auto* groupLayout = new QVBoxLayout(overlays_);
    auto* scroll = new QScrollArea(overlays_); scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame); scroll->setMinimumHeight(110);
    auto* content = new QWidget(scroll); auto* grid = new QGridLayout(content);
    grid->setContentsMargins(2, 2, 2, 2); grid->setHorizontalSpacing(8); grid->setVerticalSpacing(2);
    for (std::size_t index = 0; index < std::size(layerSettings); ++index) {
        const auto& entry = layerSettings[index];
        auto* check = new QCheckBox(tr(entry.label), content);
        check->setObjectName(QString("previewStreamLayer_%1").arg(entry.key));
        check->setChecked(QSettings{}.value(QString("previewStream/layers/%1").arg(entry.key), true).toBool());
        check->setToolTip(tr("只决定当前主预览已显示的这一类标注是否外显，不会启用主预览中已关闭的标注。"));
        layers_[index] = check;
        grid->addWidget(check, static_cast<int>(index), 0);
        connect(check, &QCheckBox::toggled, this, [this, key = QString::fromLatin1(entry.key)](bool checked) {
            QSettings{}.setValue("previewStream/layers/" + key, checked); invalidateFrame();
        });
    }
    scroll->setWidget(content); groupLayout->addWidget(scroll); layout->addWidget(overlays_, 1);
    toggle_ = new QPushButton(tr("开启预览外显"), this); toggle_->setObjectName("previewStreamToggle");
    layout->addWidget(toggle_);
    auto* copy = new QPushButton(tr("复制展示页地址"), this);
    copy->setObjectName("previewStreamCopyAddress"); layout->addWidget(copy);
    status_ = new QLabel(this); status_->setObjectName("previewStreamStatus");
    status_->setWordWrap(true); status_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(status_); updateStatus();
    acme_->onProgress = [this](const QString& message) { certificateJobStatus_->setText(message); };
    acme_->onFinished = [this](bool okay, const QString& message) {
        certificateJobStatus_->setText(message); lockConnectionControls(server_->isListening());
        cancelCertificate_->setEnabled(false);
        if (okay && certificateMode_->currentData().toBool()) {
            QString error; const auto replacement = PreviewAcmeClient::loadIdentity(normalizedPreviewHost(publicHost_->text()), &error);
            if (replacement.valid()) {
                identity_ = replacement;
                if (auto* tls = qobject_cast<QSslServer*>(server_); tls && publicListening_) {
                    auto configuration = tls->sslConfiguration();
                    configuration.setLocalCertificateChain(identity_.chain); configuration.setPrivateKey(identity_.privateKey);
                    tls->setSslConfiguration(configuration); // Existing streams stay connected; new handshakes use the new certificate.
                }
                showCertificateStatus();
            }
        }
    };
    connect(certificateMode_, &QComboBox::currentIndexChanged, this, [this] {
        QSettings{}.setValue("previewStream/acme/useTrusted", certificateMode_->currentData()); updateStatus();
    });
    connect(validationPort_, &QSpinBox::valueChanged, this, [this](int value) {
        QSettings{}.setValue("previewStream/acme/validationPort", value); updateStatus();
    });
    connect(certificateTerms_, &QCheckBox::toggled, this, [](bool checked) { QSettings{}.setValue("previewStream/acme/termsConsent", checked); });
    connect(certificateRenew_, &QCheckBox::toggled, this, [](bool checked) { QSettings{}.setValue("previewStream/acme/autoRenew", checked); });
    connect(requestCertificate_, &QPushButton::clicked, this, [this] { requestCertificate(false); });
    connect(testCertificate_, &QPushButton::clicked, this, [this] { requestCertificate(true); });
    connect(cancelCertificate_, &QPushButton::clicked, this, [this] { acme_->cancel(); });
    certificateTimer_ = new QTimer(this); certificateTimer_->setObjectName("previewStreamCertificateTimer"); certificateTimer_->start(60000);
    connect(certificateTimer_, &QTimer::timeout, this, [this] { maintainCertificate(); });
    QTimer::singleShot(10000, this, [this] { maintainCertificate(); });
    connect(toggle_, &QPushButton::clicked, this, [this] {
        if (server_->isListening()) stop(); else start(static_cast<quint16>(port_->value()));
    });
    connect(copy, &QPushButton::clicked, this, [this] {
        const auto previous = address_->currentData().toString(); refreshAddresses();
        const auto index = address_->findData(previous); if (index >= 0) address_->setCurrentIndex(index);
        const auto url = viewingUrl();
        if (url.isEmpty()) { status_->setText(tr("请先填写访问域名或公网 IP。")); return; }
        QApplication::clipboard()->setText(url);
    });
    connect(address_, &QComboBox::currentIndexChanged, this, [this] {
        QSettings{}.setValue("previewStream/address", address_->currentData()); updateStatus();
    });
    connect(port_, &QSpinBox::valueChanged, this, [this](int value) {
        QSettings{}.setValue("previewStream/port", value); updateStatus();
    });
    connect(fps_, &QSpinBox::valueChanged, this, [this](int value) {
        timer_->setInterval(1000 / value); QSettings{}.setValue("previewStream/fps", value);
    });
    connect(lan_, &QCheckBox::toggled, this, [this](bool checked) {
        QSettings{}.setValue("previewStream/lan", checked); refreshAddresses();
        if (checked && address_->count() > 1 && address_->currentData().toString() == "127.0.0.1")
            address_->setCurrentIndex(0);
        updateStatus();
    });
    connect(publicAccess_, &QCheckBox::toggled, this, [this](bool checked) {
        QSettings{}.setValue("previewStream/publicAccess", checked); updateStatus();
    });
    connect(publicHost_, &QLineEdit::textChanged, this, [this](const QString& text) {
        QSettings{}.setValue("previewStream/publicHost", text); updateStatus();
    });
    connect(publicPort_, &QSpinBox::valueChanged, this, [this](int value) {
        QSettings{}.setValue("previewStream/publicPort", value); updateStatus();
    });
    connect(generatePassword_, &QPushButton::clicked, this, [this] {
        const auto value = QString::fromLatin1(previewRandomBytes(24).toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
        password_->setText(value); QApplication::clipboard()->setText(value);
        status_->setText(tr("随机密码已复制，请保存访问密码，并妥善记录。密码不会放入预览地址。"));
    });
    connect(savePassword_, &QPushButton::clicked, this, [this] {
        if (password_->text().size() < 12) { status_->setText(tr("访问密码至少 12 位，建议使用生成的随机密码。")); return; }
        stop(); lockConnectionControls(true); toggle_->setEnabled(false);
        const auto secret = password_->text().toUtf8();
        auto* watcher = new QFutureWatcher<PreviewPasswordVerifier>(this);
        connect(watcher, &QFutureWatcher<PreviewPasswordVerifier>::finished, this, [this, watcher] {
            const auto value = watcher->result(); watcher->deleteLater();
            lockConnectionControls(false); toggle_->setEnabled(true);
            if (!value.valid()) { status_->setText(tr("密码验证信息生成失败。")); return; }
            status_->setText(saveVerifier(value) ? tr("访问密码已保存。旧登录已失效；请重新开启外显。") : tr("密码保存失败；公网服务未启动。"));
        });
        watcher->setFuture(QtConcurrent::run(&passwordPool_, [secret] { return PreviewPasswordVerifier::create(secret); }));
    });
    connect(exportCertificateButton, &QPushButton::clicked, this, [this] {
        const auto path = QFileDialog::getSaveFileName(this, tr("导出公钥证书（不含私钥）"),
            "PlanetCapture-preview.cer", tr("证书 (*.cer)"));
        if (path.isEmpty()) return;
        QString error;
        status_->setText(exportCertificate(path, &error) ? tr("公钥证书已导出。请核对 SHA-256 指纹后在远端信任；不要分享私钥或密码。") : error);
    });
    connect(resolution_, &QComboBox::currentIndexChanged, this, [this](int index) {
        QSettings{}.setValue("previewStream/resolution", index); invalidateFrame();
    });
    connect(view_, &QComboBox::currentIndexChanged, this, [this] {
        QSettings{}.setValue("previewStream/followView", view_->currentData()); invalidateFrame();
    });
    connect(overlays_, &QGroupBox::toggled, this, [this](bool checked) {
        QSettings{}.setValue("previewStream/overlays", checked); invalidateFrame();
    });
    connect(server_, &QTcpServer::pendingConnectionAvailable, this, [this] { accept(); });
    connect(timer_, &QTimer::timeout, this, [this] { produceFrame(); });
}
PreviewStreamPanel::~PreviewStreamPanel() { acme_->onFinished = {}; acme_->cancel(); stop(); }
void PreviewStreamPanel::setFrameProvider(std::function<QImage(const PreviewExportOptions&)> provider) {
    provider_ = std::move(provider); invalidateFrame();
}
quint16 PreviewStreamPanel::port() const { return server_->serverPort(); }
PreviewExportOptions PreviewStreamPanel::exportOptions() const {
    PreviewExportOptions result;
    result.maximumSize = resolution_->currentData().toSize(); result.followView = view_->currentData().toBool();
    result.includeOverlays = overlays_->isChecked();
    for (std::size_t index = 0; index < layers_.size(); ++index) result.layers[index] = layers_[index]->isChecked();
    return result;
}
void PreviewStreamPanel::refreshAddresses() {
    const auto selected = address_->currentData().toString();
    const auto preferred = selected.isEmpty() ? QSettings{}.value("previewStream/address").toString() : selected;
    const QSignalBlocker blocker(address_); address_->clear();
    if (lan_->isChecked()) {
        for (const auto& entry : lanAddresses()) {
            const QString ip = entry.ip().toString();
            if (address_->findData(ip) < 0) address_->addItem(tr("局域网：%1").arg(ip), ip);
        }
    }
    address_->addItem(tr("本机：127.0.0.1"), "127.0.0.1");
    const int index = address_->findData(preferred);
    address_->setCurrentIndex(index >= 0 ? index : 0);
}
QString PreviewStreamPanel::viewingUrl() const {
    const bool secure = publicAccess_->isChecked();
    const QString host = secure ? normalizedPreviewHost(publicHost_->text()) : address_->currentData().toString();
    if (host.isEmpty()) return {};
    QUrl url; url.setScheme(secure ? "https" : "http"); url.setHost(host); url.setPath("/");
    const auto port = secure ? publicPort_->value() : this->port() ? this->port() : port_->value();
    if (port != (secure ? 443 : 80)) url.setPort(port);
    return url.toString(QUrl::FullyEncoded);
}
void PreviewStreamPanel::updateStatus() {
    const bool secure = publicAccess_->isChecked();
    const auto url = viewingUrl();
    status_->setText(tr("%1\n浏览器 / OBS：%2\nMJPEG：%2stream.mjpg%3")
        .arg(server_->isListening() ? tr("外显已开启") : tr("外显未开启"), url.isEmpty() ? tr("请填写域名 / 公网 IP") : url,
             secure ? (requirePassword_->isChecked() ? tr("\n密码访问：需先登录。") : tr("\n公开展示：无需密码，任何知道地址的人均可观看；无设备控制。")) +
                 (certificateMode_->currentData().toBool() ? tr("使用证书对应的域名 / 公网 IP。正规证书申请成功后远端免导入。")
                                                          : tr("自签名证书首次仍需核对并信任；免密码不等于免证书校验。"))
                    : lan_->isChecked() ? tr("\n仅本机 / 同子网。公网展示请使用 HTTPS 模式。") : QString{}));
    certificateMapping_->setText(tr("路由器：公网 TCP 80 → 观测电脑内网 IP:%1；公网预览 TCP %2 → 本机 TCP %3。防火墙需允许本机的预览 / 验证端口。验证服务不提供画面或设备控制。")
        .arg(validationPort_->value()).arg(publicPort_->value()).arg(port_->value()));
}
void PreviewStreamPanel::lockConnectionControls(bool locked) {
    locked |= acme_->busy();
    port_->setEnabled(!locked); lan_->setEnabled(!locked); publicAccess_->setEnabled(!locked);
    publicHost_->setEnabled(!locked); publicPort_->setEnabled(!locked); requirePassword_->setEnabled(!locked); password_->setEnabled(!locked);
    savePassword_->setEnabled(!locked); generatePassword_->setEnabled(!locked);
    certificateMode_->setEnabled(!locked); validationPort_->setEnabled(!acme_->busy());
    certificateTerms_->setEnabled(!acme_->busy());
    requestCertificate_->setEnabled(!acme_->busy()); testCertificate_->setEnabled(!acme_->busy());
}
void PreviewStreamPanel::requestCertificate(bool staging, bool automatic) {
    if (acme_->busy()) return;
    if (!certificateTerms_->isChecked()) { certificateJobStatus_->setText(tr("请先阅读并勾选同意 Let’s Encrypt 服务条款。")); return; }
    if (validationPort_->value() == (port() ? port() : port_->value())) {
        certificateJobStatus_->setText(tr("验证端口不能与预览端口相同。默认验证 8768，预览 8767。")); return;
    }
    if (!staging && !automatic && !certificateMode_->currentData().toBool()) {
        // Selecting trusted mode while an older self-signed server is live must
        // not leave that server running under a misleading "trusted" label.
        if (server_->isListening()) stop();
        certificateMode_->setCurrentIndex(1);
    }
    if (acme_->start(publicHost_->text(), static_cast<quint16>(validationPort_->value()), staging, !automatic)) {
        lockConnectionControls(true); cancelCertificate_->setEnabled(true);
    }
}
void PreviewStreamPanel::showCertificateStatus() {
    if (!identity_.valid()) return;
    if (certificateMode_->currentData().toBool()) {
        certificateStatus_->setText(tr("正规 HTTPS 证书：%1\n有效期至 %2；远端无需导入。")
            .arg(normalizedPreviewHost(publicHost_->text()), identity_.certificate.expiryDate().toLocalTime().toString("yyyy-MM-dd HH:mm")));
    } else {
        const auto fingerprint = identity_.certificate.digest(QCryptographicHash::Sha256).toHex(':').toUpper();
        certificateStatus_->setText(tr("本机证书 SHA-256：\n%1\n%2\n自签名证书；首次使用请核对并信任。")
            .arg(QString::fromLatin1(fingerprint.left(47)), QString::fromLatin1(fingerprint.mid(48))));
    }
}
void PreviewStreamPanel::maintainCertificate() {
    const auto now = QDateTime::currentDateTimeUtc();
    if (publicListening_ && identity_.valid() && identity_.certificate.expiryDate() <= now) {
        stop(); certificateJobStatus_->setText(tr("运行证书已过期，公网外显已停止。请检查续期并重新开启。"));
    }
    if (!certificateMode_->currentData().toBool() || !publicAccess_->isChecked() ||
        !certificateRenew_->isChecked() || !certificateTerms_->isChecked() || acme_->busy() ||
        PreviewAcmeClient::retryAfter() > now) return;
    const auto expiry = PreviewAcmeClient::savedExpiry(normalizedPreviewHost(publicHost_->text()));
    // No first-time registration or certificate request just from opening the app.
    if (expiry.isValid() && expiry <= now.addSecs(64 * 3600)) requestCertificate(false, true);
}
bool PreviewStreamPanel::saveVerifier(const PreviewPasswordVerifier& value) {
    stop(); verifier_ = value;
    QSettings settings;
    settings.setValue("previewStream/auth/salt", value.salt);
    settings.setValue("previewStream/auth/digest", value.digest);
    settings.setValue("previewStream/auth/iterations", PreviewPasswordVerifier::Iterations);
    settings.sync();
    if (settings.status() != QSettings::NoError) { verifier_ = {}; return false; }
    password_->clear(); password_->setPlaceholderText(tr("密码已保存；留空保持不变"));
    return true;
}
bool PreviewStreamPanel::setAccessPassword(const QString& value, QString* error) {
    if (value.size() < 12 || value.size() > 256) {
        if (error) *error = tr("访问密码需为 12–256 位。");
        return false;
    }
    const auto result = PreviewPasswordVerifier::create(value.toUtf8());
    if (!result.valid()) { if (error) *error = tr("密码验证信息生成失败。"); return false; }
    return saveVerifier(result);
}
bool PreviewStreamPanel::exportCertificate(const QString& path, QString* error) {
    const auto host = normalizedPreviewHost(publicHost_->text());
    const auto names = identity_.certificate.subjectAlternativeNames();
    const auto identity = identity_.valid() &&
            (names.values(QSsl::IpAddressEntry).contains(host) || names.values(QSsl::DnsEntry).contains(host))
        ? identity_ : certificateMode_->currentData().toBool() ? PreviewAcmeClient::loadIdentity(host, error) : PreviewTlsIdentity::loadOrCreate(host, error);
    if (!identity.valid()) return false;
    QSaveFile file(path);
    const auto bytes = identity.certificate.toDer();
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
        if (error) *error = tr("证书导出失败：%1").arg(file.errorString()); return false;
    }
    return true;
}
void PreviewStreamPanel::invalidateFrame() {
    ++generation_; frames_.clear(); nextVariant_ = 0; lastFrameSize_ = {};
    dimensions_->setText(tr("保持图像比例，不放大小图；等待新外显帧更新实际尺寸。"));
}
bool PreviewStreamPanel::start(quint16 requested) {
    if (server_->isListening()) return true;
    refreshAddresses();
    const bool secure = publicAccess_->isChecked();
    if (secure) {
        if (requirePassword_->isChecked() && !verifier_.valid()) { status_->setText(tr("密码访问模式需先保存至少 12 位密码；也可以取消勾选密码，使用公开展示。")); return false; }
        const auto host = normalizedPreviewHost(publicHost_->text());
        if (host.isEmpty()) { status_->setText(tr("请填写有效公网 IP 或域名；公网服务未启动。")); return false; }
        QString error;
        identity_ = certificateMode_->currentData().toBool() ? PreviewAcmeClient::loadIdentity(host, &error) : PreviewTlsIdentity::loadOrCreate(host, &error);
        if (!identity_.valid()) { status_->setText(error); return false; }
        delete server_;
        auto* tls = new QSslServer(this); server_ = tls;
        QSslConfiguration configuration = QSslConfiguration::defaultConfiguration();
        configuration.setProtocol(QSsl::TlsV1_2OrLater);
        configuration.setPeerVerifyMode(QSslSocket::VerifyNone);
        if (identity_.chain.isEmpty()) configuration.setLocalCertificate(identity_.certificate);
        else configuration.setLocalCertificateChain(identity_.chain);
        configuration.setPrivateKey(identity_.privateKey);
        tls->setSslConfiguration(configuration); tls->setHandshakeTimeout(5000);
        connect(tls, &QSslServer::startedEncryptionHandshake, this, [this](QSslSocket* socket) {
            connections_.removeIf([](const auto& connection) { return !connection || connection->state() == QAbstractSocket::UnconnectedState; });
            if (connections_.size() >= 16) { socket->abort(); return; }
            connections_.push_back(socket);
        });
        showCertificateStatus();
    } else {
        delete server_; server_ = new QTcpServer(this);
        certificateStatus_->clear();
    }
    server_->setMaxPendingConnections(16);
    // QSslServer queues the socket only AFTER encryption. newConnection can
    // fire before that and leave an encrypted request waiting forever.
    connect(server_, &QTcpServer::pendingConnectionAvailable, this, [this] { accept(); });
    publicListening_ = secure;
    passwordRequired_ = secure && requirePassword_->isChecked();
    if (!server_->listen(secure || lan_->isChecked() ? QHostAddress::AnyIPv4 : QHostAddress::LocalHost, requested)) {
        publicListening_ = false;
        status_->setText(tr("外显启动失败：%1").arg(server_->errorString())); return false;
    }
    if (requested) QSettings{}.setValue("previewStream/port", static_cast<int>(port()));
    timer_->start(1000 / fps_->value()); lockConnectionControls(true);
    toggle_->setText(tr("停止预览外显")); updateStatus(); return true;
}
void PreviewStreamPanel::stop() {
    ++authGeneration_; sessions_.clear(); loginGuard_.reset(); loginClock_.restart();
    invalidateFrame(); timer_->stop();
    // Qt 6.8.3 QSslServer::close() leaves unfinished handshakes alive. Their
    // timeout dereferences the now-null socketEngine (QTBUG lifecycle path).
    // These sockets may not have sent ClientHello, so they are not in
    // connections_. Destroy them while the listening engine still exists;
    // QObject::destroyed also cancels QSslServer's handshake timer.
    const auto handshakes = server_->findChildren<QSslSocket*>(QString{}, Qt::FindDirectChildrenOnly);
    for (auto* socket : handshakes) {
        if (!socket->isEncrypted()) { socket->abort(); delete socket; }
    }
    server_->close();
    for (auto& socket : connections_) if (socket) socket->abort();
    for (auto& socket : clients_) if (socket) socket->abort();
    connections_.clear(); clients_.clear(); publicListening_ = false; passwordRequired_ = false;
    lockConnectionControls(false);
    toggle_->setText(tr("开启预览外显")); updateStatus();
}
void PreviewStreamPanel::accept() {
    while (server_->hasPendingConnections()) {
        auto* socket = server_->nextPendingConnection();
        connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
        if (!publicListening_ && !allowedPeer(socket->peerAddress(), lan_->isChecked())) { socket->disconnectFromHost(); continue; }
        connections_.removeIf([](const auto& connection) { return !connection || connection->state() == QAbstractSocket::UnconnectedState; });
        if (!connections_.contains(socket)) {
            if (connections_.size() >= 16) { socket->abort(); continue; }
            connections_.push_back(socket);
        }
        if (publicListening_ && (!qobject_cast<QSslSocket*>(socket) || !qobject_cast<QSslSocket*>(socket)->isEncrypted())) {
            socket->abort(); continue;
        }
        socket->setReadBufferSize(9221);
        QTimer::singleShot(5000, socket, [socket] { if (!socket->property("handled").toBool()) socket->abort(); });
        const auto consume = [this, socket] {
            if (socket->property("handled").toBool()) { socket->readAll(); return; }
            const auto request = socket->peek(socket->bytesAvailable());
            const auto headerEnd = request.indexOf("\r\n\r\n");
            if (headerEnd > 8192 || (headerEnd < 0 && request.size() > 8192)) { reply(socket, "431 Request Header Fields Too Large"); return; }
            if (headerEnd < 0) return;
            const auto lines = request.left(headerEnd).split('\n');
            const auto parts = lines.front().trimmed().split(' ');
            if (parts.size() != 3 || !parts[1].startsWith('/') || request.left(headerEnd).contains('\0')) {
                reply(socket, "400 Bad Request"); return;
            }
            QHash<QByteArray, QByteArray> headers;
            for (qsizetype index = 1; index < lines.size(); ++index) {
                const auto line = lines[index].trimmed(); const auto colon = line.indexOf(':');
                const auto key = line.left(colon).trimmed().toLower();
                if (colon <= 0 || headers.contains(key)) { reply(socket, "400 Bad Request"); return; }
                headers.insert(key, line.mid(colon + 1).trimmed());
            }
            bool lengthValid = true;
            const auto length = headers.contains("content-length") ? headers["content-length"].toLongLong(&lengthValid) : 0;
            if (!lengthValid || length < 0 || length > 1024 || headers.contains("transfer-encoding")) {
                reply(socket, "400 Bad Request"); return;
            }
            if (request.size() < headerEnd + 4 + length) return;
            socket->setProperty("handled", true); socket->readAll();
            handleRequest(socket, parts[0], parts[1], headers,
                          request.mid(headerEnd + 4, length));
        };
        connect(socket, &QTcpSocket::readyRead, this, consume);
        // TLS application bytes can arrive before QSslServer emits newConnection.
        if (socket->bytesAvailable()) consume();
    }
}
QByteArray PreviewStreamPanel::authenticatedSession(QTcpSocket* socket, const QHash<QByteArray, QByteArray>& headers) {
    QByteArray token;
    for (const auto& entry : headers.value("cookie").split(';')) {
        const auto value = entry.trimmed();
        if (value.startsWith("pc_preview=")) {
            if (!token.isEmpty()) return {};
            token = value.mid(11);
        }
    }
    if (token.size() != 43) return {};
    const auto key = QCryptographicHash::hash(token, QCryptographicHash::Sha256);
    const auto session = sessions_.constFind(key);
    if (session == sessions_.cend() || session->expiresAt <= QDateTime::currentMSecsSinceEpoch() ||
        session->peer != socket->peerAddress().toString()) return {};
    return key;
}
void PreviewStreamPanel::handleRequest(QTcpSocket* socket, const QByteArray& method, const QByteArray& target,
                                      const QHash<QByteArray, QByteArray>& headers, const QByteArray& body) {
    if (method != "GET" && method != "POST") { reply(socket, "405 Method Not Allowed"); return; }
    const auto path = target.split('?').front();
    if (!passwordRequired_) {
        if (method != "GET") { reply(socket, "405 Method Not Allowed"); return; }
        // Old bookmarks may still point at /login. Public viewing never creates
        // sessions or consumes login quotas; no POST/control routes are exposed.
        if (path == "/login") { reply(socket, "303 See Other", {}, "text/plain", "Location: /\r\n"); return; }
        serveRoute(socket, target); return;
    }
    const auto sessionKey = authenticatedSession(socket, headers);
    if (method == "POST" && path == "/login") {
        if (headers.value("content-type").split(';').front().trimmed() != "application/x-www-form-urlencoded") {
            reply(socket, "400 Bad Request"); return;
        }
        if (headers.contains("origin") && headers["origin"] != "https://" + headers.value("host")) {
            reply(socket, "403 Forbidden"); return;
        }
        if (!sessionKey.isEmpty()) { reply(socket, "303 See Other", {}, "text/plain", "Location: /\r\n"); return; }
        const QUrlQuery form(QString::fromUtf8(body).replace('+', ' '));
        if (form.allQueryItemValues("password").size() != 1) { reply(socket, "400 Bad Request"); return; }
        const auto secret = form.queryItemValue("password", QUrl::FullyDecoded).toUtf8();
        if (secret.isEmpty() || secret.size() > 1024) { reply(socket, "401 Unauthorized", "Invalid password"); return; }
        const auto peer = socket->peerAddress().toString();
        const auto decision = loginGuard_.reserve(peer, loginClock_.elapsed());
        if (decision.result != PreviewLoginGuard::Result::Allowed) {
            const bool limited = decision.result == PreviewLoginGuard::Result::PeerLimited;
            Logger::instance().write(LogLevel::Warning, "preview.auth",
                QStringLiteral("login rejected reason=%1 active_verifiers=%2 retry_seconds=%3")
                    .arg(limited ? "peer_failure_limit" : "verification_busy")
                    .arg(loginGuard_.pending()).arg(decision.retrySeconds).toStdString());
            reply(socket, limited ? "429 Too Many Requests" : "503 Service Unavailable",
                loginWaitPage(limited ? tr("当前来源密码错误次数过多，请稍后重试。")
                                      : tr("登录验证暂时繁忙，请稍后重试；这不是密码错误锁定。"), decision.retrySeconds),
                "text/html; charset=utf-8", "Retry-After: " + QByteArray::number(decision.retrySeconds) + "\r\n");
            return;
        }
        const auto verifier = verifier_; const auto generation = authGeneration_;
        const QPointer<QTcpSocket> guarded(socket);
        auto* watcher = new QFutureWatcher<bool>(this);
        connect(watcher, &QFutureWatcher<bool>::finished, this, [this, watcher, guarded, generation, peer] {
            bool accepted = false;
            try { accepted = watcher->result(); } catch (...) { accepted = false; }
            watcher->deleteLater();
            if (generation != authGeneration_) return;
            loginGuard_.complete(peer, accepted, loginClock_.elapsed());
            Logger::instance().write(accepted ? LogLevel::Info : LogLevel::Warning, "preview.auth",
                QStringLiteral("password verification result=%1 active_verifiers=%2")
                    .arg(accepted ? "accepted" : "rejected").arg(loginGuard_.pending()).toStdString());
            if (!guarded || guarded->state() != QAbstractSocket::ConnectedState) return;
            if (!accepted) { reply(guarded, "401 Unauthorized", "Invalid password. Return to the login page to retry."); return; }
            const auto now = QDateTime::currentMSecsSinceEpoch();
            for (auto it = sessions_.begin(); it != sessions_.end(); )
                if (it->expiresAt <= now) it = sessions_.erase(it); else ++it;
            if (sessions_.size() >= 32) { reply(guarded, "503 Service Unavailable"); return; }
            const auto token = previewRandomBytes(32).toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
            sessions_.insert(QCryptographicHash::hash(token, QCryptographicHash::Sha256),
                Session{guarded->peerAddress().toString(), now + SessionLifetime});
            reply(guarded, "303 See Other", {}, "text/plain",
                "Location: /\r\nSet-Cookie: pc_preview=" + token + "; Path=/; Max-Age=28800; Secure; HttpOnly; SameSite=Strict\r\n");
        });
        watcher->setFuture(QtConcurrent::run(&passwordPool_, [verifier, secret] {
            try { return verifier.verify(secret); } catch (...) { return false; }
        }));
        return;
    }
    if (!sessionKey.isEmpty() && method == "GET" && path == "/login") {
        reply(socket, "303 See Other", {}, "text/plain", "Location: /\r\n"); return;
    }
    if (sessionKey.isEmpty()) {
        if (method == "GET" && (path == "/" || path == "/login")) reply(socket, "200 OK", loginPage(), "text/html; charset=utf-8");
        else reply(socket, "401 Unauthorized", "Login required");
        return;
    }
    if (method == "POST" && path == "/logout") {
        sessions_.remove(sessionKey);
        reply(socket, "303 See Other", {}, "text/plain",
            "Location: /\r\nSet-Cookie: pc_preview=; Path=/; Max-Age=0; Secure; HttpOnly; SameSite=Strict\r\n");
        return;
    }
    if (method != "GET") { reply(socket, "405 Method Not Allowed"); return; }
    serveRoute(socket, target, sessionKey);
}
void PreviewStreamPanel::serveRoute(QTcpSocket* socket, const QByteArray& target, const QByteArray& session) {
    const auto path = target.split('?').front();
    VisitorSettings selection;
    if (!requestedVisitorSettings(target, &selection)) { reply(socket, "400 Bad Request", "Invalid viewer settings"); return; }
    if (path == "/viewer.js") { reply(socket, "200 OK", viewerScript(), "text/javascript; charset=utf-8"); return; }
    if (path == "/stream.mjpg" || path == "/frame.jpg") {
        clients_.removeIf([](const auto& client) { return !client || client->state() != QAbstractSocket::ConnectedState; });
        socket->setProperty("visitorLayers", selection.layers);
        socket->setProperty("visitorResolution", selection.resolution);
        socket->setProperty("visitorText", selection.text);
        socket->setProperty("visitorStroke", selection.stroke);
        socket->setProperty("visitorTone", toneToJson(selection.tone).toVariantMap());
        const auto variant = clientVariant(socket);
        const bool snapshot = path == "/frame.jpg";
        if (snapshot && frames_.contains(variant)) { reply(socket, "200 OK", frames_.value(variant), "image/jpeg"); return; }
        if (!provider_ || clients_.size() >= 8) { reply(socket, "503 Service Unavailable", "Preview unavailable / viewer limit", "text/plain", "Retry-After: 3\r\n"); return; }
        socket->setProperty("previewSession", session);
        socket->setProperty("previewSnapshot", snapshot);
        if (!snapshot) socket->write("HTTP/1.1 200 OK\r\nContent-Type: multipart/x-mixed-replace; boundary=planetcapture\r\n" + securityHeaders + "\r\n");
        else QTimer::singleShot(5000, socket, [socket] {
            if (socket->state() == QAbstractSocket::ConnectedState && !socket->property("responded").toBool())
                reply(socket, "503 Service Unavailable", "Waiting for a preview frame", "text/plain", "Retry-After: 3\r\n");
        });
        clients_.push_back(socket); produceFrame(); return;
    }
    if (path == "/") {
        reply(socket, "200 OK", viewerPage(exportOptions(), selection, target, passwordRequired_), "text/html; charset=utf-8"); return;
    }
    reply(socket, "404 Not Found", "No preview frame / unknown path");
}
PreviewExportOptions PreviewStreamPanel::clientOptions(const QTcpSocket* socket) const {
    auto options = exportOptions();
    const auto mask = socket->property("visitorLayers").toUInt() & layerMask(options);
    for (std::size_t index = 0; index < options.layers.size(); ++index) options.layers[index] = (mask & (quint32{1} << index)) != 0;
    const int index = std::clamp(socket->property("visitorResolution").toInt(), 0, 5);
    const auto requested = VisitorSizes[index];
    if (!requested.isEmpty()) options.maximumSize = options.maximumSize.isEmpty() ? requested :
        QSize(std::min(options.maximumSize.width(), requested.width()), std::min(options.maximumSize.height(), requested.height()));
    options.annotationTextScale = socket->property("visitorText").toInt() / 100.0;
    options.annotationStrokeScale = socket->property("visitorStroke").toInt() / 100.0;
    toneFromJson(QJsonObject::fromVariantMap(socket->property("visitorTone").toMap()), &options.visitorTone);
    return options;
}
QString PreviewStreamPanel::clientVariant(const QTcpSocket* socket) const {
    const auto options = clientOptions(socket);
    return QStringLiteral("%1/%2x%3/%4/%5").arg(layerMask(options))
        .arg(options.maximumSize.width()).arg(options.maximumSize.height())
        .arg(options.annotationTextScale).arg(options.annotationStrokeScale) + '/' + QString::fromLatin1(toneKey(options.visitorTone));
}
void PreviewStreamPanel::produceFrame() {
    if (passwordRequired_) {
        const auto now = QDateTime::currentMSecsSinceEpoch();
        for (auto& client : clients_) {
            if (!client) continue;
            const auto session = sessions_.constFind(client->property("previewSession").toByteArray());
            if (session == sessions_.cend() || session->expiresAt <= now) client->abort();
        }
    }
    clients_.removeIf([](const auto& client) { return !client || client->state() != QAbstractSocket::ConnectedState; });
    QList<QString> variants;
    QHash<QString, PreviewExportOptions> settings;
    for (const auto& client : clients_) {
        const auto variant = clientVariant(client);
        if (!variants.contains(variant)) { variants.push_back(variant); settings.insert(variant, clientOptions(client)); }
    }
    for (auto it = frames_.begin(); it != frames_.end(); )
        if (!variants.contains(it.key())) it = frames_.erase(it); else ++it;
    if (encoding_ || clients_.isEmpty() || !provider_) return;
    // One render/encoder in flight, with a total FPS budget across variants.
    // Visitors sharing layers, resolution and style share one JPEG. Round-robin prevents
    // a visitor with different overlays from starving the others or multiplying
    // native-resolution allocations by the number of viewers.
    const auto variant = variants[nextVariant_ % variants.size()];
    nextVariant_ = (nextVariant_ + 1) % variants.size();
    const auto options = settings.value(variant);
    const auto image = provider_(options); if (image.isNull()) return;
    if (lastFrameSize_ != image.size()) {
        lastFrameSize_ = image.size();
        dimensions_->setText(tr("实际输出：%1 × %2 · 保持图像比例，不放大小图。").arg(image.width()).arg(image.height()));
    }
    encoding_ = true; const auto generation = generation_;
    auto* watcher = new QFutureWatcher<QByteArray>(this);
    connect(watcher, &QFutureWatcher<QByteArray>::finished, this, [this, watcher, generation, variant] {
        const auto bytes = watcher->result(); watcher->deleteLater(); encoding_ = false;
        if (generation != generation_ || !server_->isListening() || bytes.isEmpty()) return;
        frames_.insert(variant, bytes);
        const auto packet = "--planetcapture\r\nContent-Type: image/jpeg\r\nContent-Length: " + QByteArray::number(bytes.size()) + "\r\n\r\n" + bytes + "\r\n";
        for (auto& socket : clients_) {
            if (!socket || socket->state() != QAbstractSocket::ConnectedState || clientVariant(socket) != variant) continue;
            if (passwordRequired_) {
                const auto session = sessions_.constFind(socket->property("previewSession").toByteArray());
                if (session == sessions_.cend() || session->expiresAt <= QDateTime::currentMSecsSinceEpoch()) { socket->abort(); continue; }
            }
            if (socket->property("previewSnapshot").toBool()) { reply(socket, "200 OK", bytes, "image/jpeg"); continue; }
            qint64 pending = socket->bytesToWrite();
            if (const auto* tls = qobject_cast<QSslSocket*>(socket.data())) pending += tls->encryptedBytesToWrite();
            if (pending < 512 * 1024) socket->write(packet);
        }
    });
    // One encoder in flight; slow receivers skip frames without blocking capture.
    // The renderer sets the output dimensions; no hidden 1080p cap remains.
    watcher->setFuture(QtConcurrent::run(&imagePool_, [image] {
        QByteArray bytes; QBuffer buffer(&bytes); buffer.open(QIODevice::WriteOnly);
        image.save(&buffer, "JPEG", 88); return bytes;
    }));
}
} // namespace planetcapture::ui
