#include "core/Arrange.h"

#include <algorithm>
#include <numeric>

namespace visio::core {

std::vector<Point> alignDeltas(const std::vector<Rect>& rects, Align how)
{
    std::vector<Point> out(rects.size(), Point{0.0, 0.0});
    if (rects.size() < 2)
        return out;
    const Rect& a = rects.front();
    for (std::size_t i = 1; i < rects.size(); ++i) {
        const Rect& r = rects[i];
        switch (how) {
        case Align::Left: out[i].x = a.left() - r.left(); break;
        case Align::Center: out[i].x = a.centerX() - r.centerX(); break;
        case Align::Right: out[i].x = a.right() - r.right(); break;
        case Align::Top: out[i].y = a.top() - r.top(); break;
        case Align::Middle: out[i].y = a.centerY() - r.centerY(); break;
        case Align::Bottom: out[i].y = a.bottom() - r.bottom(); break;
        }
    }
    return out;
}

std::vector<Point> distributeDeltas(const std::vector<Rect>& rects, Distribute how)
{
    std::vector<Point> out(rects.size(), Point{0.0, 0.0});
    if (rects.size() < 3)
        return out;
    const bool horiz = how == Distribute::Horizontal;
    std::vector<std::size_t> order(rects.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::stable_sort(order.begin(), order.end(), [&](std::size_t l, std::size_t r) {
        return horiz ? rects[l].centerX() < rects[r].centerX() : rects[l].centerY() < rects[r].centerY();
    });
    const Rect& first = rects[order.front()];
    const Rect& last = rects[order.back()];
    double total = 0.0;
    for (const Rect& r : rects)
        total += horiz ? r.w : r.h;
    const double span = horiz ? last.right() - first.left() : last.bottom() - first.top();
    const double gap = (span - total) / static_cast<double>(rects.size() - 1);
    double cursor = horiz ? first.left() : first.top();
    for (std::size_t k = 0; k < order.size(); ++k) {
        const Rect& r = rects[order[k]];
        if (k != 0 && k != order.size() - 1) {
            if (horiz)
                out[order[k]].x = cursor - r.left();
            else
                out[order[k]].y = cursor - r.top();
        }
        cursor += (horiz ? r.w : r.h) + gap;
    }
    return out;
}

} // namespace visio::core
