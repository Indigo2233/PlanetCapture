#include "lunar_feature_catalog.hpp"

#include <algorithm>
#include <iostream>
#include <map>

int main()
{
    using planetcapture::ui::LunarFeatureCatalog;
    const auto& features = LunarFeatureCatalog::features();
    if (features.size() != 9'087) {
        std::cerr << "unexpected lunar feature count: " << features.size() << '\n';
        return 1;
    }
    std::map<QString, int> typeCounts;
    std::size_t geometryCount = 0;
    for (const auto& feature : features) {
        ++typeCounts[feature.typeCode];
        if (!feature.boundaryParts.isEmpty()) ++geometryCount;
        if (feature.officialName.isEmpty() ||
            feature.longitudeDegrees < -180.0 ||
            feature.longitudeDegrees > 180.0 ||
            feature.latitudeDegrees < -90.0 ||
            feature.latitudeDegrees > 90.0) {
            std::cerr << "invalid catalogue record\n";
            return 2;
        }
    }
    if (typeCounts[QStringLiteral("AA")] < 1'600 ||
        typeCounts[QStringLiteral("SF")] < 7'000 ||
        typeCounts[QStringLiteral("ME")] < 20 ||
        typeCounts[QStringLiteral("MO")] < 50 ||
        typeCounts[QStringLiteral("RI")] < 100 ||
        geometryCount < 9'000) {
        std::cerr << "catalogue lost one or more terrain classes\n";
        return 3;
    }
    const auto tycho = std::find_if(
        features.cbegin(), features.cend(), [](const auto& feature) {
            return feature.officialName == QStringLiteral("Tycho");
        });
    if (tycho == features.cend() || tycho->chineseName != QStringLiteral("第谷") ||
        tycho->boundaryParts.isEmpty() ||
        LunarFeatureCatalog::localizedTypeName(tycho->typeCode).isEmpty()) {
        std::cerr << "major-feature aliases or selectable geometry missing\n";
        return 4;
    }
    if (LunarFeatureCatalog::typeColor(QStringLiteral("AA")) ==
        LunarFeatureCatalog::typeColor(QStringLiteral("ME"))) {
        std::cerr << "terrain type colours are not distinct\n";
        return 5;
    }
    return 0;
}
