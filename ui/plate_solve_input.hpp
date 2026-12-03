#pragma once

#include <QSize>
#include <QString>

namespace planetcapture::ui {

struct SolverOptics {
    double nativePitchUm{};
    double focalMm{};
    unsigned width{}, height{}, bin{1};
};

struct SolverImageGeometry {
    QSize size;
    double scaleX{}, scaleY{}; // arcseconds per output pixel
    double widthDegrees{}, heightDegrees{};
};

SolverImageGeometry solverImageGeometry(const QString& path, const SolverOptics& optics);
QString defaultAstapExecutable();
QString automaticAstapCatalog(const QString& executable, const SolverImageGeometry& image);
QString defaultSparseCatalog(const QString& executable);

} // namespace planetcapture::ui
