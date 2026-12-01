#pragma once
#include "preview_access_security.hpp"
#include <QObject>
#include <QJsonObject>
#include <QDateTime>
#include <QPointer>
#include <QSslConfiguration>
#include <QUrl>
#include <functional>
class QTcpServer; class QTcpSocket; class QTimer; class QNetworkAccessManager; class QNetworkReply;

namespace planetcapture::ui {
// A temporary HTTP-01 server: no login, preview, private key or device routes.
class PreviewHttp01Server final : public QObject {
public:
    explicit PreviewHttp01Server(QObject* parent = nullptr);
    bool start(quint16 port, const QString& host, QString* error);
    bool setChallenge(const QByteArray& token, const QByteArray& authorization);
    void stop();
    quint16 port() const;
private:
    QTcpServer* server_{};
    QList<QPointer<QTcpSocket>> connections_;
    QByteArray host_, path_, authorization_;
};

class PreviewAcmeClient final : public QObject {
public:
    explicit PreviewAcmeClient(QObject* parent = nullptr);
    ~PreviewAcmeClient() override;
    // Manual consent is required before creating an account, and again if terms change.
    // Staging certificates NEVER become a production preview identity.
    bool start(const QString& host, quint16 validationPort, bool staging, bool manualConsent);
    void cancel();
    bool busy() const { return busy_; }
    std::function<void(const QString&)> onProgress;
    std::function<void(bool, const QString&)> onFinished;
    static PreviewTlsIdentity loadIdentity(const QString& host, QString* error);
    static QDateTime savedExpiry(const QString& host);
    static QDateTime retryAfter(bool staging = false);
#ifdef PLANETCAPTURE_ACME_TESTING
    void setTestEndpoint(const QUrl& directory, const QSslConfiguration& configuration);
#endif
private:
    struct Response { int status{}; QByteArray body, location, nonce, retry; };
    using Handler = std::function<void(const Response&)>;
    void request(const QUrl& url, const QByteArray& method, const QByteArray& body, Handler handler);
    void post(const QUrl& url, const QByteArray& payload, bool accountJwk, Handler handler, int retry = 0);
    void directory(); void account(); void order(); void authorization(); void pollAuthorization();
    void pollOrder(bool finalize); void download(const QUrl& url);
    void finish(bool okay, const QString& text);
    void problem(const Response& response, const QString& step);
    void progress(const QString& text);
    bool safeUrl(const QUrl& url) const;
    void later(const Response& response, std::function<void()> callback);
    QNetworkAccessManager* network_{};
    PreviewHttp01Server* validation_{};
    QTimer* deadline_{};
    QPointer<QNetworkReply> reply_;
    bool busy_{}, staging_{}, consent_{};
    quint64 generation_{};
    QString host_, storage_;
    QUrl directoryUrl_, nonceUrl_, accountUrl_, orderUrl_, authorizationUrl_, finalizeUrl_;
    QJsonObject directoryObject_, jwk_;
    QByteArray nonce_, csr_;
    QSslKey accountKey_, certificateKey_;
    QSslConfiguration networkTls_;
    QDateTime nextRetry_;
#ifdef PLANETCAPTURE_ACME_TESTING
    QUrl testEndpoint_;
#endif
};
} // namespace planetcapture::ui
