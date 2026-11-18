#pragma once
// CSV (spreadsheet) export and import of a diagram: ONE table, one row per object.
//
// Columns: id, kind (NODE | CONTAINER | EDGE), label, shape, x, y, width, height,
// parent_id, source_id, target_id, source_port, target_port, style columns
// (fill, line_color, line_width, line_pattern, text_color, font_family, font_size,
// bold, italic, underline, style, begin_arrow, end_arrow) and then one column per
// Shape Data key (vendor, type, ports, port_count, speed, sfp, ...). A data key
// that clashes with a fixed column is written as "data:<key>".
//
// Import is forgiving: comma, semicolon or tab separated (Excel in many locales
// uses ';'), UTF-8 with or without BOM, header names case-insensitive with
// aliases (name -> label, from/source -> source_id, to/target -> target_id,
// parent -> parent_id). Missing kind: rows with source+target are connections.
// Missing ids are generated; connections/parents may refer to an id or to a
// label. Rows without x/y are laid out in a grid; the shape is guessed from the
// label / "type" column when missing. Fresh ids are assigned to everything.

#include "io/ImportCommon.h"

namespace visio::io {

QByteArray csvBytes(const QVector<ObjectRecord>& records);
bool writeCsv(const QString& path, const QVector<ObjectRecord>& records, QString* error);

bool parseCsv(const QByteArray& data, ImportedDiagram* out, QString* error);
bool readCsv(const QString& path, ImportedDiagram* out, QString* error);

} // namespace visio::io
