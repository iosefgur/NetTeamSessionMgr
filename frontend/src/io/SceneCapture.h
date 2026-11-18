#pragma once
// Paints diagram objects into a recording paint device and returns the result as
// a format-neutral VectorDrawing (paths, rectangles, ellipses, text) for the
// SVG / EMF / DXF writers. Exactly what the items paint on screen (device icons,
// labels, arrow heads), minus selection / lock / port decorations.

#include "io/VectorModel.h"

#include <QStringList>

namespace visio {
class VisioScene;
}

namespace visio::io {

// ids empty: every object. Otherwise those objects, the contents of selected
// containers, and connectors whose both ends are exported.
VectorDrawing captureScene(VisioScene* scene, const QStringList& ids = {});

} // namespace visio::io
