#pragma once

#include <QColor>
#include <QPointF>
#include <QString>
#include <QVector>

#include <vector>

namespace planetcapture::ui {

struct LunarFeatureRecord {
    QString officialName;
    QString chineseName;
    QString typeCode;
    QString typeDescription;
    QString origin;
    QString approval;
    QString approvalDate;
    QString quadrangle;
    QString sourceUrl;
    double longitudeDegrees{};
    double latitudeDegrees{};
    double diameterKilometers{};
    QVector<QVector<QPointF>> boundaryParts;

    [[nodiscard]] QString displayName() const;
};

class LunarFeatureCatalog final {
public:
    [[nodiscard]] static const std::vector<LunarFeatureRecord>& features();
    [[nodiscard]] static QString localizedTypeName(const QString& typeCode);
    [[nodiscard]] static QColor typeColor(const QString& typeCode);
    [[nodiscard]] static double rankingWeight(const QString& typeCode);
};

}  // namespace planetcapture::ui
