#include "plate_solve_replay.hpp"
#include "plate_solve_panel.hpp"

#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QSettings>
#include <QTimer>
#include <algorithm>

namespace planetcapture::ui {
int replayPlateSolve(const QString& manifest, const QString& report)
{
    QFile input(manifest);
    if (!input.open(QIODevice::ReadOnly)) return 2;
    const auto jobs = QJsonDocument::fromJson(input.readAll()).array();
    if (jobs.isEmpty()) return 2;
    QJsonArray results;
    for (const auto job : jobs) {
        const auto data = job.toObject();
        const auto path = data.value("image").toString();
        if (path.isEmpty() || !data.value("focalMm").isDouble() || !data.value("pitchUm").isDouble()) return 2;
        QSettings prefs;
        const QString group = QStringLiteral("replay");
        prefs.beginGroup(group);
        prefs.remove("");
        prefs.setValue("primary", data.value("sparse").toBool() ? int(PlateSolverKind::Sparse) : int(PlateSolverKind::Astap));
        prefs.setValue("sparseCatalog", data.value("sparseCatalog").toString());
        prefs.setValue("astapCatalog", data.value("astapCatalog").toString());
        prefs.setValue("fallbackEnabled", false);
        prefs.setValue("attempts", 1);
        prefs.setValue("radius", data.value("radius").toDouble(3));
        prefs.setValue("sparseRadius", data.value("radius").toDouble(3));
        prefs.setValue("raHint", data.value("raHours").toDouble());
        prefs.setValue("decHint", data.value("decDegrees").toDouble());
        prefs.endGroup();
        PlateSolvePanel panel(nullptr, group, false);
        panel.setOpticsProvider([&] {
            return SolverOptics{data.value("pitchUm").toDouble(), data.value("focalMm").toDouble(),
                unsigned(data.value("sensorWidth").toInt()), unsigned(data.value("sensorHeight").toInt()),
                unsigned(std::max(1, data.value("bin").toInt(1)))};
        });
        QJsonObject row{{"sample", data.value("sample")}};
        panel.setSolutionHandler([&](const PlateSolveResult& solution) {
            row["raDegrees"] = solution.rightAscensionHours * 15.;
            row["decDegrees"] = solution.declinationDegrees;
            row["scale"] = solution.pixelScaleArcseconds;
            row["stars"] = solution.matchedStars;
        });
        QEventLoop loop;
        QTimer::singleShot(0, &loop, [&] {
            panel.solveFile(path, [&](bool success, const QString& message) {
                row["solved"] = success;
                row["message"] = message;
                row["work"] = panel.solveDirectory();
                loop.quit();
            });
        });
        loop.exec();
        results.append(row);
    }
    QSaveFile output(report);
    const auto bytes = QJsonDocument(results).toJson();
    return output.open(QIODevice::WriteOnly) && output.write(bytes) == bytes.size() && output.commit() ? 0 : 3;
}
}
