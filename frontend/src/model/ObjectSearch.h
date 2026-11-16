#pragma once
// Text search over a shape's / connector's name and properties (Find pane).
// Pure function of the object's JSON so it is unit-testable without a scene.

#include <QJsonObject>
#include <QList>
#include <QString>

namespace visio {

struct SearchOptions {
    bool names = true;      // the object's display name (label)
    bool properties = true; // every other property, incl. Shape Data ("data.*"), keys and values
    Qt::CaseSensitivity caseSensitivity = Qt::CaseInsensitive;
};

struct SearchMatch {
    QString field; // "name", or a property path such as "data.vlan" / "fill"
    QString value; // the matched value as text
    bool isName() const { return field == QLatin1String("name"); }
    // Top-level Shape Data key ("vlan" for "data.vlan"), else empty.
    QString shapeDataKey() const;
};

// All fields of one object that contain `query`. Empty query => no matches.
// Geometry / bookkeeping keys (x, y, width, height, waypoints, z_index,
// collapsed) are never searched.
QList<SearchMatch> searchObject(const QString& name, const QJsonObject& properties, const QString& query,
                                const SearchOptions& options = {});

} // namespace visio
