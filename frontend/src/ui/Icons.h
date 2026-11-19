#pragma once
// Ribbon / panel icons painted with QPainter (no image resources needed).

#include <QColor>
#include <QIcon>
#include <QString>

namespace visio {

// name: undo redo cut copy paste delete pointer connector text
//       align_left align_center align_right align_top align_middle align_bottom
//       distribute_h distribute_v front back same_width same_height
//       fill line_color text_color line_weight line_pattern
//       route_orthogonal route_straight route_curved arrow_begin arrow_end
//       zoom_in zoom_out zoom_fit zoom_100 grid snap guides
//       category_add item_add edit duplicate connect bold italic underline find pan
QIcon visioIcon(const QString& name);

// Icon with a colour swatch bar under the glyph (fill / line / text colour buttons).
QIcon colorIcon(const QString& name, const QColor& color);

// Validation severity ("error" | "warning" | "info"): colour and round "!" / "i" icon.
QColor severityColor(const QString& severity);
QIcon severityIcon(const QString& severity);

} // namespace visio
