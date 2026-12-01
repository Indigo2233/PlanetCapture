#include "preview_acme_client.hpp"
#include "preview_acme_crypto.hpp"
#include "preview_stream_panel.hpp"
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QProcess>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QSslServer>
#include <QSslSocket>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <cstdio>
#include <stdexcept>
using namespace planetcapture::ui;
namespace {
void require(bool condition, const char* message) { if (!condition) throw std::runtime_error(message); }
bool spin(const std::function<bool()>& ready, int milliseconds = 15000) {
    QElapsedTimer timer; timer.start();
    do { QApplication::processEvents(); if (ready()) return true; QThread::msleep(5); } while (timer.elapsed() < milliseconds);
    return ready();
}
QByteArray read(const QString& path) { QFile file(path); require(file.open(QIODevice::ReadOnly), "read test fixture"); return file.readAll(); }
void write(const QString& path, const QByteArray& data) {
    QFile file(path); require(file.open(QIODevice::WriteOnly) && file.write(data) == data.size(), "write test fixture");
}
void openssl(const QStringList& arguments) {
    QProcess process; process.start("C:/Program Files/Git/mingw64/bin/openssl.exe", arguments);
    require(process.waitForFinished(15000) && process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0, "OpenSSL fixture command failed");
}
QByteArray get(quint16 port, const QByteArray& path, const QByteArray& host) {
    QTcpSocket socket; QByteArray answer;
    socket.connectToHost(QHostAddress::LocalHost, port); require(spin([&] { return socket.state() == QAbstractSocket::ConnectedState; }), "HTTP01 test connect");
    socket.write("GET " + path + " HTTP/1.1\r\nHost: " + host + "\r\n\r\n");
    require(spin([&] { answer += socket.readAll(); return socket.state() == QAbstractSocket::UnconnectedState; }), "HTTP01 test response");
    answer += socket.readAll(); return answer;
}
quint16 freePort() { QTcpServer server; require(server.listen(QHostAddress::LocalHost, 0), "get free test port"); return server.serverPort(); }
QByteArray compact(const QJsonObject& object) { return QJsonDocument(object).toJson(QJsonDocument::Compact); }
QJsonObject decode(const QByteArray& data) { return QJsonDocument::fromJson(data).object(); }
const QString host = "203.0.113.25";
const QByteArray token = "abcdefghijklmnopqrstuvwxyz0123456789ABCDE";

class FakeCa : public QObject {
public:
    QTemporaryDir files;
    QSslServer server;
    QSslConfiguration config;
    quint16 validationPort{};
    bool badNonceOnce{true}, challengeValid{}, finalized{}, rejectChallenge{}, rejectOrder{}, unsafeOrder{}, hang{}, substituteKey{};
    int posts{}, accountRequests{}, nonceRetries{}, issued{}, certificateDays{7};
    QByteArray expectedNonce, certificate;
    QString storage = "previewStream/acme/production/";
    QString certificateHost = host;
    FakeCa() {
        require(files.isValid(), "CA temp directory");
        openssl({"req", "-x509", "-newkey", "rsa:2048", "-noenc", "-sha256", "-days", "7", "-subj", "/CN=PlanetCapture isolated test CA",
            "-addext", "basicConstraints=critical,CA:TRUE", "-addext", "keyUsage=critical,keyCertSign,cRLSign",
            "-keyout", files.filePath("root.key"), "-out", files.filePath("root.pem")});
        const auto root = QSslCertificate(read(files.filePath("root.pem")), QSsl::Pem);
        config = QSslConfiguration::defaultConfiguration(); config.addCaCertificate(root);
        QSslConfiguration::setDefaultConfiguration(config); // This PROCESS only, not a Windows trust-store import.
        QString error; const auto tls = PreviewTlsIdentity::loadOrCreate("127.0.0.1", &error); require(tls.valid(), "local mock HTTPS certificate");
        auto serverConfig = config; serverConfig.setLocalCertificate(tls.certificate); serverConfig.setPrivateKey(tls.privateKey);
        serverConfig.setPeerVerifyMode(QSslSocket::VerifyNone); server.setSslConfiguration(serverConfig); server.setHandshakeTimeout(3000);
        config.addCaCertificate(tls.certificate);
        require(server.listen(QHostAddress::LocalHost, 0), "mock CA listen");
        connect(&server, &QTcpServer::pendingConnectionAvailable, this, [this] {
            while (server.hasPendingConnections()) {
                auto* socket = server.nextPendingConnection();
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                connect(socket, &QTcpSocket::readyRead, this, [this, socket] {
                    auto data = socket->property("data").toByteArray() + socket->readAll(); socket->setProperty("data", data);
                    if (socket->property("handled").toBool()) return;
                    const auto headerEnd = data.indexOf("\r\n\r\n"); if (headerEnd < 0) return;
                    const auto lines = data.left(headerEnd).split('\n'); int length{};
                    for (const auto& line : lines) if (line.toLower().startsWith("content-length:")) length = line.mid(15).trimmed().toInt();
                    if (data.size() < headerEnd + 4 + length) return;
                    socket->setProperty("handled", true);
                    const auto first = lines.first().split(' ');
                    route(socket, first[0], first[1], data.mid(headerEnd + 4, length));
                });
            }
        });
    }
    QUrl url(const QString& path) const { return QUrl(QString("https://127.0.0.1:%1%2").arg(server.serverPort()).arg(path)); }
    void response(QTcpSocket* socket, int code, const QByteArray& body, const QByteArray& location = {}, const QByteArray& retry = {}) {
        expectedNonce = previewBase64Url(previewRandomBytes(24));
        socket->write("HTTP/1.1 " + QByteArray::number(code) + " Test\r\nReplay-Nonce: " + expectedNonce +
            "\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: " + QByteArray::number(body.size()) +
            (location.isEmpty() ? QByteArray{} : "\r\nLocation: " + location) + (retry.isEmpty() ? QByteArray{} : "\r\nRetry-After: " + retry) + "\r\n\r\n" + body);
        socket->disconnectFromHost();
    }
    QJsonObject authorization() const {
        QHostAddress ip;
        return {{"identifier", QJsonObject{{"type", ip.setAddress(certificateHost) ? "ip" : "dns"}, {"value", certificateHost}}}, {"status", challengeValid ? "valid" : rejectChallenge ? "invalid" : "pending"},
            {"challenges", QJsonArray{QJsonObject{{"type", "http-01"}, {"token", QString::fromLatin1(token)}, {"url", url("/challenge").toString()},
            {"error", rejectChallenge ? QJsonObject{{"detail", "simulated WAN port blocked"}} : QJsonObject{}}}}}};
    }
    void route(QTcpSocket* socket, const QByteArray& method, const QByteArray& path, const QByteArray& body) {
        if (hang) return;
        if (path == "/directory") {
            response(socket, 200, compact({{"newNonce", url("/nonce").toString()}, {"newAccount", url("/account").toString()}, {"newOrder", url("/new-order").toString()},
                {"meta", QJsonObject{{"profiles", QJsonObject{{"shortlived", "https://letsencrypt.org/docs/profiles/"}}},
                    {"termsOfService", "https://letsencrypt.org/test-isolated-terms"}}}})); return;
        }
        if (path == "/nonce") { require(method == "HEAD", "nonce must be HEAD"); response(socket, 200, {}); return; }
        require(method == "POST", "ACME authenticated resources use POST"); ++posts;
        const auto jws = decode(body); const auto protectedPart = jws["protected"].toString().toLatin1();
        const auto payloadPart = jws["payload"].toString().toLatin1();
        const auto header = decode(QByteArray::fromBase64(protectedPart, QByteArray::Base64UrlEncoding));
        auto keyDer = previewUnprotectSecret(QSettings{}.value(storage + "accountKey").toByteArray());
        const QSslKey accountKey(keyDer, QSsl::Rsa, QSsl::Der, QSsl::PrivateKey); keyDer.fill(0);
        require(header["alg"] == "RS256" && header["url"].toString() == url(QString::fromLatin1(path)).toString(), "JWS protected URL/algorithm");
        require(header["nonce"].toString().toLatin1() == expectedNonce, "JWS fresh nonce");
        require(previewRsaVerify(accountKey, protectedPart + '.' + payloadPart,
            QByteArray::fromBase64(jws["signature"].toString().toLatin1(), QByteArray::Base64UrlEncoding)), "real cryptographic JWS signature verification");
        const auto payload = QByteArray::fromBase64(payloadPart, QByteArray::Base64UrlEncoding);
        if (path == "/account") {
            require(header["jwk"].toObject() == previewRsaJwk(accountKey, nullptr) && !header.contains("kid"), "new-account public JWK");
            require(decode(payload)["termsOfServiceAgreed"].toBool(), "explicit account terms consent"); ++accountRequests;
            if (badNonceOnce) { badNonceOnce = false; ++nonceRetries; response(socket, 400, compact({{"type", "urn:ietf:params:acme:error:badNonce"}})); return; }
            response(socket, 201, compact({{"status", "valid"}}), url("/account/1").toEncoded()); return;
        }
        require(header["kid"].toString() == url("/account/1").toString() && !header.contains("jwk"), "account kid after registration");
        if (path == "/new-order") {
            QHostAddress ip; const auto identifier = decode(payload)["identifiers"].toArray().first().toObject();
            require(decode(payload)["profile"] == "shortlived" && identifier["type"] == (ip.setAddress(certificateHost) ? "ip" : "dns") &&
                    identifier["value"] == certificateHost, "IP / DNS shortlived profile");
            challengeValid = false; finalized = false;
            if (rejectOrder) { response(socket, 429, compact({{"type", "urn:ietf:params:acme:error:rateLimited"}, {"detail", "test rate limit"}}), {}, "7200"); return; }
            response(socket, 201, compact({{"status", "pending"}, {"authorizations", QJsonArray{url("/auth").toString()}},
                {"finalize", unsafeOrder ? "https://other.invalid/finalize" : url("/finalize").toString()}}), url("/order").toEncoded()); return;
        }
        if (path == "/auth") { require(payload.isEmpty(), "POST-as-GET empty payload (not JSON {})"); response(socket, 200, compact(authorization())); return; }
        if (path == "/challenge") {
            require(payload == "{}", "challenge activation JSON empty object");
            const auto answer = get(validationPort, "/.well-known/acme-challenge/" + token, certificateHost.toLatin1() + ":80");
            require(answer.startsWith("HTTP/1.1 200") && answer.endsWith(token + '.' + previewJwkThumbprint(previewRsaJwk(accountKey, nullptr))), "actual HTTP01 challenge proof served");
            challengeValid = !rejectChallenge; response(socket, 200, compact({{"status", "processing"}})); return;
        }
        if (path == "/order") {
            require(payload.isEmpty(), "order POST-as-GET");
            response(socket, 200, compact({{"status", finalized ? "valid" : challengeValid ? "ready" : "pending"}, {"certificate", url("/certificate").toString()}})); return;
        }
        if (path == "/finalize") {
            require(challengeValid, "cannot finalize without completed validation");
            write(files.filePath("csr.der"), QByteArray::fromBase64(decode(payload)["csr"].toString().toLatin1(), QByteArray::Base64UrlEncoding));
            openssl({"req", "-in", files.filePath("csr.der"), "-inform", "DER", "-verify", "-noout"}); // Independent CSR verification.
            openssl({"x509", "-req", "-inform", "DER", "-in", files.filePath("csr.der"), "-CA", files.filePath("root.pem"),
                "-CAkey", files.filePath("root.key"), "-set_serial", QString::number(++issued + 2), "-days", QString::number(certificateDays), "-copy_extensions", "copy", "-out", files.filePath("leaf.pem")});
            QHostAddress ip;
            openssl({"x509", "-in", files.filePath("leaf.pem"), "-noout", ip.setAddress(certificateHost) ? "-checkip" : "-checkhost", certificateHost});
            certificate = substituteKey ? read(files.filePath("root.pem")) : read(files.filePath("leaf.pem")) + read(files.filePath("root.pem"));
            finalized = true; response(socket, 200, compact({{"status", "processing"}})); return;
        }
        if (path == "/certificate") { require(payload.isEmpty(), "certificate POST-as-GET"); response(socket, 200, certificate); return; }
        throw std::runtime_error("unexpected mock ACME route");
    }
};
void run(FakeCa& ca, bool staging, bool expected, bool consent = true) {
    std::fprintf(stderr, "ACME test start host=%s staging=%d expected=%d consent=%d\n", qPrintable(ca.certificateHost), staging, expected, consent);
    QSettings{}.remove("previewStream/acme/production/retryAfter");
    QSettings{}.remove("previewStream/acme/staging/retryAfter");
    PreviewAcmeClient client; client.setTestEndpoint(ca.url("/directory"), ca.config);
    ca.storage = staging ? "previewStream/acme/staging/" : "previewStream/acme/production/"; ca.validationPort = freePort();
    bool done{}, success{}; QString message;
    client.onFinished = [&](bool okay, const QString& text) { done = true; success = okay; message = text; };
    client.start(ca.certificateHost, ca.validationPort, staging, consent);
    require(spin([&] { return done; }), "ACME workflow completion timeout");
    if (success != expected) std::fprintf(stderr, "ACME status: %s\n", message.toUtf8().constData());
    require(success == expected, "ACME workflow success expectation");
    std::fprintf(stderr, "ACME test completed: %s\n", qPrintable(message));
    QTcpServer freed; require(freed.listen(QHostAddress::AnyIPv4, ca.validationPort), "HTTP01 port closed after completion");
}
void tests() {
    QString error; const auto key = previewGenerateRsaKey(&error); require(!key.isNull(), "RSA key generation");
    const auto jwk = previewRsaJwk(key, &error); require(jwk["e"] == "AQAB" && jwk["n"].toString().size() == 342, "RSA JWK unsigned encoding");
    const auto signature = previewRsaSign(key, "sample", &error); require(signature.size() == 256, "RSA2048 RS256 signature size");
    require(previewRsaVerify(key, "sample", signature) && !previewRsaVerify(key, "tampered", signature), "signature rejects tampering");
    const auto canonical = compact(QJsonObject{{"e", jwk["e"]}, {"kty", "RSA"}, {"n", jwk["n"]}});
    require(previewJwkThumbprint(jwk) == previewBase64Url(QCryptographicHash::hash(canonical, QCryptographicHash::Sha256)), "RFC7638 canonical thumbprint");
    PreviewHttp01Server http; require(http.start(0, host, &error), "isolated HTTP01 listen");
    require(!http.setChallenge("../bad", "bad") && http.setChallenge(token, token + '.' + previewJwkThumbprint(jwk)), "token validation");
    require(get(http.port(), "/frame.jpg", host.toLatin1()).startsWith("HTTP/1.1 404"), "validation port never serves preview");
    require(get(http.port(), "/.well-known/acme-challenge/" + token, "wrong.example").startsWith("HTTP/1.1 404"), "validation exact host");
    http.stop();

    FakeCa ca;
    run(ca, false, false, false); require(ca.accountRequests == 0, "no account without terms consent");
    run(ca, false, true); require(ca.nonceRetries == 1 && ca.posts >= 8, "badNonce recovery + full signed protocol");
    const auto record = QSettings{}.value("previewStream/acme/production/identity").toByteArray();
    require(!record.isEmpty() && !record.contains("PRIVATE KEY"), "protected persisted identity");
    const auto identity = PreviewAcmeClient::loadIdentity(host, &error);
    require(identity.valid() && identity.chain.size() == 2, "load trusted certificate/full chain");
    require(!PreviewAcmeClient::loadIdentity("203.0.113.26", &error).valid(), "reject host mismatch");
    const auto account = QSettings{}.value("previewStream/acme/production/accountKey").toByteArray();
    run(ca, true, true);
    require(QSettings{}.value("previewStream/acme/production/identity").toByteArray() == record, "staging must not replace production identity");
    run(ca, false, true); require(QSettings{}.value("previewStream/acme/production/accountKey").toByteArray() == account, "reuse protected account across renewals");
    const auto renewed = QSettings{}.value("previewStream/acme/production/identity").toByteArray();
    require(renewed != record, "renew certificate/key atomically");
    ca.substituteKey = true; run(ca, false, false); ca.substituteKey = false;
    require(QSettings{}.value("previewStream/acme/production/identity").toByteArray() == renewed, "reject wrong issued key/certificate without overwriting");
    ca.rejectChallenge = true; run(ca, false, false); ca.rejectChallenge = false;
    require(QSettings{}.value("previewStream/acme/production/identity").toByteArray() == renewed, "failed validation preserves old identity");
    ca.rejectOrder = true; run(ca, false, false); ca.rejectOrder = false;
    require(PreviewAcmeClient::retryAfter() >= QDateTime::currentDateTimeUtc().addSecs(7100), "honor CA Retry-After cooldown");
    const auto posts = ca.posts;
    PreviewAcmeClient cooldown; bool cooldownDone{}; cooldown.onFinished = [&](bool okay, const QString&) { require(!okay, "rate-limit fail closed"); cooldownDone = true; };
    cooldown.setTestEndpoint(ca.url("/directory"), ca.config); require(!cooldown.start(host, freePort(), false, true) && cooldownDone && ca.posts == posts, "cooldown avoids repeated CA requests");
    ca.unsafeOrder = true; run(ca, false, false); ca.unsafeOrder = false;
    QSettings{}.remove("previewStream/acme/production/retryAfter");
    PreviewAcmeClient badTls; badTls.setTestEndpoint(ca.url("/directory"), QSslConfiguration::defaultConfiguration());
    bool badTlsDone{}; const auto oldAccounts = ca.accountRequests;
    badTls.onFinished = [&](bool okay, const QString&) { require(!okay, "untrusted CA network connection rejected"); badTlsDone = true; };
    require(badTls.start(host, freePort(), false, true) && spin([&] { return badTlsDone; }), "do not ignore CA TLS errors");
    require(ca.accountRequests == oldAccounts, "untrusted HTTPS cannot receive account request");
    QSettings{}.remove("previewStream/acme/production/retryAfter");
    ca.hang = true; PreviewAcmeClient canceled; canceled.setTestEndpoint(ca.url("/directory"), ca.config); const auto canceledPort = freePort();
    bool canceledDone{}; canceled.onFinished = [&](bool okay, const QString&) { require(!okay, "cancel result"); canceledDone = true; };
    require(canceled.start(host, canceledPort, false, true), "start cancellation test"); canceled.cancel();
    require(canceledDone && !canceled.busy(), "cancel async worker safely");
    QTcpServer freed; require(freed.listen(QHostAddress::AnyIPv4, canceledPort), "canceled port released"); ca.hang = false;

    QSettings{}.remove("previewStream/acme/production/retryAfter");
    QSettings{}.setValue("previewStream/acme/useTrusted", true);
    QSettings{}.setValue("previewStream/publicHost", host); QSettings{}.setValue("previewStream/publicAccess", true);
    QSettings{}.setValue("previewStream/requirePassword", true);
    PreviewStreamPanel panel; require(panel.setAccessPassword("isolated-preview-password", &error) && panel.start(0), "public preview uses acquired identity");
    std::fputs("ACME panel TLS / login tests starting\n", stderr);
    QSslSocket socket; auto viewerConfig = QSslConfiguration::defaultConfiguration(); viewerConfig.setPeerVerifyMode(QSslSocket::VerifyPeer);
    socket.setSslConfiguration(viewerConfig); socket.setPeerVerifyName(host); socket.connectToHostEncrypted("127.0.0.1", panel.port());
    require(spin([&] { return socket.isEncrypted(); }, 5000) && socket.sslHandshakeErrors().isEmpty(), "viewer trusts issued chain without leaf import");
    socket.write("GET / HTTP/1.1\r\nHost: " + host.toLatin1() + "\r\n\r\n"); QByteArray page;
    require(spin([&] { page += socket.readAll(); return page.contains("password"); }), "trusted HTTPS still requires password login");
    require(page.contains("Referrer-Policy: same-origin\r\n"), "trusted login page keeps browser form origin");
    socket.abort();
    // Log in and keep a real MJPEG connection alive during manual + automatic renewal.
    const auto tlsRequest = [&](const QByteArray& request) {
        QSslSocket client; client.setSslConfiguration(viewerConfig); client.setPeerVerifyName(host);
        client.connectToHostEncrypted("127.0.0.1", panel.port()); require(spin([&] { return client.isEncrypted(); }), "renewal viewer TLS");
        client.write(request); QByteArray response;
        require(spin([&] { response += client.readAll(); return client.state() == QAbstractSocket::UnconnectedState; }), "renewal viewer login response");
        response += client.readAll(); return response;
    };
    const QByteArray form = "password=isolated-preview-password";
    const auto login = tlsRequest("POST /login HTTP/1.1\r\nHost: " + host.toLatin1() +
        "\r\nOrigin: https://" + host.toLatin1() + "\r\nContent-Type: application/x-www-form-urlencoded\r\nContent-Length: " + QByteArray::number(form.size()) + "\r\n\r\n" + form);
    require(login.startsWith("HTTP/1.1 303"), "renewal viewer password login");
    const auto cookieStart = login.indexOf("Set-Cookie: ") + 12;
    const auto cookie = login.mid(cookieStart, login.indexOf(';', cookieStart) - cookieStart);
    panel.setFrameProvider([](const PreviewExportOptions&) { QImage image(32, 24, QImage::Format_RGB32); image.fill(Qt::green); return image; });
    QSslSocket streaming; streaming.setSslConfiguration(viewerConfig); streaming.setPeerVerifyName(host);
    streaming.connectToHostEncrypted("127.0.0.1", panel.port()); require(spin([&] { return streaming.isEncrypted(); }), "renewal MJPEG TLS");
    const auto oldSerial = streaming.peerCertificate().serialNumber();
    streaming.write("GET /stream.mjpg HTTP/1.1\r\nHost: " + host.toLatin1() + "\r\nCookie: " + cookie + "\r\n\r\n");
    QByteArray frames; require(spin([&] { frames += streaming.readAll(); return frames.contains("image/jpeg"); }), "initial live MJPEG");
    PreviewAcmeClient* panelAcme{};
    for (auto* child : panel.children()) if (auto* acme = dynamic_cast<PreviewAcmeClient*>(child)) panelAcme = acme;
    require(panelAcme != nullptr, "panel ACME client"); panelAcme->setTestEndpoint(ca.url("/directory"), ca.config);
    ca.validationPort = freePort(); panel.findChild<QSpinBox*>("previewStreamValidationPort")->setValue(ca.validationPort);
    panel.findChild<QCheckBox*>("previewStreamCertificateTerms")->setChecked(true); ca.certificateDays = 1;
    panel.findChild<QPushButton*>("previewStreamRequestCertificate")->click();
    std::fputs("ACME live manual renewal started\n", stderr);
    require(panelAcme->busy() && spin([&] { return !panelAcme->busy(); }), "manual renewal through panel");
    require(panel.findChild<QLabel*>("previewStreamCertificateJobStatus")->text().contains("正规证书已申请"), "manual renewal successful");
    require(streaming.isEncrypted() && streaming.state() == QAbstractSocket::ConnectedState && panel.port() != 0, "manual renewal does not disconnect live viewer");
    ca.certificateDays = 7; ca.storage = "previewStream/acme/production/";
    panel.findChild<QCheckBox*>("previewStreamCertificateRenew")->setChecked(true);
    QMetaObject::invokeMethod(panel.findChild<QTimer*>("previewStreamCertificateTimer"), "timeout");
    std::fputs("ACME live automatic renewal started\n", stderr);
    require(panelAcme->busy() && spin([&] { return !panelAcme->busy(); }), "automatic renewal near expiry");
    require(PreviewAcmeClient::savedExpiry(host) > QDateTime::currentDateTimeUtc().addDays(6), "automatic renewal installs later expiry");
    require(streaming.isEncrypted() && streaming.state() == QAbstractSocket::ConnectedState, "automatic renewal preserves existing viewer/session");
    frames.clear(); require(spin([&] { frames += streaming.readAll(); return frames.contains("image/jpeg"); }), "MJPEG continues after certificate replacement");
    QSslSocket renewedViewer; renewedViewer.setSslConfiguration(viewerConfig); renewedViewer.setPeerVerifyName(host);
    renewedViewer.connectToHostEncrypted("127.0.0.1", panel.port()); require(spin([&] { return renewedViewer.isEncrypted(); }), "new viewer trusted TLS after renewal");
    require(renewedViewer.peerCertificate().serialNumber() != oldSerial, "new TLS connection receives renewed certificate");
    renewedViewer.abort(); streaming.abort(); panel.stop();
    std::fputs("ACME renewed streams stopped\n", stderr);
    QSettings{}.setValue("previewStream/publicHost", "203.0.113.26");
    PreviewStreamPanel missing; require(!missing.start(0), "trusted mode never silently falls back to self-signed");
    require(missing.findChild<QLabel*>("previewStreamStatus")->text().contains("正规证书"), "missing cert actionable message");
    panel.findChild<QComboBox*>("previewStreamCertificateMode")->setCurrentIndex(1);
    panel.findChild<QCheckBox*>("previewStreamCertificateTerms")->setChecked(true);
    panel.findChild<QCheckBox*>("previewStreamCertificateRenew")->setChecked(false);
    PreviewStreamPanel restored;
    require(restored.findChild<QComboBox*>("previewStreamCertificateMode")->currentData().toBool() &&
        restored.findChild<QCheckBox*>("previewStreamCertificateTerms")->isChecked() &&
        !restored.findChild<QCheckBox*>("previewStreamCertificateRenew")->isChecked(), "certificate user settings persist");
    ca.certificateHost = "live.example.test";
    std::fputs("ACME domain test starting\n", stderr);
    run(ca, false, true);
    const auto domainIdentity = PreviewAcmeClient::loadIdentity(ca.certificateHost, &error);
    require(domainIdentity.valid() && domainIdentity.certificate.subjectAlternativeNames().values(QSsl::DnsEntry).contains(ca.certificateHost),
            "domain ACME issuance / DNS SAN / identity persistence failed");
    require(!PreviewAcmeClient::loadIdentity(host, &error).valid(), "domain certificate accepted for previous IP address");
}
}
int main(int argc, char** argv) {
    QApplication application(argc, argv); QTemporaryDir settings;
    QCoreApplication::setOrganizationName("PlanetCaptureAcmeIsolatedTests"); QCoreApplication::setApplicationName("tests");
    QSettings::setDefaultFormat(QSettings::IniFormat); QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    initializePreviewTls();
    try { tests(); std::puts("PASS: ACME signed workflow, HTTP01, trusted chain, staging isolation, renewal, cancellation, cooldown, preview auth"); return 0; }
    catch (const std::exception& error) { std::fprintf(stderr, "FAIL: %s\n", error.what()); return 1; }
}
