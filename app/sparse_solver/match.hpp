#pragma once
#include "catalog.hpp"
#include "image.hpp"
#include <optional>
#include <string>

namespace sparse {
struct Solution {
    Point center;
    Transform plate;
    int count{};
    double rms{}, logChance{};
};
struct Outcome {
    std::optional<Solution> solution;
    std::string message;
};
Outcome match(const Field &field, const std::vector<Star> &stars, const Tangent &hint, double scale,
              double radius);
} // namespace sparse
