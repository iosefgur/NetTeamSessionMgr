#pragma once
// SVG 1.1 export (from a captured VectorDrawing) and import (into a VectorDrawing).
//
// Import understands: svg/g transforms and viewBox, rect, circle, ellipse, line,
// polyline, polygon, path (all commands incl. curves and arcs, flattened), text
// (+ tspan text), presentation attributes and style="" declarations, colours
// (#rgb, #rrggbb, names, rgb()). Skipped (reported as warnings): images, <use>,
// CSS <style> sheets, gradients/patterns (drawn grey), clip paths, masks.

#include "io/VectorModel.h"

#include <QString>

namespace visio::io {

bool writeSvg(const QString& path, const VectorDrawing& drawing, QString* error);
QByteArray svgBytes(const VectorDrawing& drawing);

// Returns false (and *error) only if the file cannot be read or is not SVG.
bool readSvg(const QString& path, VectorDrawing* out, QString* error);
bool parseSvg(const QByteArray& data, VectorDrawing* out, QString* error);

} // namespace visio::io
