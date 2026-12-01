#pragma once

#include <QDateTime>
#include <QString>
#include <QVector>

#include <optional>

namespace planetcapture::ui {

struct MountTarget {
    QString id;
    QString displayName;
    double rightAscensionHours{};
    double declinationDegrees{};
    bool solarWarning{};
};

[[nodiscard]] QVector<MountTarget> mountTargetCatalog(
    const QDateTime& utc = QDateTime::currentDateTimeUtc(), bool coordinatesOfDate = false);
[[nodiscard]] std::optional<MountTarget> findMountTarget(
    const QString& id, const QDateTime& utc = QDateTime::currentDateTimeUtc(),
    bool coordinatesOfDate = false);

} // namespace planetcapture::ui
