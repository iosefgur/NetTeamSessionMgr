#pragma once
// Smart alignment guide math (visio-routing skill, section 2). Qt-free.

#include "core/Geometry.h"

#include <vector>

namespace visio::core {

constexpr double kGuideSnapThreshold = 5.0; // px, inclusive (<= 5.0)

struct GuideSnapResult {
    double dx = 0.0; // offset to add to the moving rect on X (valid if snappedX)
    double dy = 0.0;
    bool snappedX = false;
    bool snappedY = false;
};

// Compares moving {left, hcenter, right} / {top, vcenter, bottom} against the
// same six lines of every other rect and returns the smallest per-axis offset
// whose magnitude is <= threshold. Ties keep the first candidate found.
GuideSnapResult computeGuideSnap(const Rect& moving, const std::vector<Rect>& others,
                                 double threshold = kGuideSnapThreshold);

// Guide segments for every line of `moving` that coincides (within eps) with a
// line of another rect. Each segment spans the union of the aligned rects on
// the perpendicular axis; one segment per distinct coordinate.
std::vector<Segment> alignmentGuides(const Rect& moving, const std::vector<Rect>& others, double eps = 0.5);

double snapToGrid(double value, double grid = 20.0);

} // namespace visio::core
