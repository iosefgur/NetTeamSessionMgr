#include "core/LineJumps.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <unordered_map>

namespace visio::core {

namespace {

struct Seg {
    Point a, b;
    int route = 0;
    int index = 0;            // segment index within its route
    double len = 0.0;
    double horizontal = 0.0;  // |dx| / len: 1 = horizontal
};

std::int64_t cellKey(int cx, int cy) { return (std::int64_t(cx) << 32) ^ std::int64_t(std::uint32_t(cy)); }

} // namespace

LineJumps computeLineJumps(const std::vector<std::vector<Point>>& routes, double radius)
{
    LineJumps out(routes.size());
    std::vector<Seg> segs;
    for (size_t r = 0; r < routes.size(); ++r) {
        const auto& pts = routes[r];
        out[r].resize(pts.size() > 1 ? pts.size() - 1 : 0);
        for (size_t k = 0; k + 1 < pts.size(); ++k) {
            Seg s{pts[k], pts[k + 1], int(r), int(k), 0.0, 0.0};
            s.len = std::hypot(s.b.x - s.a.x, s.b.y - s.a.y);
            if (s.len < 4.0 * radius)
                continue; // too short to carry a jump (and too short to be jumped visibly)
            s.horizontal = std::abs(s.b.x - s.a.x) / s.len;
            segs.push_back(s);
        }
    }
    if (segs.size() < 2)
        return out;

    // Uniform grid of segment bounding boxes.
    double avg = 0.0;
    for (const Seg& s : segs)
        avg += s.len;
    const double cell = std::max(50.0, avg / double(segs.size()));
    std::unordered_map<std::int64_t, std::vector<int>> grid;
    grid.reserve(segs.size() * 2);
    auto cellOf = [cell](double v) { return int(std::floor(v / cell)); };
    for (int i = 0; i < int(segs.size()); ++i) {
        const Seg& s = segs[size_t(i)];
        for (int cx = cellOf(std::min(s.a.x, s.b.x)); cx <= cellOf(std::max(s.a.x, s.b.x)); ++cx)
            for (int cy = cellOf(std::min(s.a.y, s.b.y)); cy <= cellOf(std::max(s.a.y, s.b.y)); ++cy)
                grid[cellKey(cx, cy)].push_back(i);
    }

    for (const auto& [key, list] : grid) {
        for (size_t p = 0; p < list.size(); ++p) {
            const Seg& s1 = segs[size_t(list[p])];
            for (size_t q = p + 1; q < list.size(); ++q) {
                const Seg& s2 = segs[size_t(list[q])];
                if (s1.route == s2.route)
                    continue;
                // Proper intersection (parametric).
                const double d1x = s1.b.x - s1.a.x, d1y = s1.b.y - s1.a.y;
                const double d2x = s2.b.x - s2.a.x, d2y = s2.b.y - s2.a.y;
                const double den = d1x * d2y - d1y * d2x;
                if (std::abs(den) < 1e-9)
                    continue; // parallel / collinear
                const double t = ((s2.a.x - s1.a.x) * d2y - (s2.a.y - s1.a.y) * d2x) / den;
                const double u = ((s2.a.x - s1.a.x) * d1y - (s2.a.y - s1.a.y) * d1x) / den;
                const double at1 = t * s1.len, at2 = u * s2.len;
                if (at1 < radius || at1 > s1.len - radius || at2 < radius || at2 > s2.len - radius)
                    continue; // at / near an end: a junction, not a crossing
                const Point x{s1.a.x + t * d1x, s1.a.y + t * d1y};
                if (cellKey(cellOf(x.x), cellOf(x.y)) != key)
                    continue; // counted once: in the cell holding the crossing
                const bool firstJumps = s1.horizontal > s2.horizontal + 1e-9 ||
                                        (std::abs(s1.horizontal - s2.horizontal) <= 1e-9 && s1.route > s2.route);
                const Seg& j = firstJumps ? s1 : s2;
                out[size_t(j.route)][size_t(j.index)].push_back(firstJumps ? at1 : at2);
            }
        }
    }
    // Sort and merge jumps that would overlap.
    for (auto& route : out)
        for (auto& list : route) {
            if (list.size() < 2)
                continue;
            std::sort(list.begin(), list.end());
            std::vector<double> merged{list.front()};
            for (size_t i = 1; i < list.size(); ++i)
                if (list[i] - merged.back() >= 2.0 * radius)
                    merged.push_back(list[i]);
            list = std::move(merged);
        }
    return out;
}

} // namespace visio::core
