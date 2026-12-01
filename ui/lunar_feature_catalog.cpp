#include "lunar_feature_catalog.hpp"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>
#include <utility>

namespace planetcapture::ui {
namespace {

std::vector<LunarFeatureRecord> loadCatalog()
{
    QFile file(QStringLiteral(":/data/lunar_features.json"));
    if (!file.open(QIODevice::ReadOnly)) return {};
    const auto document = QJsonDocument::fromJson(file.readAll());
    if (!document.isObject()) return {};
    const auto encodedFeatures = document.object().value(
        QStringLiteral("features")).toArray();
    std::vector<LunarFeatureRecord> records;
    records.reserve(static_cast<std::size_t>(encodedFeatures.size()));
    for (const auto& encodedFeature : encodedFeatures) {
        const auto object = encodedFeature.toObject();
        LunarFeatureRecord record;
        record.officialName = object.value(QStringLiteral("n")).toString();
        record.chineseName = object.value(QStringLiteral("c")).toString();
        record.typeCode = object.value(QStringLiteral("t")).toString();
        record.typeDescription = object.value(QStringLiteral("td")).toString();
        record.longitudeDegrees = object.value(QStringLiteral("x")).toDouble();
        record.latitudeDegrees = object.value(QStringLiteral("y")).toDouble();
        record.diameterKilometers = object.value(QStringLiteral("d")).toDouble();
        record.origin = object.value(QStringLiteral("o")).toString();
        record.approval = object.value(QStringLiteral("a")).toString();
        record.approvalDate = object.value(QStringLiteral("ad")).toString();
        record.quadrangle = object.value(QStringLiteral("q")).toString();
        record.sourceUrl = object.value(QStringLiteral("u")).toString();
        const auto encodedParts = object.value(QStringLiteral("g")).toArray();
        record.boundaryParts.reserve(encodedParts.size());
        for (const auto& encodedPart : encodedParts) {
            const auto encodedPoints = encodedPart.toArray();
            QVector<QPointF> points;
            points.reserve(encodedPoints.size());
            for (const auto& encodedPoint : encodedPoints) {
                const auto coordinates = encodedPoint.toArray();
                if (coordinates.size() >= 2) {
                    points.push_back(QPointF(coordinates.at(0).toDouble(),
                                             coordinates.at(1).toDouble()));
                }
            }
            if (points.size() > 1) record.boundaryParts.push_back(std::move(points));
        }
        if (!record.officialName.isEmpty()) records.push_back(std::move(record));
    }
    return records;
}

}  // namespace

QString LunarFeatureRecord::displayName() const
{
    return chineseName.isEmpty()
        ? officialName
        : QStringLiteral("%1 · %2").arg(chineseName, officialName);
}

const std::vector<LunarFeatureRecord>& LunarFeatureCatalog::features()
{
    static const std::vector<LunarFeatureRecord> catalog = loadCatalog();
    return catalog;
}

QString LunarFeatureCatalog::localizedTypeName(const QString& typeCode)
{
    if (typeCode == QStringLiteral("AA")) return QStringLiteral("环形山");
    if (typeCode == QStringLiteral("SF")) return QStringLiteral("附属环形山");
    if (typeCode == QStringLiteral("ME")) return QStringLiteral("月海");
    if (typeCode == QStringLiteral("OC")) return QStringLiteral("月洋");
    if (typeCode == QStringLiteral("LC")) return QStringLiteral("月湖");
    if (typeCode == QStringLiteral("SI")) return QStringLiteral("月湾");
    if (typeCode == QStringLiteral("PA")) return QStringLiteral("月沼");
    if (typeCode == QStringLiteral("MO")) return QStringLiteral("山／山脉");
    if (typeCode == QStringLiteral("RI")) return QStringLiteral("月溪");
    if (typeCode == QStringLiteral("VA")) return QStringLiteral("月谷");
    if (typeCode == QStringLiteral("DO")) return QStringLiteral("皱脊");
    if (typeCode == QStringLiteral("RU")) return QStringLiteral("月壁／峭壁");
    if (typeCode == QStringLiteral("PR")) return QStringLiteral("月岬");
    if (typeCode == QStringLiteral("CA")) return QStringLiteral("链坑");
    if (typeCode == QStringLiteral("PL")) return QStringLiteral("平原");
    if (typeCode == QStringLiteral("ST")) return QStringLiteral("着陆点");
    if (typeCode == QStringLiteral("LF")) return QStringLiteral("宇航员命名特征");
    if (typeCode == QStringLiteral("AL")) return QStringLiteral("反照率特征");
    return QStringLiteral("其他地貌");
}

QColor LunarFeatureCatalog::typeColor(const QString& typeCode)
{
    if (typeCode == QStringLiteral("AA")) return QColor(QStringLiteral("#ffbd68"));
    if (typeCode == QStringLiteral("SF")) return QColor(QStringLiteral("#d99b58"));
    if (typeCode == QStringLiteral("ME") || typeCode == QStringLiteral("OC") ||
        typeCode == QStringLiteral("LC") || typeCode == QStringLiteral("SI") ||
        typeCode == QStringLiteral("PA")) return QColor(QStringLiteral("#65baff"));
    if (typeCode == QStringLiteral("MO")) return QColor(QStringLiteral("#75df91"));
    if (typeCode == QStringLiteral("RI") || typeCode == QStringLiteral("VA"))
        return QColor(QStringLiteral("#48d5cf"));
    if (typeCode == QStringLiteral("DO") || typeCode == QStringLiteral("RU") ||
        typeCode == QStringLiteral("PR")) return QColor(QStringLiteral("#c895ff"));
    if (typeCode == QStringLiteral("CA")) return QColor(QStringLiteral("#ff876d"));
    if (typeCode == QStringLiteral("ST") || typeCode == QStringLiteral("LF"))
        return QColor(QStringLiteral("#f3e76b"));
    return QColor(QStringLiteral("#d8dde3"));
}

double LunarFeatureCatalog::rankingWeight(const QString& typeCode)
{
    if (typeCode == QStringLiteral("ME") || typeCode == QStringLiteral("OC") ||
        typeCode == QStringLiteral("MO") || typeCode == QStringLiteral("RI") ||
        typeCode == QStringLiteral("VA") || typeCode == QStringLiteral("DO") ||
        typeCode == QStringLiteral("RU")) return 1.35;
    if (typeCode == QStringLiteral("SF")) return 0.58;
    if (typeCode == QStringLiteral("ST") || typeCode == QStringLiteral("LF"))
        return 0.70;
    return 1.0;
}

}  // namespace planetcapture::ui
