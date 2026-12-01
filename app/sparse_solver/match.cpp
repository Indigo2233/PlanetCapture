#include "match.hpp"
#include <array>
#include <cstdint>
#include <limits>
#include <unordered_map>

namespace sparse {
namespace {
struct Grid {
    double cell;
    std::unordered_map<uint64_t, std::vector<int>> buckets;
    explicit Grid(double size) : cell(size) {}
    int index(double x) const {
        return static_cast<int>(std::floor(x / cell));
    }
    static uint64_t key(int x, int y) {
        return (uint64_t(uint32_t(x)) << 32) | uint32_t(y);
    }
    void add(Point p, int id) {
        buckets[key(index(p.x), index(p.y))].push_back(id);
    }
    template <class F> void visit(Point p, double r, F f) const {
        for (int y = index(p.y - r); y <= index(p.y + r); ++y)
            for (int x = index(p.x - r); x <= index(p.x + r); ++x) {
                auto it = buckets.find(key(x, y));
                if (it != buckets.end())
                    for (int id : it->second)
                        f(id);
            }
    }
};
struct Triangle {
    int a, b, c;
    double u, v, span;
};
Triangle triangle(int a, int b, int c, Point p, Point q, Point r) {
    double ab = dot(q - p, q - p), bc = dot(r - q, r - q), ac = dot(r - p, r - p);
    if (bc > ab && bc >= ac) {
        std::swap(a, c);
        std::swap(p, r);
        std::swap(ab, bc);
    } else if (ac > ab) {
        std::swap(b, c);
        std::swap(q, r);
        std::swap(ab, ac);
    }
    if (bc < ac) {
        std::swap(a, b);
        std::swap(p, q);
    }
    return {a, b, c, dot(q - p, r - p) / ab, cross(q - p, r - p) / ab, std::sqrt(ab)};
}
constexpr int bins = 64;
int slot(double x) {
    return std::clamp(int(x * bins), 0, bins - 1);
}
struct Pair {
    int source, star;
    double error;
};

Transform fit(const Field &field, const std::vector<Star> &stars, const std::vector<Pair> &pairs,
              const Tangent &local, int parity) {
    Point p{}, q{};
    for (auto &m : pairs) {
        p = p + field.sources[m.source];
        q = q + local.project(stars[m.star].sky);
    }
    p = p * (1.0 / pairs.size());
    q = q * (1.0 / pairs.size());
    double a = 0, b = 0, total = 0;
    for (auto &m : pairs) {
        Point d = field.sources[m.source] - p, e = local.project(stars[m.star].sky) - q;
        d.y *= parity;
        a += dot(d, e);
        b += cross(d, e);
        total += dot(d, d);
    }
    Transform t{{}, {a / total, b / total}, parity};
    t.origin = q - t.linear(p);
    return t;
}
std::vector<Pair> associate(const Field &field, const std::vector<Star> &stars, const Grid &grid,
                            const Tangent &hint, const Tangent &local, const Transform &t, double tol) {
    std::vector<Pair> pairs;
    for (int i = 0; i < int(field.sources.size()); ++i) {
        const Point p = t.apply(field.sources[i]), at = hint.project(local.unproject(p));
        int best = -1;
        double distance = tol * tol;
        grid.visit(at, tol * 1.05, [&](int id) {
            Point delta = stars[id].plane - at;
            if (dot(delta, delta) > tol * tol * 1.1)
                return;
            delta = local.project(stars[id].sky) - p;
            const double d = dot(delta, delta);
            if (d < distance) {
                distance = d;
                best = id;
            }
        });
        if (best < 0)
            continue;
        auto found = std::find_if(pairs.begin(), pairs.end(), [&](auto &m) { return m.star == best; });
        if (found == pairs.end())
            pairs.push_back({i, best, std::sqrt(distance)});
        else if (found->error * found->error > distance)
            *found = {i, best, std::sqrt(distance)};
    }
    return pairs;
}
bool samePlate(const Solution &a, const Solution &b, double diag) {
    return a.plate.parity == b.plate.parity && norm(Tangent(a.center).project(b.center)) < 4 &&
           norm(a.plate.axis - b.plate.axis) * diag < 8;
}
} // namespace

Outcome match(const Field &field, const std::vector<Star> &stars, const Tangent &hint, double scale,
              double radius) {
    const auto &obs = field.sources;
    if (obs.size() < 4)
        return {{}, "Fewer than four usable point sources"};
    const double diag = std::hypot(field.width, field.height), maxSpan = diag * scale * 1.13;
    const double cell = std::sqrt(double(field.width) * field.height) * scale * 0.65;
    Grid anchors(cell), all(std::max(maxSpan / 22, 2.0)), density(cell);
    std::vector<int> seeds;
    for (int id = 0; id < int(stars.size()); ++id) {
        const auto p = stars[id].plane;
        auto &bucket = anchors.buckets[Grid::key(anchors.index(p.x), anchors.index(p.y))];
        if (bucket.size() < 5) {
            bucket.push_back(id);
            seeds.push_back(id);
        }
        all.add(p, id);
        density.add(p, id);
    }
    const int nSeed = std::min(10, int(obs.size()));
    std::vector<std::vector<Triangle>> patterns(bins * bins);
    for (int i = 0; i < nSeed; ++i)
        for (int j = i + 1; j < nSeed; ++j)
            for (int k = j + 1; k < nSeed; ++k) {
                auto t = triangle(i, j, k, obs[i], obs[j], obs[k]);
                if (t.span < diag * 0.12 || std::abs(t.v) < 0.05)
                    continue;
                patterns[slot(t.u) * bins + slot(std::abs(t.v))].push_back(t);
            }
    const double tol = std::clamp(3.5 * scale, 0.75, 4.0);
    const double coarse = 2.2 * tol, cone = arcsec * std::tan(radius * rad);
    // Count both orders and both parities for every seed pair in the scale prior.
    std::vector<double> imageDistances;
    for (int i = 0; i < nSeed; ++i)
        for (int j = i + 1; j < nSeed; ++j)
            imageDistances.push_back(norm(obs[i] - obs[j]) * scale);
    std::sort(imageDistances.begin(), imageDistances.end());
    double pairTrials = 0;
    for (int a : seeds)
        anchors.visit(stars[a].plane, maxSpan, [&](int b) {
            if (b <= a)
                return;
            const double span = norm(stars[a].plane - stars[b].plane);
            pairTrials += std::upper_bound(imageDistances.begin(), imageDistances.end(), span / 0.895) -
                          std::lower_bound(imageDistances.begin(), imageDistances.end(), span / 1.135);
        });
    const double trials = std::max(1., pairTrials) * 4;
    std::optional<Solution> best, second;
    auto consider = [&](Solution sol) {
        if (best && samePlate(*best, sol, diag)) {
            if (sol.logChance < best->logChance)
                best = sol;
        } else if (!best || sol.logChance < best->logChance) {
            second = best;
            best = sol;
        } else if (!second || sol.logChance < second->logChance)
            second = sol;
    };
    auto verify = [&](const Triangle &im, const Triangle &cat) {
        const int parity = im.v * cat.v >= 0 ? 1 : -1;
        const auto seed = fitPair(obs[im.a], obs[im.b], stars[cat.a].plane, stars[cat.b].plane, parity);
        if (norm(seed.origin) > cone + coarse * 4)
            return;
        Tangent local(hint.unproject(seed.origin));
        auto plate = fitPair(obs[im.a], obs[im.b], local.project(stars[cat.a].sky),
                             local.project(stars[cat.b].sky), parity);
        if (norm(plate.apply(obs[im.c]) - local.project(stars[cat.c].sky)) > coarse)
            return;
        auto pairs = associate(field, stars, all, hint, local, plate, coarse);
        if (pairs.size() < 4)
            return;
        plate = fit(field, stars, pairs, local, parity);
        pairs = associate(field, stars, all, hint, local, plate, tol);
        if (pairs.size() < 4)
            return;
        local = Tangent(local.unproject(plate.origin));
        plate = fit(field, stars, pairs, local, parity);
        const Point center = local.unproject(plate.origin), onHint = hint.project(center);
        if (norm(onHint) > cone || norm(plate.axis) < scale * 0.90 || norm(plate.axis) > scale * 1.12)
            return;
        // Estimate accidental coincidences at this field's local star density.
        // Two stars define the transform; only the remaining stars verify it.
        constexpr std::array mags{12., 14., 15., 16., 17., 20.};
        std::array<int, mags.size()> counts{};
        const double r = std::min(1.8 * cell, (radius * 3600 + diag * scale / 2) * 0.45);
        density.visit(onHint, r, [&](int id) {
            if (norm(stars[id].plane - onHint) > r)
                return;
            for (size_t j = 0; j < mags.size(); ++j)
                if (stars[id].mag <= mags[j])
                    ++counts[j];
        });
        double score = std::numeric_limits<double>::infinity();
        const std::array limits{std::min(6, int(obs.size())), std::min(12, int(obs.size())), int(obs.size())};
        const int distinctLimits = 1 + int(limits[0] != limits[1]) + int(limits[1] != limits[2]);
        constexpr std::array residualWindows{0.25, 0.5, 1.0};
        const double tests = double(mags.size() * residualWindows.size()) * distinctLimits;
        for (size_t j = 0; j < mags.size(); ++j)
            for (double fraction : residualWindows) {
                const double window = tol * fraction;
                // The loaded cone can clip the density aperture near its edge.
                const double probability = std::min(1., 2.5 * (counts[j] + 3) * window * window / (r * r));
                for (int n : limits) {
                    int k = 0;
                    for (auto &m : pairs) {
                        if (m.source < n && stars[m.star].mag <= mags[j] &&
                            norm(local.project(stars[m.star].sky) - plate.apply(obs[m.source])) <= window)
                            ++k;
                    }
                    if (k < 4)
                        continue;
                    const double logCombinations =
                        std::lgamma(n - 1.) - std::lgamma(k - 1.) - std::lgamma(n - k + 1.);
                    const double chance =
                        std::log(trials * tests) + logCombinations + (k - 2) * std::log(probability);
                    score = std::min(score, chance);
                }
            }
        if (!std::isfinite(score))
            return;
        double sum = 0;
        for (auto &m : pairs) {
            const Point delta = local.project(stars[m.star].sky) - plate.apply(obs[m.source]);
            sum += dot(delta, delta);
        }
        consider({center, plate, int(pairs.size()), std::sqrt(sum / pairs.size()), score});
    };
    std::vector<int> neighbours;
    for (int a : seeds) {
        neighbours.clear();
        anchors.visit(stars[a].plane, maxSpan, [&](int b) {
            if (b > a && norm(stars[b].plane - stars[a].plane) <= maxSpan)
                neighbours.push_back(b);
        });
        for (size_t j = 0; j < neighbours.size(); ++j)
            for (size_t k = j + 1; k < neighbours.size(); ++k) {
                const int b = neighbours[j], c = neighbours[k];
                auto t = triangle(a, b, c, stars[a].plane, stars[b].plane, stars[c].plane);
                if (t.span > maxSpan || t.span < diag * scale * 0.10 || std::abs(t.v) < 0.045)
                    continue;
                const double shape =
                    std::min(0.045, coarse / t.span + 0.0005 + 0.6 * std::pow(radius * rad, 2));
                for (int x = slot(t.u - shape); x <= slot(t.u + shape); ++x)
                    for (int y = slot(std::abs(t.v) - shape); y <= slot(std::abs(t.v) + shape); ++y)
                        for (auto &im : patterns[x * bins + y]) {
                            if (t.span < im.span * scale * 0.895 || t.span > im.span * scale * 1.135 ||
                                std::abs(t.u - im.u) > shape ||
                                std::abs(std::abs(t.v) - std::abs(im.v)) > shape)
                                continue;
                            verify(im, t);
                        }
            }
    }
    if (!best || best->logChance > std::log(0.01))
        return {{}, "Insufficient independent catalog evidence"};
    if (second && second->logChance < best->logChance + std::log(100.))
        return {{}, "Ambiguous star patterns within the search radius"};
    return {best, "Solved"};
}
} // namespace sparse
