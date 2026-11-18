#pragma once
// AutoCAD DXF (ASCII) export and import. DWG is not supported (closed format);
// AutoCAD and every CAD tool open DXF and can save it as DWG.
//
// Export: DXF R12 (AC1009) - the most widely readable version - with layers
// SHAPES, CONNECTORS and TEXT; units are diagram pixels; y up.
// Import: LINE, LWPOLYLINE/POLYLINE (+ bulge arcs), CIRCLE, ARC, ELLIPSE, TEXT,
// MTEXT, SOLID/TRACE/3DFACE, SPLINE (through its fit/control points) and
// INSERT (blocks expanded, incl. dimension blocks); layer colours, ACI and
// true colours. Hatches, images and 3D solids are skipped with a warning.
// Drawings in very large/small units are scaled to a usable size (reported).

#include "io/VectorModel.h"

#include <QString>

namespace visio::io {

QByteArray dxfBytes(const VectorDrawing& drawing);
bool writeDxf(const QString& path, const VectorDrawing& drawing, QString* error);

bool parseDxf(const QByteArray& data, VectorDrawing* out, QString* error);
bool readDxf(const QString& path, VectorDrawing* out, QString* error);

} // namespace visio::io
