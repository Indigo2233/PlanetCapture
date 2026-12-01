#pragma once
#include "geometry.hpp"
#include <filesystem>
#include <vector>

namespace sparse {
struct Star {
    Point sky, plane;
    double mag;
};
std::vector<Star> readCatalog(const std::filesystem::path &directory, const Tangent &hint, double radiusDeg);
} // namespace sparse
