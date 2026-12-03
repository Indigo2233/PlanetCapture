#include "plate_solve_input.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QImageReader>
#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace planetcapture::ui {
namespace {
QString bundle() { return QCoreApplication::applicationDirPath() + "/astap"; }
QString installedCli() { return QStringLiteral("C:/astap/astap_cli.exe"); }
bool hasTile(const QString& dir, const QString& prefix)
{
    return QFileInfo::exists(dir + '/' + prefix + "_0101.1476");
}

QHash<QByteArray, double> imageHeader(const QString& path)
{
    QHash<QByteArray, double> values;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || !file.peek(9).startsWith("SIMPLE  =")) return values;
    // Read FITS primary header blocks only, including cameras with long headers.
    for (int block = 0; block < 1024; ++block) {
        const auto bytes = file.read(2880);
        if (bytes.size() != 2880) break;
        for (int pos = 0; pos < bytes.size(); pos += 80) {
            const auto key = bytes.mid(pos, 8).trimmed();
            if (key == "END") return values;
            if (bytes[pos + 8] != '=') continue;
            auto value = bytes.mid(pos + 10, 70).split('/').first().trimmed();
            bool ok{};
            const double number = value.replace('D', 'E').toDouble(&ok);
            if (ok && std::isfinite(number)) values.insert(key, number);
        }
    }
    return {};
}
}

SolverImageGeometry solverImageGeometry(const QString& path, const SolverOptics& optics)
{
    SolverImageGeometry result;
    const auto keys = imageHeader(path);
    const auto axisSize = [&](const char* key) {
        const double n = keys.value(key);
        return n > 0 && n <= std::numeric_limits<int>::max() ? static_cast<int>(n) : 0;
    };
    result.size = QSize(axisSize("NAXIS1"), axisSize("NAXIS2"));
    if (result.size.isEmpty()) result.size = QImageReader(path).size();
    if (result.size.isEmpty()) result.size = QSize(optics.width, optics.height);
    const auto focal = keys.value("FOCALLEN") > 0 ? keys.value("FOCALLEN") : optics.focalMm;
    auto scale = [&](const char* axisPitch, const char* axisBin) {
        if (keys.value("SECPIX") > 0) return keys.value("SECPIX");
        // FITS X/YPIXSZ describe the sampled pixels. Apply binning only to native sensor pitch.
        const double pitch = keys.value(axisPitch) > 0 ? keys.value(axisPitch)
            : optics.nativePitchUm * (keys.value(axisBin) > 0 ? keys.value(axisBin) : std::max(1u, optics.bin));
        return focal > 0 ? 206.264806247 * pitch / focal : 0.;
    };
    result.scaleX = scale("XPIXSZ", "XBINNING");
    result.scaleY = scale("YPIXSZ", "YBINNING");
    const auto field = [](int pixels, double arcsec) {
        constexpr double deg = 180. / std::numbers::pi;
        return pixels > 0 ? 2 * deg * std::atan(pixels * arcsec / (7200 * deg)) : 0.;
    };
    result.widthDegrees = field(result.size.width(), result.scaleX);
    result.heightDegrees = field(result.size.height(), result.scaleY);
    return result;
}

QString defaultAstapExecutable()
{
    const auto bundled = bundle() + "/astap_cli.exe";
    return QFileInfo::exists(bundled) ? bundled : installedCli();
}

QString automaticAstapCatalog(const QString& executable, const SolverImageGeometry& image)
{
    const auto shorter = std::min(image.widthDegrees, image.heightDegrees);
    const bool narrow = shorter > 0 && shorter < 0.6;
    const auto local = QFileInfo(executable).absolutePath();
    if (narrow) {
        if (hasTile(bundle() + "/D80", "d80")) return bundle() + "/D80";
        if (hasTile(local + "/D80", "d80")) return local + "/D80";
    }
    // An external installation retains ASTAP's native database discovery.
    if (QDir(local) == QDir(bundle()) && hasTile(bundle() + "/D05", "d05")) return bundle() + "/D05";
    return {};
}

QString defaultSparseCatalog(const QString& executable)
{
    const auto local = QFileInfo(executable).absolutePath();
    for (const auto& dir : {local, QFileInfo(installedCli()).absolutePath()}) {
        for (const auto& prefix : {"h18", "d80", "d50", "d20", "d05", "h17"}) {
            if (hasTile(dir, prefix)) return dir;
        }
    }
    return hasTile(bundle() + "/D80", "d80") ? bundle() + "/D80" : local;
}
} // namespace planetcapture::ui
