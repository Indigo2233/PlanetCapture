#pragma once

#include <QJsonObject>
#include <QObject>
#include <QString>

#include <functional>
#include <utility>

class QTcpServer;
class QTcpSocket;

namespace planetcapture::ui {

class RemoteControlServer final : public QObject {
public:
    using StatusProvider = std::function<QJsonObject()>;
    using Command = std::function<std::pair<bool, QString>()>;
    using AutomationHandler = std::function<QJsonObject(const QString&, const QJsonObject&)>;

    explicit RemoteControlServer(QObject* parent = nullptr);
    ~RemoteControlServer() override;

    void setStatusProvider(StatusProvider provider);
    void setStartCaptureCommand(Command command);
    void setStopCaptureCommand(Command command);
    void setAutomationHandler(AutomationHandler handler, QString token);
    [[nodiscard]] bool start(quint16 port);
    void stop() noexcept;
    [[nodiscard]] bool isRunning() const noexcept;
    [[nodiscard]] quint16 port() const noexcept;
    [[nodiscard]] QString lastError() const;

private:
    void acceptConnections();
    void handleRequest(QTcpSocket* socket);
    void sendJson(QTcpSocket* socket, int status, const QJsonObject& body);

    QTcpServer* server_{};
    StatusProvider statusProvider_;
    Command startCapture_;
    Command stopCapture_;
    AutomationHandler automationHandler_;
    QString automationToken_;
};

} // namespace planetcapture::ui
