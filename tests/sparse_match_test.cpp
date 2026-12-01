#include "match.hpp"
#include <iostream>

int main() {
    using namespace sparse;
    const Field field{1800, 1600, {{-620, -540}, {450, -310}, {-220, 135}, {570, 580}}};
    const Tangent hint({1.0, 68.9});
    const Point expected{359.6, 70.3};
    const Transform mirrored{{}, {0.16, 0.10}, -1};
    std::vector<Star> stars;
    const auto addField = [&](Point center) {
        const Tangent local(center);
        for (Point p : field.sources) {
            const Point sky = local.unproject(mirrored.apply(p));
            stars.push_back({sky, hint.project(sky), 11.0});
        }
    };
    addField(expected);
    const auto single = match(field, stars, hint, 0.18, 3);
    if (!single.solution || single.solution->count != 4 || single.solution->plate.parity != -1 ||
        norm(Tangent(expected).project(single.solution->center)) > 0.05) {
        std::cerr << "Four-star mirrored field across RA zero: " << single.message;
        return 1;
    }
    addField({2.5, 70.2});
    const auto ambiguous = match(field, stars, hint, 0.18, 3);
    if (ambiguous.solution || ambiguous.message.find("Ambiguous") == std::string::npos) {
        std::cerr << "Two equally supported fields: " << ambiguous.message;
        return 1;
    }
    auto three = field;
    three.sources.pop_back();
    return match(three, stars, hint, 0.18, 3).solution ? 1 : 0;
}
