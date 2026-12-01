#pragma once

#include "planetcapture/core/camera_types.hpp"

#include <QCryptographicHash>
#include <QSettings>
#include <QString>

#include <algorithm>
#include <optional>

namespace planetcapture::ui {

inline QString normalizedCameraPersistenceKey(QString connectionKey)
{
    connectionKey = connectionKey.trimmed();
    const auto separator = connectionKey.indexOf(QLatin1Char('|'));
    if (separator < 0) return connectionKey;
    auto driver = connectionKey.left(separator).trimmed().toLower();
    const auto device = connectionKey.mid(separator + 1).trimmed();
    if (driver.contains(QStringLiteral("zwo"))) driver = QStringLiteral("zwo");
    else if (driver.contains(QStringLiteral("qhy"))) driver = QStringLiteral("qhy");
    else if (driver.contains(QStringLiteral("toup"))) driver = QStringLiteral("touptek");
    else if (driver.contains(QStringLiteral("sim"))) driver = QStringLiteral("simulator");
    else if (driver.contains(QStringLiteral("playback"))) driver = QStringLiteral("playback");
    return driver + QLatin1Char('|') + device;
}

inline QString cameraPreferenceGroup(const QString& connectionKey)
{
    const auto normalized = normalizedCameraPersistenceKey(connectionKey);
    const auto digest = QCryptographicHash::hash(
        normalized.toUtf8(), QCryptographicHash::Sha256).toHex();
    return QStringLiteral("cameraParameters/v1/") + QString::fromLatin1(digest);
}

inline void saveCameraSettings(const QString& connectionKey,
                               const CameraSettings& value)
{
    if (connectionKey.trimmed().isEmpty()) return;
    QSettings settings;
    settings.beginGroup(cameraPreferenceGroup(connectionKey));
    settings.setValue(QStringLiteral("deviceKey"),
                      normalizedCameraPersistenceKey(connectionKey));
    settings.setValue(QStringLiteral("settingsValid"), true);
    settings.setValue(QStringLiteral("exposureMicroseconds"),
                      static_cast<qlonglong>(value.exposureMicroseconds));
    settings.setValue(QStringLiteral("gain"), static_cast<qlonglong>(value.gain));
    settings.setValue(QStringLiteral("roiX"), value.roi.x);
    settings.setValue(QStringLiteral("roiY"), value.roi.y);
    settings.setValue(QStringLiteral("roiWidth"), value.roi.width);
    settings.setValue(QStringLiteral("roiHeight"), value.roi.height);
    settings.setValue(QStringLiteral("binning"), value.binning);
    settings.setValue(QStringLiteral("pixelFormat"),
                      static_cast<int>(value.pixelFormat));
    settings.setValue(QStringLiteral("requestedFramesPerSecond"),
                      value.requestedFramesPerSecond);
    settings.endGroup();
}

inline std::optional<CameraSettings> loadCameraSettings(
    const QString& connectionKey)
{
    if (connectionKey.trimmed().isEmpty()) return std::nullopt;
    QSettings settings;
    settings.beginGroup(cameraPreferenceGroup(connectionKey));
    if (!settings.value(QStringLiteral("settingsValid"), false).toBool() ||
        settings.value(QStringLiteral("deviceKey")).toString() !=
            normalizedCameraPersistenceKey(connectionKey)) {
        settings.endGroup();
        return std::nullopt;
    }
    CameraSettings value;
    value.exposureMicroseconds = settings.value(
        QStringLiteral("exposureMicroseconds"), 10'000).toLongLong();
    value.gain = settings.value(QStringLiteral("gain"), 100).toLongLong();
    value.roi.x = settings.value(QStringLiteral("roiX"), 0).toUInt();
    value.roi.y = settings.value(QStringLiteral("roiY"), 0).toUInt();
    value.roi.width = settings.value(QStringLiteral("roiWidth"), 640).toUInt();
    value.roi.height = settings.value(QStringLiteral("roiHeight"), 480).toUInt();
    value.binning = std::max(1U, settings.value(
        QStringLiteral("binning"), 1).toUInt());
    value.pixelFormat = static_cast<PixelFormat>(settings.value(
        QStringLiteral("pixelFormat"), static_cast<int>(PixelFormat::Mono8)).toInt());
    value.requestedFramesPerSecond = std::max(
        0.1, settings.value(QStringLiteral("requestedFramesPerSecond"), 30.0).toDouble());
    settings.endGroup();
    return value;
}

inline QString cameraControlPreferenceGroup(
    const QString& connectionKey, const QString& controlKey)
{
    const auto digest = QCryptographicHash::hash(
        controlKey.toUtf8(), QCryptographicHash::Sha256).toHex();
    return cameraPreferenceGroup(connectionKey) + QStringLiteral("/controls/") +
           QString::fromLatin1(digest);
}

inline void saveCameraControlValue(const QString& connectionKey,
                                   const QString& controlKey,
                                   const CameraControlValue& value)
{
    if (connectionKey.trimmed().isEmpty() || controlKey.isEmpty()) return;
    QSettings settings;
    settings.beginGroup(cameraControlPreferenceGroup(connectionKey, controlKey));
    settings.setValue(QStringLiteral("key"), controlKey);
    settings.setValue(QStringLiteral("valid"), true);
    settings.setValue(QStringLiteral("value"), static_cast<qlonglong>(value.value));
    settings.setValue(QStringLiteral("automatic"), value.automatic);
    settings.endGroup();
}

inline std::optional<CameraControlValue> loadCameraControlValue(
    const QString& connectionKey, const QString& controlKey, std::int32_t id)
{
    if (connectionKey.trimmed().isEmpty() || controlKey.isEmpty()) {
        return std::nullopt;
    }
    QSettings settings;
    settings.beginGroup(cameraControlPreferenceGroup(connectionKey, controlKey));
    if (!settings.value(QStringLiteral("valid"), false).toBool() ||
        settings.value(QStringLiteral("key")).toString() != controlKey) {
        settings.endGroup();
        return std::nullopt;
    }
    CameraControlValue value;
    value.id = id;
    value.value = settings.value(QStringLiteral("value"), 0).toLongLong();
    value.automatic = settings.value(QStringLiteral("automatic"), false).toBool();
    settings.endGroup();
    return value;
}

} // namespace planetcapture::ui
