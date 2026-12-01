#include "preview_acme_client.hpp"
#include "preview_acme_crypto.hpp"
#include <QCryptographicHash>
#include <QDateTime>
#include <QFutureWatcher>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSettings>
#include <QSslSocket>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QTimeZone>
#include <QtConcurrentRun>
#include <algorithm>
#include <utility>

namespace planetcapture::ui {
namespace {
QByteArray json(const QJsonObject& object) { return QJsonDocument(object).toJson(QJsonDocument::Compact); }
QJsonObject object(const QByteArray& body) { return QJsonDocument::fromJson(body).object(); }
bool tokenValid(const QByteArray& value) {
    return value.size() >= 16 && value.size() <= 256 &&
        QRegularExpression("^[A-Za-z0-9_-]+$").match(QString::fromLatin1(value)).hasMatch();
}
bool publicIdentifier(const QString& host) {
    QHostAddress address;
    if (!address.setAddress(host)) return host.contains('.') && host != "localhost" && !host.endsWith(".local");
    const auto ip = address.toIPv4Address();
    return address.protocol() == QAbstractSocket::IPv4Protocol &&
        (ip >> 24) != 0 && (ip >> 24) != 10 && (ip >> 24) != 127 && (ip >> 24) < 224 &&
        (ip >> 20) != 0xac1 && (ip >> 16) != 0xc0a8 && (ip >> 16) != 0xa9fe &&
        (ip >> 22) != 0x191; // CGNAT 100.64/10 cannot be publicly validated.
}
qint64 retrySeconds(const QByteArray& header) {
    bool okay{}; const auto seconds = header.toLongLong(&okay);
    if (okay) return std::clamp<qint64>(seconds, 0, 7 * 86400);
    auto date = QDateTime::fromString(QString::fromLatin1(header), Qt::RFC2822Date);
    if (!date.isValid()) date = QDateTime::fromString(QString::fromLatin1(header), "ddd, dd MMM yyyy HH:mm:ss 'GMT'");
    date.setTimeZone(QTimeZone::utc());
    return date.isValid() ? std::clamp<qint64>(QDateTime::currentDateTimeUtc().secsTo(date), 0, 7 * 86400) : 0;
}
QString productionStore() { return QStringLiteral("previewStream/acme/production/"); }
bool validatedIdentity(const PreviewTlsIdentity& identity, const QString& host, QString* error) {
    if (!identity.valid() || identity.chain.isEmpty() || identity.certificate.isSelfSigned() ||
        identity.certificate.effectiveDate() > QDateTime::currentDateTimeUtc().addSecs(60) ||
        identity.certificate.expiryDate() <= QDateTime::currentDateTimeUtc()) {
        if (error) *error = QStringLiteral("正规证书尚未申请成功或已过期。请先申请证书；不会退回 HTTP 或自签名。"); return false;
    }
    QString cryptoError;
    if (previewRsaJwk(identity.privateKey, &cryptoError) != previewRsaJwk(identity.certificate.publicKey(), &cryptoError) ||
        !cryptoError.isEmpty() || !QSslCertificate::verify(identity.chain, host).isEmpty()) {
        if (error) *error = QStringLiteral("证书的公钥、地址或信任链验证失败；拒绝用于公网预览。"); return false;
    }
    return true;
}
}

PreviewHttp01Server::PreviewHttp01Server(QObject* parent) : QObject(parent), server_(new QTcpServer(this)) {
    server_->setMaxPendingConnections(16);
    connect(server_, &QTcpServer::newConnection, this, [this] {
        while (server_->hasPendingConnections()) {
            auto* socket = server_->nextPendingConnection();
            connections_.removeIf([](const auto& item) { return !item || item->state() == QAbstractSocket::UnconnectedState; });
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            if (connections_.size() >= 16) { socket->abort(); continue; }
            connections_.push_back(socket); socket->setReadBufferSize(4097);
            auto* timeout = new QTimer(socket); timeout->setSingleShot(true);
            connect(timeout, &QTimer::timeout, socket, &QTcpSocket::abort); timeout->start(5000);
            connect(socket, &QTcpSocket::readyRead, this, [this, socket, timeout] {
                if (socket->property("handled").toBool()) return;
                auto buffer = socket->property("header").toByteArray() + socket->readAll();
                if (buffer.size() > 4096) { socket->abort(); return; }
                const auto end = buffer.indexOf("\r\n\r\n");
                if (end < 0) { socket->setProperty("header", buffer); return; }
                socket->setProperty("handled", true); timeout->stop();
                const auto lines = buffer.left(end).split('\n');
                const auto first = lines.first().trimmed().split(' ');
                QByteArray host; bool duplicate{}, forbidden{};
                for (qsizetype i = 1; i < lines.size(); ++i) {
                    const auto line = lines[i].trimmed(); const auto colon = line.indexOf(':');
                    if (colon <= 0) { forbidden = true; break; }
                    const auto name = line.left(colon).toLower(); const auto value = line.mid(colon + 1).trimmed();
                    if (name == "host") { duplicate |= !host.isEmpty(); host = value.toLower(); }
                    if (name == "transfer-encoding" || (name == "content-length" && value != "0")) forbidden = true;
                }
                const bool good = first.size() == 3 && first[0] == "GET" && first[1] == path_ && !path_.isEmpty() &&
                    (first[2] == "HTTP/1.1" || first[2] == "HTTP/1.0") && !duplicate && !forbidden &&
                    (host == host_ || host == host_ + ":80") && buffer.size() == end + 4;
                const QByteArray body = good ? authorization_ : QByteArray("Not found");
                socket->write("HTTP/1.1 " + QByteArray(good ? "200 OK" : "404 Not Found") +
                    "\r\nContent-Type: text/plain\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nConnection: close\r\nContent-Length: " +
                    QByteArray::number(body.size()) + "\r\n\r\n" + body);
                socket->disconnectFromHost();
            });
        }
    });
}
bool PreviewHttp01Server::start(quint16 requested, const QString& host, QString* error) {
    stop(); host_ = host.toLatin1().toLower();
    if (normalizedPreviewHost(host) != host || !server_->listen(QHostAddress::AnyIPv4, requested)) {
        if (error) *error = QStringLiteral("无法开启证书验证端口：%1。请检查端口占用和防火墙。").arg(server_->errorString()); return false;
    }
    return true;
}
bool PreviewHttp01Server::setChallenge(const QByteArray& token, const QByteArray& authorization) {
    if (!tokenValid(token) || authorization.size() > 400 || !authorization.startsWith(token + '.') ||
        !tokenValid(authorization.mid(token.size() + 1))) return false;
    path_ = "/.well-known/acme-challenge/" + token; authorization_ = authorization; return true;
}
void PreviewHttp01Server::stop() {
    server_->close(); for (auto& connection : connections_) if (connection) connection->abort();
    connections_.clear(); path_.clear(); authorization_.clear();
}
quint16 PreviewHttp01Server::port() const { return server_->serverPort(); }

PreviewAcmeClient::PreviewAcmeClient(QObject* parent)
    : QObject(parent), network_(new QNetworkAccessManager(this)), validation_(new PreviewHttp01Server(this)), deadline_(new QTimer(this)) {
    deadline_->setSingleShot(true);
    connect(deadline_, &QTimer::timeout, this, [this] { finish(false, QStringLiteral("证书申请超时。请确认公网 TCP 80 映射及运营商是否封禁该端口。")); });
}
PreviewAcmeClient::~PreviewAcmeClient() { onFinished = {}; cancel(); }
#ifdef PLANETCAPTURE_ACME_TESTING
void PreviewAcmeClient::setTestEndpoint(const QUrl& directory, const QSslConfiguration& configuration) {
    if (!busy_) { testEndpoint_ = directory; networkTls_ = configuration; }
}
#endif
bool PreviewAcmeClient::safeUrl(const QUrl& url) const {
    return url.isValid() && url.scheme() == "https" && url.host() == directoryUrl_.host() &&
        url.port(443) == directoryUrl_.port(443) && url.userInfo().isEmpty() && url.fragment().isEmpty();
}
QDateTime PreviewAcmeClient::retryAfter(bool staging) {
    return QSettings{}.value(QString("previewStream/acme/%1/retryAfter").arg(staging ? "staging" : "production")).toDateTime();
}
bool PreviewAcmeClient::start(const QString& text, quint16 validationPort, bool staging, bool manualConsent) {
    if (busy_) return false;
    host_ = normalizedPreviewHost(text); staging_ = staging; consent_ = manualConsent;
    busy_ = true; ++generation_; nextRetry_ = {};
    directoryUrl_ = QUrl(staging ? "https://acme-staging-v02.api.letsencrypt.org/directory" : "https://acme-v02.api.letsencrypt.org/directory");
#ifdef PLANETCAPTURE_ACME_TESTING
    if (!testEndpoint_.isEmpty()) directoryUrl_ = testEndpoint_;
#endif
    if (host_.isEmpty() || !publicIdentifier(host_) || !initializePreviewTls()) {
        finish(false, QStringLiteral("申请正规证书需要有效公网 IPv4 / 域名和安全 TLS 后端。")); return false;
    }
    storage_ = staging ? QStringLiteral("previewStream/acme/staging/") : productionStore();
    const auto cooldown = retryAfter(staging_);
    if (cooldown > QDateTime::currentDateTimeUtc()) {
        finish(false, QStringLiteral("上次申请失败后需等待到 %1，避免触发 CA 频率限制。").arg(cooldown.toLocalTime().toString("MM-dd HH:mm"))); return false;
    }
    QString error;
    if (!validation_->start(validationPort, host_, &error)) { finish(false, error); return false; }
    nonce_.clear(); accountUrl_ = {}; directoryObject_ = {};
    nextRetry_ = QDateTime::currentDateTimeUtc().addSecs(staging_ ? 60 : 3600);
    deadline_->start(8 * 60 * 1000);
    progress(QStringLiteral("验证服务已开启：本机 %1。公网 TCP 80 必须映射到此端口；正在准备私钥…").arg(validation_->port()));
    struct Keys { QSslKey account, certificate; QJsonObject jwk; QByteArray csr; QString error; };
    auto* watcher = new QFutureWatcher<Keys>(this); const auto generation = generation_;
    const auto storage = storage_; const auto host = host_;
    connect(watcher, &QFutureWatcher<Keys>::finished, this, [this, watcher, generation] {
        const auto keys = watcher->result(); watcher->deleteLater();
        if (!busy_ || generation != generation_) return;
        if (!keys.error.isEmpty() || keys.account.isNull() || keys.certificate.isNull() || keys.csr.isEmpty()) {
            finish(false, keys.error.isEmpty() ? QStringLiteral("私钥生成失败。") : keys.error); return;
        }
        accountKey_ = keys.account; certificateKey_ = keys.certificate; jwk_ = keys.jwk; csr_ = keys.csr; directory();
    });
    watcher->setFuture(QtConcurrent::run([storage, host] {
        Keys result; QSettings settings;
        const auto protectedKey = settings.value(storage + "accountKey").toByteArray();
        if (!protectedKey.isEmpty()) {
            auto der = previewUnprotectSecret(protectedKey);
            result.account = QSslKey(der, QSsl::Rsa, QSsl::Der, QSsl::PrivateKey); der.fill(0);
            if (result.account.isNull()) { result.error = QStringLiteral("账户私钥无法解密；请使用原 Windows 用户，勿反复重建账户。"); return result; }
        } else {
            result.account = previewGenerateRsaKey(&result.error);
            if (result.account.isNull()) return result;
            auto der = result.account.toDer(); const auto encrypted = previewProtectSecret(der); der.fill(0);
            if (encrypted.isEmpty()) { result.error = QStringLiteral("无法保护 ACME 账户私钥。申请已停止。"); return result; }
            settings.setValue(storage + "accountKey", encrypted); settings.sync();
            if (settings.status() != QSettings::NoError) { result.error = QStringLiteral("无法保存 ACME 账户私钥。"); return result; }
        }
        result.jwk = previewRsaJwk(result.account, &result.error);
        result.certificate = previewGenerateRsaKey(&result.error);
        result.csr = previewCertificateRequest(result.certificate, host, &result.error); return result;
    }));
    return true;
}
void PreviewAcmeClient::cancel() {
    if (busy_) finish(false, QStringLiteral("证书申请已取消。原证书保持不变。"));
}
void PreviewAcmeClient::progress(const QString& text) { if (onProgress) onProgress(text); }
void PreviewAcmeClient::finish(bool okay, const QString& text) {
    if (!busy_) return;
    busy_ = false; ++generation_; deadline_->stop(); validation_->stop();
    if (reply_) { auto pending = reply_; reply_ = nullptr; pending->abort(); }
    accountKey_ = {}; certificateKey_ = {}; csr_.clear(); nonce_.clear();
    if (nextRetry_.isValid()) QSettings{}.setValue(storage_ + "retryAfter", nextRetry_);
    if (okay) QSettings{}.remove(storage_ + "retryAfter");
    const auto message = !okay && nextRetry_.isValid()
        ? text + QStringLiteral("\n下次可尝试：%1").arg(nextRetry_.toLocalTime().toString("MM-dd HH:mm")) : text;
    if (onFinished) onFinished(okay, message);
}
void PreviewAcmeClient::request(const QUrl& url, const QByteArray& method, const QByteArray& body, Handler handler) {
    if (!busy_) return;
    if (!safeUrl(url)) { finish(false, QStringLiteral("CA 返回了不安全的地址，申请已停止。")); return; }
    QNetworkRequest request(url); request.setTransferTimeout(30000);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setRawHeader("User-Agent", "PlanetCapture-ACME/1");
    request.setRawHeader("Accept", "application/json, application/pem-certificate-chain");
    request.setRawHeader("Content-Type", "application/jose+json");
    auto tls = networkTls_.isNull() ? QSslConfiguration::defaultConfiguration() : networkTls_;
    tls.setProtocol(QSsl::TlsV1_2OrLater); tls.setPeerVerifyMode(QSslSocket::VerifyPeer); request.setSslConfiguration(tls);
    auto* reply = method == "GET" ? network_->get(request) : method == "HEAD" ? network_->head(request) : network_->post(request, body);
    reply_ = reply; const auto generation = generation_;
    connect(reply, &QNetworkReply::readyRead, this, [reply] {
        if (reply->bytesAvailable() > 128 * 1024) { reply->setProperty("tooLarge", true); reply->abort(); }
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, generation, handler = std::move(handler)] {
        Response response{reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(), reply->readAll(),
            reply->rawHeader("Location"), reply->rawHeader("Replay-Nonce"), reply->rawHeader("Retry-After")};
        const auto networkError = reply->error(); const auto networkText = reply->errorString();
        const bool tooLarge = reply->property("tooLarge").toBool(); reply->deleteLater();
        if (reply_ == reply) reply_ = nullptr;
        if (!busy_ || generation != generation_) return;
        if (response.body.size() > 128 * 1024 || tooLarge || (networkError != QNetworkReply::NoError && response.status == 0)) {
            nextRetry_ = QDateTime::currentDateTimeUtc().addSecs(staging_ ? 60 : 3600);
            finish(false, tooLarge ? QStringLiteral("CA 响应过大，已停止。") : QStringLiteral("无法安全连接证书服务：%1").arg(networkText)); return;
        }
        if (tokenValid(response.nonce)) nonce_ = response.nonce;
        handler(response);
    });
}
void PreviewAcmeClient::post(const QUrl& url, const QByteArray& payload, bool accountJwk, Handler handler, int retry) {
    if (!busy_) return;
    if (nonce_.isEmpty()) {
        request(nonceUrl_, "HEAD", {}, [this, url, payload, accountJwk, handler, retry](const Response& response) {
            if (response.status < 200 || response.status >= 300 || nonce_.isEmpty()) { problem(response, QStringLiteral("获取验证随机数")); return; }
            post(url, payload, accountJwk, handler, retry);
        }); return;
    }
    QJsonObject header{{"alg", "RS256"}, {"nonce", QString::fromLatin1(std::exchange(nonce_, {}))}, {"url", url.toString(QUrl::FullyEncoded)}};
    if (accountJwk) header["jwk"] = jwk_; else header["kid"] = accountUrl_.toString(QUrl::FullyEncoded);
    const auto protectedHeader = previewBase64Url(json(header)); const auto encodedPayload = previewBase64Url(payload);
    QString error; const auto signature = previewRsaSign(accountKey_, protectedHeader + '.' + encodedPayload, &error);
    if (signature.isEmpty()) { finish(false, error); return; }
    const auto message = json({{"protected", QString::fromLatin1(protectedHeader)}, {"payload", QString::fromLatin1(encodedPayload)},
        {"signature", QString::fromLatin1(previewBase64Url(signature))}});
    request(url, "POST", message, [this, url, payload, accountJwk, handler, retry](const Response& response) {
        if (response.status == 400 && object(response.body)["type"].toString().endsWith(":badNonce") && retry < 2) {
            post(url, payload, accountJwk, handler, retry + 1); return;
        }
        handler(response);
    });
}
void PreviewAcmeClient::problem(const Response& response, const QString& step) {
    const auto detail = object(response.body)["detail"].toString().left(600);
    nextRetry_ = QDateTime::currentDateTimeUtc().addSecs(std::max<qint64>(staging_ ? 60 : 3600, retrySeconds(response.retry)));
    finish(false, QStringLiteral("%1失败（HTTP %2）：%3。原证书保持不变；请检查公网 80 映射及防火墙。").arg(step).arg(response.status).arg(detail));
}
void PreviewAcmeClient::directory() {
    progress(QStringLiteral("正在连接 Let’s Encrypt %1环境…").arg(staging_ ? "测试" : "正式"));
    request(directoryUrl_, "GET", {}, [this](const Response& response) {
        if (response.status != 200) { problem(response, QStringLiteral("读取证书服务")); return; }
        directoryObject_ = object(response.body); nonceUrl_ = QUrl(directoryObject_["newNonce"].toString());
        if (!safeUrl(nonceUrl_) || !safeUrl(QUrl(directoryObject_["newAccount"].toString())) ||
            !safeUrl(QUrl(directoryObject_["newOrder"].toString())) ||
            !directoryObject_["meta"].toObject()["profiles"].toObject().contains("shortlived")) {
            finish(false, QStringLiteral("证书服务未提供 shortlived / IP 证书配置。")); return;
        }
        const auto terms = directoryObject_["meta"].toObject()["termsOfService"].toString();
        if (terms.isEmpty() || QUrl(terms).scheme() != "https") { finish(false, QStringLiteral("证书服务条款地址无效。")); return; }
        QSettings settings;
        if (settings.value(storage_ + "acceptedTerms").toString() != terms) {
            if (!consent_) { finish(false, QStringLiteral("首次使用或服务条款已更新。请阅读 Let’s Encrypt 条款，勾选同意后手动申请。")); return; }
            settings.setValue(storage_ + "acceptedTerms", terms); settings.sync();
            if (settings.status() != QSettings::NoError) { finish(false, QStringLiteral("无法保存条款确认。")); return; }
        }
        account();
    });
}
void PreviewAcmeClient::account() {
    post(QUrl(directoryObject_["newAccount"].toString()), json({{"termsOfServiceAgreed", true}}), true, [this](const Response& response) {
        if ((response.status != 200 && response.status != 201) || object(response.body)["status"].toString() != "valid") {
            problem(response, QStringLiteral("登记证书账户")); return;
        }
        accountUrl_ = QUrl(QString::fromLatin1(response.location));
        if (!safeUrl(accountUrl_)) { finish(false, QStringLiteral("证书账户地址无效。")); return; }
        order();
    });
}
void PreviewAcmeClient::order() {
    progress(QStringLiteral("提交 %1 的证书申请；正在检查公网 80 验证通道…").arg(host_));
    QHostAddress ip;
    const auto payload = json({{"identifiers", QJsonArray{QJsonObject{{"type", ip.setAddress(host_) ? "ip" : "dns"}, {"value", host_}}}}, {"profile", "shortlived"}});
    post(QUrl(directoryObject_["newOrder"].toString()), payload, false, [this](const Response& response) {
        if (response.status != 201) { problem(response, QStringLiteral("创建证书申请")); return; }
        const auto value = object(response.body); const auto auths = value["authorizations"].toArray();
        orderUrl_ = QUrl(QString::fromLatin1(response.location)); finalizeUrl_ = QUrl(value["finalize"].toString());
        if (auths.size() != 1 || !safeUrl(orderUrl_) || !safeUrl(finalizeUrl_)) {
            finish(false, QStringLiteral("CA 返回的申请信息不完整。")); return;
        }
        authorizationUrl_ = QUrl(auths.first().toString()); authorization();
    });
}
void PreviewAcmeClient::authorization() {
    post(authorizationUrl_, {}, false, [this](const Response& response) {
        if (response.status != 200) { problem(response, QStringLiteral("获取地址验证")); return; }
        const auto value = object(response.body); const auto identifier = value["identifier"].toObject();
        QHostAddress ip; const auto type = ip.setAddress(host_) ? "ip" : "dns";
        if (identifier["value"].toString() != host_ || identifier["type"].toString() != type) {
            finish(false, QStringLiteral("CA 返回的验证地址与请求不一致。")); return;
        }
        if (value["status"] == "valid") { pollOrder(true); return; }
        for (const auto& entry : value["challenges"].toArray()) {
            const auto challenge = entry.toObject(); if (challenge["type"] != "http-01") continue;
            const auto token = challenge["token"].toString().toLatin1();
            if (!validation_->setChallenge(token, token + '.' + previewJwkThumbprint(jwk_))) {
                finish(false, QStringLiteral("CA 返回的验证令牌无效。")); return;
            }
            post(QUrl(challenge["url"].toString()), "{}", false, [this](const Response& answer) {
                if (answer.status != 200) { problem(answer, QStringLiteral("启动公网 80 验证")); return; }
                progress(QStringLiteral("等待 CA 从公网 80 端口验证；本机验证服务运行中，不要关闭软件…"));
                later(answer, [this] { pollAuthorization(); });
            }); return;
        }
        finish(false, QStringLiteral("CA 未提供 HTTP-01 验证。"));
    });
}
void PreviewAcmeClient::later(const Response& response, std::function<void()> callback) {
    const auto seconds = std::max<qint64>(2, retrySeconds(response.retry)); const auto generation = generation_;
    QTimer::singleShot(static_cast<int>(std::min<qint64>(seconds * 1000, 480000)), this, [this, generation, callback] {
        if (busy_ && generation == generation_) callback();
    });
}
void PreviewAcmeClient::pollAuthorization() {
    post(authorizationUrl_, {}, false, [this](const Response& response) {
        if (response.status != 200) { problem(response, QStringLiteral("检查地址验证")); return; }
        const auto value = object(response.body); const auto status = value["status"].toString();
        if (status == "valid") { pollOrder(true); return; }
        if (status != "pending" && status != "processing") {
            QString detail = value["error"].toObject()["detail"].toString();
            for (const auto& challenge : value["challenges"].toArray())
                if (!challenge.toObject()["error"].toObject()["detail"].toString().isEmpty()) detail = challenge.toObject()["error"].toObject()["detail"].toString();
            nextRetry_ = QDateTime::currentDateTimeUtc().addSecs(staging_ ? 60 : 3600);
            finish(false, QStringLiteral("公网 80 验证失败：%1。请检查映射到本机验证端口、端口占用、运营商限制及防火墙。").arg(detail.left(600))); return;
        }
        later(response, [this] { pollAuthorization(); });
    });
}
void PreviewAcmeClient::pollOrder(bool finalize) {
    post(orderUrl_, {}, false, [this, finalize](const Response& response) {
        if (response.status != 200) { problem(response, QStringLiteral("检查证书申请")); return; }
        const auto value = object(response.body); const auto status = value["status"].toString();
        if (status == "valid") { download(QUrl(value["certificate"].toString())); return; }
        if (status == "ready" && finalize) {
            progress(QStringLiteral("公网地址验证通过，正在签发证书…"));
            post(finalizeUrl_, json({{"csr", QString::fromLatin1(previewBase64Url(csr_))}}), false, [this](const Response& answer) {
                if (answer.status != 200) { problem(answer, QStringLiteral("签发证书")); return; }
                later(answer, [this] { pollOrder(false); });
            }); return;
        }
        if (status != "pending" && status != "processing" && status != "ready") { problem(response, QStringLiteral("证书申请状态")); return; }
        later(response, [this, finalize] { pollOrder(finalize); });
    });
}
void PreviewAcmeClient::download(const QUrl& url) {
    post(url, {}, false, [this](const Response& response) {
        if (response.status != 200) { problem(response, QStringLiteral("下载证书链")); return; }
        const auto chain = QSslCertificate::fromData(response.body, QSsl::Pem);
        if (chain.isEmpty() || chain.size() > 8) { finish(false, QStringLiteral("CA 返回的证书链无效。")); return; }
        if (staging_) {
            // Deliberately discard staging keys/certificates; never install staging roots.
            if (previewRsaJwk(certificateKey_, nullptr) != previewRsaJwk(chain.first().publicKey(), nullptr)) {
                finish(false, QStringLiteral("测试证书公钥不匹配。")); return;
            }
            finish(true, QStringLiteral("公网 80 验证及测试签发成功。测试证书不受信任，也未替换当前证书；请点击“申请正规证书”。")); return;
        }
        PreviewTlsIdentity identity{chain.first(), certificateKey_, chain}; QString error;
        if (!validatedIdentity(identity, host_, &error)) { finish(false, error); return; }
        auto der = certificateKey_.toDer(); const auto encrypted = previewProtectSecret(der); der.fill(0);
        if (encrypted.isEmpty()) { finish(false, QStringLiteral("无法保护证书私钥；原证书保持不变。")); return; }
        // One settings value replaces the complete identity, not separately updated key/cert fields.
        const auto record = json({{"host", host_}, {"chain", QString::fromLatin1(response.body.toBase64())},
            {"protectedKey", QString::fromLatin1(encrypted.toBase64())}});
        QSettings settings; settings.setValue(productionStore() + "identity", record); settings.sync();
        if (settings.status() != QSettings::NoError) { finish(false, QStringLiteral("无法保存正规证书；原运行证书保持不变。")); return; }
        finish(true, QStringLiteral("正规证书已申请并保存，有效期至 %1。远端不需导入证书；请使用 https://%2:预览端口/。")
            .arg(chain.first().expiryDate().toLocalTime().toString("yyyy-MM-dd HH:mm"), host_));
    });
}
PreviewTlsIdentity PreviewAcmeClient::loadIdentity(const QString& host, QString* error) {
    const auto record = object(QSettings{}.value(productionStore() + "identity").toByteArray());
    if (record["host"].toString() != host) {
        if (error) *error = QStringLiteral("尚未申请此公网地址的正规证书。请先申请；不会自动退回自签名。"); return {};
    }
    const auto chain = QSslCertificate::fromData(QByteArray::fromBase64(record["chain"].toString().toLatin1()), QSsl::Pem);
    auto der = previewUnprotectSecret(QByteArray::fromBase64(record["protectedKey"].toString().toLatin1()));
    PreviewTlsIdentity identity{chain.isEmpty() ? QSslCertificate{} : chain.first(), QSslKey(der, QSsl::Rsa, QSsl::Der, QSsl::PrivateKey), chain}; der.fill(0);
    return validatedIdentity(identity, host, error) ? identity : PreviewTlsIdentity{};
}
QDateTime PreviewAcmeClient::savedExpiry(const QString& host) {
    const auto record = object(QSettings{}.value(productionStore() + "identity").toByteArray());
    if (record["host"].toString() != host) return {};
    const auto chain = QSslCertificate::fromData(QByteArray::fromBase64(record["chain"].toString().toLatin1()), QSsl::Pem);
    return chain.isEmpty() ? QDateTime{} : chain.first().expiryDate();
}
} // namespace planetcapture::ui
