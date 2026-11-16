#pragma once
// Pure layout math for the ribbon's Arrange commands (align / distribute /
// same size). Input and output are scene-space rectangles; callers convert the
// per-shape deltas back to container-relative positions.

#include "core/Geometry.h"

#include <vector>

namespace visio::core {

enum class Align { Left, Center, Right, Top, Middle, Bottom };
enum class Distribute { Horizontal, Vertical };

// Visio semantics: the anchor is the FIRST rectangle (the primary selection).
// Returns one (dx, dy) per input rect.
std::vector<Point> alignDeltas(const std::vector<Rect>& rects, Align how);

// Equal gaps between neighbours; the outermost two shapes stay put.
// Needs >= 3 rects, otherwise all deltas are zero.
std::vector<Point> distributeDeltas(const std::vector<Rect>& rects, Distribute how);

} // namespace visio::core
