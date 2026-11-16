#include "core/GuideSnap.h"

#include <limits>

namespace visio::core {

double snapToGrid(double value, double grid)
{
    if (grid <= 0.0)
        return value;
    return std::round(value / grid) * grid;
}

GuideSnapResult computeGuideSnap(const Rect& moving, const std::vector<Rect>& others, double threshold)
{
    GuideSnapResult result;
    double bestX = std::numeric_limits<double>::infinity();
    double bestY = std::numeric_limits<double>::infinity();
    const double mx[3] = {moving.left(), moving.centerX(), moving.right()};
    const double my[3] = {moving.top(), moving.centerY(), moving.bottom()};

    for (const Rect& o : others) {
        const double ox[3] = {o.left(), o.centerX(), o.right()};
        const double oy[3] = {o.top(), o.centerY(), o.bottom()};
        for (double m : mx) {
            for (double v : ox) {
                const double d = v - m;
                if (std::abs(d) <= threshold && std::abs(d) < bestX) {
                    bestX = std::abs(d);
                    result.dx = d;
                    result.snappedX = true;
                }
            }
        }
        for (double m : my) {
            for (double v : oy) {
                const double d = v - m;
                if (std::abs(d) <= threshold && std::abs(d) < bestY) {
                    bestY = std::abs(d);
                    result.dy = d;
                    result.snappedY = true;
                }
            }
        }
    }
    return result;
}

std::vector<Segment> alignmentGuides(const Rect& moving, const std::vector<Rect>& others, double eps)
{
    struct Span {
        double coord;
        double from;
        double to;
    };
    std::vector<Span> vertical;   // x = coord, y in [from, to]
    std::vector<Span> horizontal; // y = coord, x in [from, to]

    auto accumulate = [eps](std::vector<Span>& spans, double coord, double from, double to) {
        for (Span& s : spans) {
            if (nearlyEqual(s.coord, coord, eps)) {
                s.from = std::min(s.from, from);
                s.to = std::max(s.to, to);
                return;
            }
        }
        spans.push_back({coord, from, to});
    };

    const double mx[3] = {moving.left(), moving.centerX(), moving.right()};
    const double my[3] = {moving.top(), moving.centerY(), moving.bottom()};
    for (const Rect& o : others) {
        const double ox[3] = {o.left(), o.centerX(), o.right()};
        const double oy[3] = {o.top(), o.centerY(), o.bottom()};
        for (double m : mx)
            for (double v : ox)
                if (nearlyEqual(m, v, eps))
                    accumulate(vertical, m, std::min(moving.top(), o.top()), std::max(moving.bottom(), o.bottom()));
        for (double m : my)
            for (double v : oy)
                if (nearlyEqual(m, v, eps))
                    accumulate(horizontal, m, std::min(moving.left(), o.left()), std::max(moving.right(), o.right()));
    }

    std::vector<Segment> out;
    out.reserve(vertical.size() + horizontal.size());
    for (const Span& s : vertical)
        out.push_back({{s.coord, s.from}, {s.coord, s.to}});
    for (const Span& s : horizontal)
        out.push_back({{s.from, s.coord}, {s.to, s.coord}});
    return out;
}

} // namespace visio::core
