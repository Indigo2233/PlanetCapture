#include "catalog.hpp"
#include <array>
#include <cstdio>
#include <fstream>
#include <stdexcept>
#include <string>

namespace sparse {
namespace {
// Number of RA tiles across each declination band of the HNSKY 1476 format.
constexpr std::array counts{1,  3,  9,  15, 21, 27, 33, 38, 43, 48, 52, 56, 60, 63, 65, 67, 68, 69,
                            69, 68, 67, 65, 63, 60, 56, 52, 48, 43, 38, 33, 27, 21, 15, 9,  3,  1};
std::string tileFile(const std::string &prefix, int band, int col) {
    char suffix[20]{};
    std::snprintf(suffix, sizeof(suffix), "_%02d%02d.1476", band + 1, col + 1);
    return prefix + suffix;
}
bool intersects(const Tangent &hint, int band, int col, double cosRadius) {
    const double step = 360.0 / counts[band], mid = (col + 0.5) * step;
    const double dx = std::max(0.0, std::abs(std::remainder(hint.sky.x - mid, 360.0)) - step / 2);
    const double lo = std::max(-90.0, -90 + (band - 0.5) * 180 / 35) * rad;
    const double hi = std::min(90.0, -90 + (band + 0.5) * 180 / 35) * rad;
    const double a = hint.c * std::cos(dx * rad);
    const double closest = std::clamp(std::atan2(hint.s, a), lo, hi);
    const auto cosine = [&](double d) { return a * std::cos(d) + hint.s * std::sin(d); };
    return std::max({cosine(lo), cosine(hi), cosine(closest)}) >= cosRadius - 1e-12;
}
} // namespace
std::vector<Star> readCatalog(const std::filesystem::path &directory, const Tangent &hint, double radiusDeg) {
    std::string prefix;
    for (auto p : {"h18", "d80", "d50", "d20", "d05", "h17"}) {
        if (std::filesystem::is_regular_file(directory / tileFile(p, 0, 0))) {
            prefix = p;
            break;
        }
    }
    if (prefix.empty())
        throw std::runtime_error("Cannot find H18/D80/D50/D20/D05/H17 .1476 star catalog in --catalog directory");
    const double cosRadius = std::cos(radiusDeg * rad);
    std::vector<Star> stars;
    for (int band = 0; band < int(counts.size()); ++band)
        for (int col = 0; col < counts[band]; ++col) {
            if (!intersects(hint, band, col, cosRadius))
                continue;
            const auto name = tileFile(prefix, band, col);
            std::ifstream f(directory / name, std::ios::binary | std::ios::ate);
            const auto length = static_cast<std::streamoff>(f.tellg());
            if (length < 115 || length > 200000000 || (length - 110) % 5)
                throw std::runtime_error("Missing or invalid star catalog tile: " + name);
            std::vector<unsigned char> bytes(static_cast<size_t>(length));
            f.seekg(0);
            if (!f.read(reinterpret_cast<char *>(bytes.data()), length) || bytes[109] != 5)
                throw std::runtime_error("Unsupported star catalog record: " + name);
            int decHigh = 0;
            double mag = 0;
            for (size_t i = 110; i < bytes.size(); i += 5) {
                const auto *p = bytes.data() + i;
                int ra = p[0] + 256 * p[1] + 65536 * p[2];
                if (ra == 0xffffff) {
                    decHigh = int(p[3]) - 128;
                    mag = (int(p[4]) - 16) / 10.0;
                    continue;
                }
                Point sky{ra * (360.0 / 16777215), (p[3] + 256 * p[4] + 65536 * decHigh) * (90.0 / 8388607)};
                if (std::abs(sky.y - hint.sky.y) > radiusDeg)
                    continue;
                const double z = hint.s * std::sin(sky.y * rad) +
                                 hint.c * std::cos(sky.y * rad) * std::cos((sky.x - hint.sky.x) * rad);
                if (z >= cosRadius)
                    stars.push_back({sky, hint.project(sky), mag});
            }
        }
    std::sort(stars.begin(), stars.end(), [](auto &a, auto &b) { return a.mag < b.mag; });
    return stars;
}
} // namespace sparse
