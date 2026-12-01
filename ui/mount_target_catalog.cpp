#include "mount_target_catalog.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace planetcapture::ui {
namespace {

constexpr double radians(double degrees)
{
    return degrees * std::numbers::pi / 180.0;
}

constexpr double degrees(double radiansValue)
{
    return radiansValue * 180.0 / std::numbers::pi;
}

double wrapDegrees(double value)
{
    value = std::fmod(value, 360.0);
    return value < 0.0 ? value + 360.0 : value;
}

double julianDate(const QDateTime& utc)
{
    return 2440587.5 + static_cast<double>(utc.toUTC().toMSecsSinceEpoch()) / 86400000.0;
}

std::pair<double, double> sunCoordinates(const QDateTime& utc)
{
    const double days = julianDate(utc) - 2451545.0;
    const double meanLongitude = wrapDegrees(280.460 + 0.9856474 * days);
    const double anomaly = radians(wrapDegrees(357.528 + 0.9856003 * days));
    const double eclipticLongitude = radians(wrapDegrees(
        meanLongitude + 1.915 * std::sin(anomaly) + 0.020 * std::sin(2.0 * anomaly)));
    const double obliquity = radians(23.439 - 0.0000004 * days);
    const double ra = wrapDegrees(degrees(std::atan2(
        std::cos(obliquity) * std::sin(eclipticLongitude),
        std::cos(eclipticLongitude)))) / 15.0;
    const double dec = degrees(std::asin(
        std::sin(obliquity) * std::sin(eclipticLongitude)));
    return {ra, dec};
}

std::pair<double, double> precessJ2000(double raHours, double decDegrees,
                                       const QDateTime& utc)
{
    const double centuries = (julianDate(utc) - 2451545.0) / 36525.0;
    const double zeta = radians((2306.2181 * centuries + 0.30188 * centuries * centuries +
                                 0.017998 * centuries * centuries * centuries) / 3600.0);
    const double z = radians((2306.2181 * centuries + 1.09468 * centuries * centuries +
                              0.018203 * centuries * centuries * centuries) / 3600.0);
    const double theta = radians((2004.3109 * centuries - 0.42665 * centuries * centuries -
                                  0.041833 * centuries * centuries * centuries) / 3600.0);
    const double ra = radians(raHours * 15.0);
    const double dec = radians(decDegrees);
    const double a = std::cos(dec) * std::sin(ra + zeta);
    const double b = std::cos(theta) * std::cos(dec) * std::cos(ra + zeta) -
                     std::sin(theta) * std::sin(dec);
    const double c = std::sin(theta) * std::cos(dec) * std::cos(ra + zeta) +
                     std::cos(theta) * std::sin(dec);
    return {wrapDegrees(degrees(std::atan2(a, b) + z)) / 15.0,
            degrees(std::asin(std::clamp(c, -1.0, 1.0)))};
}

} // namespace

QVector<MountTarget> mountTargetCatalog(const QDateTime& utc, bool coordinatesOfDate)
{
    const auto sun = sunCoordinates(utc);
    QVector<MountTarget> targets{
        {QStringLiteral("SUN"), QObject::tr("太阳（动态坐标）"), sun.first, sun.second, true},
        {QStringLiteral("POLARIS"), QObject::tr("北极星"), 2.530301, 89.264109, false},
        {QStringLiteral("SIRIUS"), QObject::tr("天狼星"), 6.752481, -16.716116, false},
        {QStringLiteral("VEGA"), QObject::tr("织女星"), 18.615649, 38.783689, false},
        {QStringLiteral("BETELGEUSE"), QObject::tr("参宿四"), 5.919529, 7.407064, false},
        {QStringLiteral("RIGEL"), QObject::tr("参宿七"), 5.242298, -8.201640, false},
        {QStringLiteral("M31"), QObject::tr("M31 仙女座星系"), 0.712306, 41.269065, false},
        {QStringLiteral("M42"), QObject::tr("M42 猎户座大星云"), 5.588139, -5.391111, false},
        {QStringLiteral("M13"), QObject::tr("M13 武仙座球状星团"), 16.694896, 36.461319, false},
        {QStringLiteral("M45"), QObject::tr("M45 昴星团"), 3.790000, 24.116700, false},
    };
    if (coordinatesOfDate) {
        for (auto& target : targets) {
            if (target.id == QStringLiteral("SUN")) continue;
            const auto converted = precessJ2000(
                target.rightAscensionHours, target.declinationDegrees, utc);
            target.rightAscensionHours = converted.first;
            target.declinationDegrees = converted.second;
        }
    }
    return targets;
}

std::optional<MountTarget> findMountTarget(const QString& id, const QDateTime& utc,
                                           bool coordinatesOfDate)
{
    const auto targets = mountTargetCatalog(utc, coordinatesOfDate);
    const auto found = std::find_if(targets.cbegin(), targets.cend(), [&id](const auto& item) {
        return item.id.compare(id, Qt::CaseInsensitive) == 0;
    });
    if (found == targets.cend()) return std::nullopt;
    return *found;
}

} // namespace planetcapture::ui
