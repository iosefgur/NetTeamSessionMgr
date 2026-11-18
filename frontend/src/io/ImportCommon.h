#pragma once
// Helpers shared by the diagram importers (Visio, CSV) and exporters.

#include "model/GraphTypes.h"

#include <QHash>
#include <QRectF>
#include <QString>
#include <QStringList>
#include <QVector>

namespace visio::io {

// Result of reading a diagram file: objects with fresh ids and scene-pixel
// geometry (children container-relative), ready for CreateObjectsCommand.
struct ImportedDiagram {
    QVector<ObjectRecord> records;
    QStringList warnings;
};

// Device kind from a name/type text ("Cisco 2901 Router" -> "router"); "" if unknown.
QString guessShape(const QString& text);

// Ports for a connector between two shapes, from their relative position.
void choosePorts(const QRectF& source, const QRectF& target, QString* sourcePort, QString* targetPort);

// Parents before children, nodes before edges (what CreateObjectsCommand needs).
QVector<ObjectRecord> orderForCreate(const QVector<ObjectRecord>& records);

// Absolute scene rectangle of a node record (follows parent_id offsets).
QRectF absoluteRect(const QHash<QString, const ObjectRecord*>& byId, const ObjectRecord& r);

QString newObjectId();

} // namespace visio::io
