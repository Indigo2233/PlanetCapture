#include "horizons_parser.hpp"

#include <QJsonDocument>
#include <QJsonObject>
#include <QStringList>

#include <algorithm>

namespace planetcapture::ui {

std::optional<QPointF> parseHorizonsCoordinates(const QByteArray& bytes)
{
    QJsonParseError parseError;
    const auto document = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        return std::nullopt;
    }
    const auto text = document.object().value(QStringLiteral("result")).toString();
    const int begin = text.indexOf(QStringLiteral("$$SOE"));
    const int end = text.indexOf(QStringLiteral("$$EOE"), begin + 5);
    if (begin < 0 || end < 0) return std::nullopt;

    QString header;
    const auto preambleLines = text.left(begin).split(QLatin1Char('\n'));
    for (auto iterator = preambleLines.crbegin(); iterator != preambleLines.crend();
         ++iterator) {
        if (iterator->contains(QStringLiteral("R.A."), Qt::CaseInsensitive) &&
            iterator->contains(QStringLiteral("DEC"), Qt::CaseInsensitive)) {
            header = *iterator;
            break;
        }
    }
    const auto headerFields = header.split(QLatin1Char(','), Qt::KeepEmptyParts);
    int raColumn = -1;
    int decColumn = -1;
    for (int column = 0; column < headerFields.size(); ++column) {
        const auto name = headerFields.at(column).trimmed();
        if (name.contains(QStringLiteral("R.A."), Qt::CaseInsensitive)) {
            raColumn = column;
        } else if (name.startsWith(QStringLiteral("DEC"), Qt::CaseInsensitive)) {
            decColumn = column;
        }
    }
    if (raColumn < 0 || decColumn < 0) return std::nullopt;

    const auto rows = text.mid(begin + 5, end - begin - 5)
                          .split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (const auto& rawRow : rows) {
        const auto fields = rawRow.split(QLatin1Char(','), Qt::KeepEmptyParts);
        if (fields.size() <= std::max(raColumn, decColumn)) continue;
        bool raOk = false;
        bool decOk = false;
        const double raDegrees = fields.at(raColumn).trimmed().toDouble(&raOk);
        const double decDegrees = fields.at(decColumn).trimmed().toDouble(&decOk);
        if (raOk && decOk && raDegrees >= 0.0 && raDegrees < 360.0 &&
            decDegrees >= -90.0 && decDegrees <= 90.0) {
            return QPointF(raDegrees / 15.0, decDegrees);
        }
    }
    return std::nullopt;
}

} // namespace planetcapture::ui
