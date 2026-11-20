#pragma once
// Data Graphics (protocol v1.10): Shape Data shown on the shapes of a page.
// Stored per page (Page::graphics) and shared by the team:
//   {"items": [ {"type": "text",  "key": "ip_address", "position": "below", "label": false},
//               {"type": "color", "key": "vendor", "map": {"Cisco": "#2563EB"}},   // fill by value
//               {"type": "icon",  "key": "status", "map": {"up": "ok", "down": "error"}},
//               {"type": "bar",   "key": "utilization", "min": 0, "max": 100, "position": "right"} ],
//    "legend": true}
// Values match case-insensitively. A colour item without a map colours every
// distinct value from a fixed palette (stable: values sorted). Icons: ok, warning,
// error, info, off. Applies to shapes, not containers or connectors.

#include <QColor>
#include <QHash>
#include <QJsonObject>
#include <QMap>
#include <QString>
#include <QStringList>
#include <QVector>

namespace visio {

struct GraphicItem {
    enum class Type { Text, Color, Icon, Bar };
    Type type = Type::Text;
    QString key;
    QString position = QStringLiteral("below"); // text / bar: below | above | right | inside
    bool showLabel = false;                      // text: "key: value"
    QMap<QString, QString> map;                  // value -> "#RRGGBB" (color) / icon name (icon)
    double min = 0.0;                            // bar
    double max = 100.0;

    static GraphicItem fromJson(const QJsonObject& o);
    QJsonObject toJson() const;
    static QString typeName(Type t); // "text" | "color" | "icon" | "bar"
    QString describe() const;        // "Text: ip_address (below)"
};

struct DataGraphics {
    QVector<GraphicItem> items;
    bool legend = true;

    static DataGraphics fromJson(const QJsonObject& o);
    QJsonObject toJson() const;
    bool isEmpty() const { return items.isEmpty(); }
};

// What one shape shows.
struct Decoration {
    struct Text {
        QString text;
        QString position;
    };
    QColor fill;           // invalid = the shape's own fill
    QVector<Text> texts;
    QString icon;          // "" = none
    double bar = -1.0;     // 0..1, < 0 = none
    QString barPosition;
    QString barText;
    bool isEmpty() const { return !fill.isValid() && texts.isEmpty() && icon.isEmpty() && bar < 0.0; }
};

// autoColors: item key -> value (lower case) -> colour, for colour items without a map.
using AutoColors = QHash<QString, QMap<QString, QString>>;

Decoration decorate(const DataGraphics& graphics, const QJsonObject& data, const AutoColors& autoColors);
// Stable palette colours for the distinct values (sorted, case-insensitive).
QMap<QString, QString> autoPalette(QStringList values);
QStringList iconNames(); // ok, warning, error, info, off
QColor iconColor(const QString& icon);

} // namespace visio
