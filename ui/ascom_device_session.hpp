#pragma once

#include "ascom_device_client.hpp"
#include "phd2_protocol.hpp"
#include "planetcapture/automation/device_action_state.hpp"

#include <QByteArray>
#include <QHash>
#include <QJsonValue>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QVariant>
#include <QVector>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>

class QObject;
class QTcpSocket;

namespace planetcapture::ui {

struct DeviceCompletionCondition {
    QString member;
    QVariant expected;
    double tolerance{};
};

std::pair<DeviceCompletionCondition, int> deviceMethodCompletion(
    const QString& type, const QString& member, const QVariantList& arguments);

struct DeviceQuery {
    QString key;
    QString member;
    QVariantList arguments;
    bool method{};
};

struct DeviceQuerySnapshot {
    QHash<QString, QVariant> values;
    QHash<QString, QString> errors;
};

struct MountAxisRateSnapshot {
    QVector<AscomAxisRate> primary;
    QVector<AscomAxisRate> secondary;
    bool canMovePrimary{};
    bool canMoveSecondary{};
    QString error;
};

class AscomDeviceSession final {
public:
    AscomDeviceSession(QString title, QString ascomDeviceType,
                       QString operationType, int instanceIndex, quint16 phd2Port = 4400);
    ~AscomDeviceSession();

    AscomDeviceSession(const AscomDeviceSession&) = delete;
    AscomDeviceSession& operator=(const AscomDeviceSession&) = delete;

    void selectBackend(const QString& kind, const QString& progId);
    bool showSetupDialog(QString* error = nullptr);
    bool setConnected(bool connected, QString* error = nullptr);
    void setConnectedAsync(bool connected, QObject* context,
                           std::function<void(bool, const QString&)> completion);
    [[nodiscard]] bool connected() const noexcept;
    const Phd2ProtocolState* pollPhd2State(QString* error);
    void requestPhd2Async(const QString& method, const QJsonValue& parameters, QObject* context,
                          std::function<void(QJsonValue, QString)> completion);

    bool read(const QString& member, QVariant* value, QString* error = nullptr);
    void readAsync(const QString& member, QObject* context,
                   std::function<void(bool, const QVariant&, const QString&)> completion);
    void queryAsync(const QVector<DeviceQuery>& queries, QObject* context,
                    std::function<void(const DeviceQuerySnapshot&)> completion);
    void queryMountAxisRatesAsync(
        QObject* context,
        std::function<void(const MountAxisRateSnapshot&)> completion);
    void moveAxisForAsync(int axis, double degreesPerSecond, int milliseconds,
                         QObject* context,
                         std::function<void(bool, const QString&)> completion);
    bool write(const QString& member, const QVariant& value, QString* error = nullptr);
    bool invoke(const QString& member, const QVariantList& arguments = {},
                QVariant* result = nullptr, QString* error = nullptr);
    void invokeAsync(const QString& member, const QVariantList& arguments,
                     QObject* context,
                     std::function<void(bool, const QString&)> completion,
                     DeviceCompletionCondition condition = {},
                     int timeoutMilliseconds = 30'000);
    void invokeEmergencyAsync(
        const QString& member, const QVariantList& arguments, QObject* context,
        std::function<void(bool, const QString&)> completion);
    void writeAsync(const QString& member, const QVariant& value,
                    QObject* context,
                    std::function<void(bool, const QString&)> completion,
                    DeviceCompletionCondition condition = {},
                    int timeoutMilliseconds = 30'000);

    [[nodiscard]] QString title() const;
    [[nodiscard]] QString ascomDeviceType() const;
    [[nodiscard]] QString operationType() const;
    [[nodiscard]] QString backendKind() const;
    [[nodiscard]] QString progId() const;
    [[nodiscard]] int instanceIndex() const noexcept;
    [[nodiscard]] quint64 revision() const noexcept;
    [[nodiscard]] bool busy() const noexcept;
    [[nodiscard]] DeviceActionSnapshot actionSnapshot() const;
    bool refreshActionTimeout();
    [[nodiscard]] static bool phd2Available(int timeoutMilliseconds = 120);

private:
    struct WorkerResult {
        bool success{};
        QVariant value;
        QString error;
    };

    struct PendingInterrupt {
        QString member;
        QVariantList arguments;
        QPointer<QObject> context;
        std::function<void(bool, const QString&)> completion;
    };

    using AscomOperation = std::function<WorkerResult(AscomDeviceClient&)>;

    WorkerResult executeAscom(const QString& progId,
                              const AscomOperation& operation);
    bool processPendingInterrupt(AscomDeviceClient& client,
                                 std::uint64_t interruptedActionId,
                                 QString* actionError = nullptr);
    void enqueueWorker(std::function<void()> task);
    void workerLoop(std::stop_token stopToken);
    bool invokePhd2(const QString& member, const QVariantList& arguments,
                    QVariant* result, QString* error);
    bool sendPhd2Request(const QString& method, const QJsonValue& parameters,
                         QJsonValue* result, QString* error,
                         int timeoutMilliseconds = 1500);
    bool processPhd2Messages(int waitMilliseconds, QString* error);
    [[nodiscard]] QString phd2StateText() const;
    [[nodiscard]] QString phd2SettleText() const;
    [[nodiscard]] bool isKnownUnsupported(const QString& operation,
                                          const QString& member) const;
    void rememberUnsupported(const QString& operation, const QString& member,
                             const QString& error);
    [[nodiscard]] bool isPollingBackedOff(const QString& operation,
                                          const QString& member,
                                          QString* reason = nullptr) const;
    void notePollingResult(const QString& operation, const QString& member,
                           bool success, const QString& error);
    void loadCapabilityCache();
    void recordCapability(const QString& operation, const QString& member,
                          bool supported, qint64 elapsedMilliseconds,
                          const QString& error = {});
    void initializeSimulator();
    bool simulatorRead(const QString& member, QVariant* value, QString* error);
    bool simulatorWrite(const QString& member, const QVariant& value, QString* error);
    bool simulatorInvoke(const QString& member, const QVariantList& arguments,
                         QVariant* result, QString* error);
    void logOperation(const char* action, const QString& member, bool success,
                      const QString& error = {}) const;

    QString title_;
    QString ascomDeviceType_;
    QString operationType_;
    QString backendKind_{QStringLiteral("none")};
    QString progId_;
    int instanceIndex_{};
    quint16 phd2Port_{4400};
    bool connected_{};
    std::atomic_uint64_t revision_{};
    std::atomic_bool workerBusy_{};
    std::shared_ptr<std::atomic_bool> boundedAxisCancel_;
    std::mutex interruptMutex_;
    std::optional<PendingInterrupt> pendingInterrupt_;
    std::jthread workerThread_;
    std::mutex workerMutex_;
    std::condition_variable_any workerCondition_;
    std::deque<std::function<void()>> workerQueue_;
    std::unique_ptr<AscomDeviceClient> workerAscom_;
    QString workerProgId_;
    std::unique_ptr<QTcpSocket> phd2_;
    quint64 phd2RequestId_{};
    quint64 connectionRequestId_{};
    QByteArray phd2ReadBuffer_;
    QHash<quint64, QJsonObject> phd2Responses_;
    Phd2ProtocolState phd2State_;
    DeviceActionStateMachine actionState_;
    QSet<QString> unsupportedMembers_;
    QHash<QString, int> pollingFailureCounts_;
    QHash<QString, qint64> pollingRetryAfterUtcMs_;
    QHash<QString, qint64> capabilityLastRecordedUtcMs_;
    mutable std::mutex capabilityMutex_;
    QHash<QString, QVariant> simulatorValues_;
    QVector<bool> simulatorSwitches_;
    QStringList simulatorSwitchNames_;
};

} // namespace planetcapture::ui
