#pragma once

#include <algorithm>
#include <cmath>
#include <numbers>

namespace sparse {
constexpr double rad = std::numbers::pi / 180.0;
constexpr double arcsec = 3600.0 / rad;
struct Point {
    double x{}, y{};
};
inline Point operator+(Point a, Point b) {
    return {a.x + b.x, a.y + b.y};
}
inline Point operator-(Point a, Point b) {
    return {a.x - b.x, a.y - b.y};
}
inline Point operator*(Point a, double s) {
    return {a.x * s, a.y * s};
}
inline double dot(Point a, Point b) {
    return a.x * b.x + a.y * b.y;
}
inline double cross(Point a, Point b) {
    return a.x * b.y - a.y * b.x;
}
inline double norm(Point a) {
    return std::hypot(a.x, a.y);
}

// Sky coordinates in degrees, tangent-plane offsets in arcseconds.
struct Tangent {
    Point sky;
    double c, s;
    explicit Tangent(Point center) : sky(center), c(std::cos(center.y * rad)), s(std::sin(center.y * rad)) {}
    Point project(Point star) const {
        const double lon = (star.x - sky.x) * rad, lat = star.y * rad;
        const double cl = std::cos(lat), sl = std::sin(lat), east = cl * std::sin(lon);
        const double along = cl * std::cos(lon), z = s * sl + c * along;
        return {arcsec * east / z, arcsec * (c * sl - s * along) / z};
    }
    Point unproject(Point offset) const {
        const double x = offset.x / arcsec, y = offset.y / arcsec;
        return {std::fmod(360.0 + sky.x + std::atan2(x, c - s * y) / rad, 360.0),
                std::atan2(s + c * y, std::hypot(c - s * y, x)) / rad};
    }
};

// A similarity fitted to two or more points, including either camera parity.
struct Transform {
    Point origin, axis;
    int parity{1};
    Point linear(Point p) const {
        return {axis.x * p.x - parity * axis.y * p.y, axis.y * p.x + parity * axis.x * p.y};
    }
    Point apply(Point p) const {
        return origin + linear(p);
    }
};
inline Transform fitPair(Point a, Point b, Point p, Point q, int parity) {
    const Point d = b - a, e = q - p;
    const Point reflected{d.x, parity * d.y};
    Transform t{{}, {dot(reflected, e) / dot(d, d), cross(reflected, e) / dot(d, d)}, parity};
    t.origin = p - t.linear(a);
    return t;
}
} // namespace sparse
