#pragma once
// Pure C++17 geometry primitives shared by the router and guide-snapping math.
// Deliberately free of Qt so the algorithms are unit-testable in isolation;
// canvas code converts via canvas/CoreAdapters.h.

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <string_view>

namespace visio::core {

struct Point {
    double x = 0.0;
    double y = 0.0;
};

inline bool nearlyEqual(double a, double b, double eps = 1e-6) { return std::abs(a - b) <= eps; }

inline bool samePoint(const Point& a, const Point& b, double eps = 1e-6)
{
    return nearlyEqual(a.x, b.x, eps) && nearlyEqual(a.y, b.y, eps);
}

struct Rect {
    double x = 0.0;
    double y = 0.0;
    double w = 0.0;
    double h = 0.0;

    double left() const { return x; }
    double right() const { return x + w; }
    double top() const { return y; }
    double bottom() const { return y + h; }
    double centerX() const { return x + w / 2.0; }
    double centerY() const { return y + h / 2.0; }
    bool isValid() const { return w > 0.0 && h > 0.0; }

    Rect adjusted(double margin) const { return {x - margin, y - margin, w + 2.0 * margin, h + 2.0 * margin}; }
    Rect translated(double dx, double dy) const { return {x + dx, y + dy, w, h}; }

    // Open-interval containment: points on the border are NOT inside.
    bool containsStrict(const Point& p) const
    {
        return p.x > left() && p.x < right() && p.y > top() && p.y < bottom();
    }

    Rect united(const Rect& o) const
    {
        if (!isValid())
            return o;
        if (!o.isValid())
            return *this;
        const double l = std::min(left(), o.left());
        const double t = std::min(top(), o.top());
        const double r = std::max(right(), o.right());
        const double b = std::max(bottom(), o.bottom());
        return {l, t, r - l, b - t};
    }
};

inline Rect boundingRectOf(std::initializer_list<Point> pts)
{
    double l = 0, t = 0, r = 0, b = 0;
    bool first = true;
    for (const Point& p : pts) {
        if (first) {
            l = r = p.x;
            t = b = p.y;
            first = false;
        } else {
            l = std::min(l, p.x);
            r = std::max(r, p.x);
            t = std::min(t, p.y);
            b = std::max(b, p.y);
        }
    }
    // Give degenerate boxes a minimal extent so united()/isValid() behave.
    return {l, t, std::max(r - l, 1.0), std::max(b - t, 1.0)};
}

struct Segment {
    Point a;
    Point b;
};

// Magnetic port sides; normals follow Qt's y-down scene coordinates.
enum class PortSide { North, South, East, West };

inline Point portNormal(PortSide side)
{
    switch (side) {
    case PortSide::North: return {0.0, -1.0};
    case PortSide::South: return {0.0, 1.0};
    case PortSide::East: return {1.0, 0.0};
    case PortSide::West: return {-1.0, 0.0};
    }
    return {1.0, 0.0};
}

inline bool isHorizontal(PortSide side) { return side == PortSide::East || side == PortSide::West; }

inline const char* portSideName(PortSide side)
{
    switch (side) {
    case PortSide::North: return "NORTH";
    case PortSide::South: return "SOUTH";
    case PortSide::East: return "EAST";
    case PortSide::West: return "WEST";
    }
    return "EAST";
}

// Case-sensitive match on the protocol names; returns false for unknown names.
inline bool parsePortSide(std::string_view name, PortSide& out)
{
    if (name == "NORTH") { out = PortSide::North; return true; }
    if (name == "SOUTH") { out = PortSide::South; return true; }
    if (name == "EAST") { out = PortSide::East; return true; }
    if (name == "WEST") { out = PortSide::West; return true; }
    return false;
}

} // namespace visio::core
