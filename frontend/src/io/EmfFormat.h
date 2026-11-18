#pragma once
// Windows Enhanced Metafile (.emf, [MS-EMF]) export and import.
//
// Export writes plain GDI records (pens, brushes, fonts, polygons, polylines,
// rectangles, ellipses, Unicode text) with 1/16 px precision; any EMF viewer
// and Office can place it.
// Import understands the common GDI records: poly(line|gon|bezier)[to] in 16
// and 32 bit form, poly-poly variants, move/line-to, rectangles, rounded
// rectangles, ellipses, arcs/chords/pies, path brackets (fill/stroke), text
// (ExtTextOutW/A), pens/brushes/fonts incl. stock objects, world transforms,
// window/viewport mapping and save/restore DC. Bitmaps and EMF+-only content
// are skipped with a warning.

#include "io/VectorModel.h"

#include <QString>

namespace visio::io {

QByteArray emfBytes(const VectorDrawing& drawing);
bool writeEmf(const QString& path, const VectorDrawing& drawing, QString* error);

bool parseEmf(const QByteArray& data, VectorDrawing* out, QString* error);
bool readEmf(const QString& path, VectorDrawing* out, QString* error);

} // namespace visio::io
