#pragma once
#include "geometry.hpp"
#include <filesystem>
#include <vector>

namespace sparse {
struct Field {
    int width{}, height{};
    std::vector<Point> sources;
};
Field detect(const std::filesystem::path &fits, double scale);
} // namespace sparse
