#pragma once
// Microsoft Visio 2013+ Open XML packages ([MS-VSDX]): read and write.
//
//   .vsdx drawing           .vsdm drawing, macro-enabled
//   .vstx drawing template  .vstm drawing template, macro-enabled
//   .vssx stencil           .vssm stencil, macro-enabled
//
// Drawings/templates <-> diagram objects: devices and shapes become Visio
// shapes (position, size, text, font, colours, Shape Data as Visio Shape Data
// rows), containers become container-styled shapes behind their members, and
// connectors become 1-D Visio connectors glued to their shapes (Connects).
// Every exported shape also keeps this app's own properties in a hidden User
// cell, so re-importing our files restores the exact look; edits made in Visio
// (moves, resizes, text, Shape Data) win over that copy.
//
// Reading third-party drawings: masters are resolved (inherited cells, shape
// data, text), plain groups are flattened, network-stencil masters are mapped to
// device kinds (router, switch, server, ...), basic shapes to rectangle /
// ellipse / diamond / rounded / text, other geometry to free-form "path"
// shapes; glued connectors become connections, unglued lines become paths.
// All pages are imported, one below the other. Background pages, images/OLE
// objects and macros (VBA) are skipped - macros are never run.
//
// Stencils <-> Shapes library categories (one master per library item).
// Macro-enabled variants are written without macros (this app has none).

#include "io/ImportCommon.h"
#include "model/StencilLibrary.h"

#include <QHash>
#include <QPolygonF>

namespace visio::io {

enum class VisioKind { Drawing, DrawingMacro, Template, TemplateMacro, Stencil, StencilMacro, Unknown };

VisioKind visioKindForSuffix(const QString& suffix); // "vsdx" ...
bool isVisioStencil(VisioKind kind);

// routes: scene-coordinate polyline of each connector (VisioEdgeItem::route()).
bool writeVisioDrawing(const QString& path, VisioKind kind, const QVector<ObjectRecord>& records,
                       const QHash<QString, QPolygonF>& routes, QString* error);
bool readVisioDrawing(const QString& path, ImportedDiagram* out, QString* error);

bool writeVisioStencil(const QString& path, VisioKind kind, const StencilCategory& category, QString* error);
// out->name: from the file name; items get fresh ids.
bool readVisioStencil(const QString& path, StencilCategory* out, QStringList* warnings, QString* error);

} // namespace visio::io
