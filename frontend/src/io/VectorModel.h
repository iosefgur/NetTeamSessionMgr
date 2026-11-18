#pragma once
// Format-neutral vector drawing used by the SVG, EMF and DXF readers/writers.
//
// Export: the scene is painted into a VectorRecorder (io/SceneCapture), which
// turns every QPainter call into VectorItems; each writer serialises them.
// Import: each reader produces VectorItems; recordsFromDrawing() turns them into
// ordinary diagram shapes (rectangle / ellipse / text / free-form "path"), so
// they can be moved, styled, undone and shared like any other shape.
//
// Coordinates are scene pixels (y down, 96 px per inch).

#include "model/GraphTypes.h"

#include <QColor>
#include <QPolygonF>
#include <QRectF>
#include <QString>
#include <QStringList>
#include <QVector>

namespace visio::io {

struct VectorItem {
    enum Kind { Path, Rect, Ellipse, Text };
    Kind kind = Path;
    QPolygonF points;     // Path (scene coordinates)
    bool closed = false;  // Path: last point joins the first
    QRectF rect;          // Rect / Ellipse box; Text box (top-left = top of the line)
    QColor stroke;        // invalid = no outline
    QColor fill;          // invalid = no fill
    qreal strokeWidth = 1.0;
    QString text;         // Text
    QPointF baseline;     // Text: start of the (first) baseline
    qreal fontPx = 13.0;  // Text: font height in scene pixels
    QString fontFamily;   // Text
    bool bold = false;
    bool italic = false;
    QString layer;        // export: "SHAPES" / "CONNECTORS" / "TEXT" (DXF layers)

    QRectF bounds() const;
};

struct VectorDrawing {
    QVector<VectorItem> items;
    QStringList warnings; // unsupported content that was skipped
    QRectF bounds() const;
};

// Import: one diagram shape per item (NODE records, fresh ids, scene coordinates).
// At most `maxObjects` shapes; the rest is reported in `warnings`.
QVector<ObjectRecord> recordsFromDrawing(const VectorDrawing& drawing, int maxObjects, QStringList* warnings);

// Text width estimate used by readers that only know the font height.
qreal estimateTextWidth(const QString& text, qreal fontPx);

} // namespace visio::io
