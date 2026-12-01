#include "horizons_parser.hpp"

#include <QByteArray>

#include <cmath>
#include <iostream>

int main()
{
    const QByteArray response = R"json({"signature":{"source":"NASA/JPL Horizons API"},"result":"Date_________JDUT, , , R.A._(ICRF), DEC_(ICRF), APmag,\n$$SOE\n2460000.500000000, , , 322.91471, -16.73644, -0.453,\n$$EOE\n"})json";
    const auto parsed = planetcapture::ui::parseHorizonsCoordinates(response);
    if (!parsed || std::abs(parsed->x() - 322.91471 / 15.0) > 1.0e-8 ||
        std::abs(parsed->y() + 16.73644) > 1.0e-8) {
        std::cerr << "failed to parse Horizons CSV columns with blank fields\n";
        return 1;
    }
    if (planetcapture::ui::parseHorizonsCoordinates(
            QByteArrayLiteral("{\"error\":\"bad command\"}"))) {
        std::cerr << "accepted an error response as coordinates\n";
        return 2;
    }
    return 0;
}
