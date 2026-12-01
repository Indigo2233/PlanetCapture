#include "remote_control_server.hpp"

#include <QHostAddress>
#include <QJsonDocument>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>

namespace planetcapture::ui {

RemoteControlServer::RemoteControlServer(QObject* parent)
    : QObject(parent), server_(new QTcpServer(this))
{
    connect(server_, &QTcpServer::newConnection, this, [this] { acceptConnections(); });
}

RemoteControlServer::~RemoteControlServer()
{
    stop();
}

void RemoteControlServer::setStatusProvider(StatusProvider provider)
{
    statusProvider_ = std::move(provider);
}

void RemoteControlServer::setStartCaptureCommand(Command command)
{
    startCapture_ = std::move(command);
}

void RemoteControlServer::setStopCaptureCommand(Command command)
{
    stopCapture_ = std::move(command);
}

void RemoteControlServer::setAutomationHandler(AutomationHandler handler, QString token)
{
    automationHandler_ = std::move(handler);
    automationToken_ = std::move(token);
}

bool RemoteControlServer::start(quint16 requestedPort)
{
    if (server_->isListening()) {
        return true;
    }
    return server_->listen(QHostAddress::LocalHost, requestedPort);
}

void RemoteControlServer::stop() noexcept
{
    server_->close();
}

bool RemoteControlServer::isRunning() const noexcept
{
    return server_->isListening();
}

quint16 RemoteControlServer::port() const noexcept
{
    return server_->serverPort();
}

QString RemoteControlServer::lastError() const
{
    return server_->errorString();
}

void RemoteControlServer::acceptConnections()
{
    while (server_->hasPendingConnections()) {
        auto* socket = server_->nextPendingConnection();
        QTimer::singleShot(10'000, socket, [socket] { socket->disconnectFromHost(); });
        connect(socket, &QTcpSocket::readyRead, this, [this, socket] {
            handleRequest(socket);
        });
        connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
    }
}

void RemoteControlServer::handleRequest(QTcpSocket* socket)
{
    constexpr qint64 kMaximumHeaderBytes = 16 * 1024;
    constexpr qint64 kMaximumRequestBytes = 64 * 1024;
    if (socket->property("handled").toBool()) {
        return;
    }
    if (socket->bytesAvailable() > kMaximumRequestBytes) {
        socket->setProperty("handled", true);
        socket->readAll();
        sendJson(socket, 400, {{QStringLiteral("ok"), false},
                               {QStringLiteral("error"),
                                QStringLiteral("Request is too large")}});
        return;
    }
    const QByteArray request = socket->peek(socket->bytesAvailable());
    if (!request.contains("\r\n\r\n")) {
        if (socket->bytesAvailable() > kMaximumHeaderBytes) {
            socket->setProperty("handled", true);
            socket->readAll();
            sendJson(socket, 400, {{QStringLiteral("ok"), false},
                                   {QStringLiteral("error"),
                                    QStringLiteral("Request headers are too large")}});
        }
        return;
    }
    if (request.indexOf("\r\n\r\n") + 4 > kMaximumHeaderBytes) {
        socket->setProperty("handled", true);
        socket->readAll();
        sendJson(socket, 400, {{QStringLiteral("ok"), false},
                               {QStringLiteral("error"),
                                QStringLiteral("Request headers are too large")}});
        return;
    }
    const auto lineEnd = request.indexOf("\r\n");
    const auto parts = request.left(lineEnd).split(' ');
    if (parts.size() < 2) {
        sendJson(socket, 400, {{QStringLiteral("ok"), false},
                               {QStringLiteral("error"), QStringLiteral("Malformed request")}});
        return;
    }
    const QByteArray method = parts[0];
    const QByteArray path = parts[1].split('?').front();
    QHash<QByteArray, QByteArray> headers;
    const auto headerEnd = request.indexOf("\r\n\r\n");
    for (auto line : request.left(headerEnd).split('\n').mid(1)) {
        const auto colon = line.indexOf(':');
        if (colon < 1) continue;
        const auto key = line.left(colon).trimmed().toLower();
        if (headers.contains(key)) {
            socket->setProperty("handled", true);
            sendJson(socket, 400, {{"ok", false}, {"error", "Duplicate header"}});
            return;
        }
        headers.insert(key, line.mid(colon + 1).trimmed());
    }
    bool lengthOk = true;
    const qint64 contentLength = headers.contains("content-length")
        ? headers.value("content-length").toLongLong(&lengthOk) : 0;
    if (!lengthOk || contentLength < 0 || contentLength + headerEnd + 4 > kMaximumRequestBytes ||
        headers.contains("transfer-encoding")) {
        socket->setProperty("handled", true);
        sendJson(socket, 400, {{"ok", false}, {"error", "Invalid request length"}});
        return;
    }
    if (request.size() < headerEnd + 4 + contentLength) return;
    socket->setProperty("handled", true);
    socket->readAll();
    if (path.startsWith("/api/v1/automation/")) {
        if (automationToken_.isEmpty() ||
            headers.value("x-planetcapture-token") != automationToken_.toUtf8() ||
            headers.contains("origin") || headers.contains("sec-fetch-site")) {
            sendJson(socket, 403, {{"ok", false}, {"error", "Start PlanetCapture from QuickStart to enable authenticated automation"}});
            return;
        }
        const auto route = QString::fromUtf8(path.mid(19));
        const bool read = method == "GET" && (route == "catalog" || route == "job");
        const bool write = method == "POST" && route == "run";
        if (!read && !write) {
            sendJson(socket, 404, {{"ok", false}, {"error", "Unknown automation endpoint"}});
            return;
        }
        QJsonObject body;
        if (write) {
            QJsonParseError error;
            const auto document = QJsonDocument::fromJson(request.mid(headerEnd + 4, contentLength), &error);
            if (!headers.value("content-type").startsWith("application/json") ||
                error.error != QJsonParseError::NoError || !document.isObject()) {
                sendJson(socket, 400, {{"ok", false}, {"error", "Expected a JSON object"}});
                return;
            }
            body = document.object();
        }
        auto response = automationHandler_ ? automationHandler_(route, body)
            : QJsonObject{{"ok", false}, {"error", "Automation unavailable"}};
        sendJson(socket, response.value("ok").toBool() ? 200 : 409, response);
        return;
    }
    if (method == "GET" && path == "/api/v1/status") {
        QJsonObject response = statusProvider_ ? statusProvider_() : QJsonObject{};
        response.insert(QStringLiteral("ok"), true);
        sendJson(socket, 200, response);
        return;
    }

    Command* command = nullptr;
    if (method == "POST" && path == "/api/v1/capture/start") {
        command = &startCapture_;
    } else if (method == "POST" && path == "/api/v1/capture/stop") {
        command = &stopCapture_;
    }
    if (!command) {
        sendJson(socket, 404, {{QStringLiteral("ok"), false},
                               {QStringLiteral("error"), QStringLiteral("Unknown endpoint")}});
        return;
    }
    if (!*command) {
        sendJson(socket, 503, {{QStringLiteral("ok"), false},
                               {QStringLiteral("error"), QStringLiteral("Command unavailable")}});
        return;
    }
    const auto [ok, message] = (*command)();
    sendJson(socket, ok ? 200 : 409,
             {{QStringLiteral("ok"), ok}, {QStringLiteral("message"), message}});
}

void RemoteControlServer::sendJson(QTcpSocket* socket, int status, const QJsonObject& body)
{
    const QByteArray payload = QJsonDocument(body).toJson(QJsonDocument::Compact);
    const QByteArray reason = status == 200 ? "OK" : status == 400 ? "Bad Request" :
                              status == 403 ? "Forbidden" : status == 404 ? "Not Found" : status == 409 ? "Conflict" :
                              "Service Unavailable";
    QByteArray response = "HTTP/1.1 " + QByteArray::number(status) + " " + reason + "\r\n";
    response += "Content-Type: application/json; charset=utf-8\r\n";
    response += "Cache-Control: no-store\r\n";
    response += "X-Content-Type-Options: nosniff\r\n";
    response += "Content-Length: " + QByteArray::number(payload.size()) + "\r\n";
    response += "Connection: close\r\n\r\n";
    response += payload;
    socket->write(response);
    socket->disconnectFromHost();
}

} // namespace planetcapture::ui
