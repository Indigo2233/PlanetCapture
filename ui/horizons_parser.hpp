#pragma once

#include <QByteArray>
#include <QPointF>

#include <optional>

namespace planetcapture::ui {

// Parses the first observer-ephemeris row returned by the JPL Horizons JSON
// API. Column positions are derived from the CSV header because requested
// quantities insert optional/blank columns before RA and DEC.
[[nodiscard]] std::optional<QPointF> parseHorizonsCoordinates(
    const QByteArray& bytes);

} // namespace planetcapture::ui
