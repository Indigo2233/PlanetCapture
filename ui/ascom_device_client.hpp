#pragma once

#include <QString>
#include <QVariant>
#include <QVector>

#include <memory>

namespace planetcapture::ui {

struct AscomDriverInfo {
    QString progId;
    QString name;
};

struct AscomAxisRate {
    double minimum{};
    double maximum{};
};

class AscomDeviceClient final {
public:
    explicit AscomDeviceClient(QString progId);
    ~AscomDeviceClient();

    AscomDeviceClient(const AscomDeviceClient&) = delete;
    AscomDeviceClient& operator=(const AscomDeviceClient&) = delete;

    [[nodiscard]] static QVector<AscomDriverInfo>
    registeredDrivers(const QString& deviceType, QString* warning = nullptr);

    bool showSetupDialog(QString* error = nullptr);
    bool setConnected(bool connected, QString* error = nullptr);
    [[nodiscard]] bool isConnected(QString* error = nullptr);
    bool readProperty(const QString& name, QVariant* value, QString* error = nullptr);
    bool writeProperty(const QString& name, const QVariant& value,
                       QString* error = nullptr);
    bool invokeMethod(const QString& name, const QVariantList& arguments = {},
                      QVariant* result = nullptr, QString* error = nullptr);
    bool readAxisRates(int axis, QVector<AscomAxisRate>* rates,
                       QString* error = nullptr);
    [[nodiscard]] QString progId() const;

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace planetcapture::ui
