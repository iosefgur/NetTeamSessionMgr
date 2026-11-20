#include "model/DataGraphics.h"

#include "model/Validator.h" // dataText

#include <QJsonArray>
#include <QSet>

#include <algorithm>

namespace visio {

namespace {
GraphicItem::Type typeFrom(const QString& s)
{
    if (s == QLatin1String("color"))
        return GraphicItem::Type::Color;
    if (s == QLatin1String("icon"))
        return GraphicItem::Type::Icon;
    if (s == QLatin1String("bar"))
        return GraphicItem::Type::Bar;
    return GraphicItem::Type::Text;
}

QString lookup(const QMap<QString, QString>& map, const QString& value)
{
    const QString v = value.trimmed().toLower();
    for (auto it = map.constBegin(); it != map.constEnd(); ++it)
        if (it.key().trimmed().toLower() == v)
            return it.value();
    return {};
}
} // namespace

QString GraphicItem::typeName(Type t)
{
    switch (t) {
    case Type::Color: return QStringLiteral("color");
    case Type::Icon: return QStringLiteral("icon");
    case Type::Bar: return QStringLiteral("bar");
    case Type::Text: break;
    }
    return QStringLiteral("text");
}

GraphicItem GraphicItem::fromJson(const QJsonObject& o)
{
    GraphicItem g;
    g.type = typeFrom(o.value(QStringLiteral("type")).toString());
    g.key = o.value(QStringLiteral("key")).toString();
    g.position = o.value(QStringLiteral("position")).toString(g.type == Type::Bar ? QStringLiteral("right")
                                                                                  : QStringLiteral("below"));
    g.showLabel = o.value(QStringLiteral("label")).toBool(false);
    const QJsonObject map = o.value(QStringLiteral("map")).toObject();
    for (auto it = map.constBegin(); it != map.constEnd(); ++it)
        g.map.insert(it.key(), it.value().toString());
    g.min = o.value(QStringLiteral("min")).toDouble(0.0);
    g.max = o.value(QStringLiteral("max")).toDouble(100.0);
    return g;
}

QJsonObject GraphicItem::toJson() const
{
    QJsonObject o{{QStringLiteral("type"), typeName(type)}, {QStringLiteral("key"), key}};
    if (type == Type::Text || type == Type::Bar)
        o.insert(QStringLiteral("position"), position);
    if (type == Type::Text && showLabel)
        o.insert(QStringLiteral("label"), true);
    if ((type == Type::Color || type == Type::Icon) && !map.isEmpty()) {
        QJsonObject m;
        for (auto it = map.constBegin(); it != map.constEnd(); ++it)
            m.insert(it.key(), it.value());
        o.insert(QStringLiteral("map"), m);
    }
    if (type == Type::Bar) {
        o.insert(QStringLiteral("min"), min);
        o.insert(QStringLiteral("max"), max);
    }
    return o;
}

QString GraphicItem::describe() const
{
    switch (type) {
    case Type::Text: return QObject::tr("Text: %1 (%2)").arg(key, position);
    case Type::Color:
        return map.isEmpty() ? QObject::tr("Color by value: %1 (automatic)").arg(key)
                             : QObject::tr("Color by value: %1 (%n value(s))", nullptr, int(map.size())).arg(key);
    case Type::Icon: return QObject::tr("Icon set: %1").arg(key);
    case Type::Bar: return QObject::tr("Data bar: %1 (%2..%3)").arg(key).arg(min).arg(max);
    }
    return key;
}

DataGraphics DataGraphics::fromJson(const QJsonObject& o)
{
    DataGraphics d;
    for (const QJsonValue& v : o.value(QStringLiteral("items")).toArray()) {
        GraphicItem g = GraphicItem::fromJson(v.toObject());
        if (!g.key.isEmpty())
            d.items.append(g);
    }
    d.legend = o.value(QStringLiteral("legend")).toBool(true);
    return d;
}

QJsonObject DataGraphics::toJson() const
{
    if (items.isEmpty())
        return {};
    QJsonArray arr;
    for (const GraphicItem& g : items)
        arr.append(g.toJson());
    return QJsonObject{{QStringLiteral("items"), arr}, {QStringLiteral("legend"), legend}};
}

Decoration decorate(const DataGraphics& graphics, const QJsonObject& data, const AutoColors& autoColors)
{
    Decoration d;
    for (const GraphicItem& g : graphics.items) {
        const QString value = dataText(data, g.key);
        switch (g.type) {
        case GraphicItem::Type::Text:
            if (!value.isEmpty())
                d.texts.append({g.showLabel ? QStringLiteral("%1: %2").arg(g.key, value) : value, g.position});
            break;
        case GraphicItem::Type::Color: {
            if (value.isEmpty() || d.fill.isValid())
                break;
            const QString c = g.map.isEmpty() ? autoColors.value(g.key).value(value.trimmed().toLower())
                                              : lookup(g.map, value);
            if (const QColor color = QColor::fromString(c); color.isValid())
                d.fill = color;
            break;
        }
        case GraphicItem::Type::Icon:
            if (!value.isEmpty() && d.icon.isEmpty())
                d.icon = lookup(g.map, value);
            break;
        case GraphicItem::Type::Bar: {
            bool ok = false;
            const double v = value.toDouble(&ok);
            if (ok && d.bar < 0.0 && g.max > g.min) {
                d.bar = std::clamp((v - g.min) / (g.max - g.min), 0.0, 1.0);
                d.barPosition = g.position;
                d.barText = value;
            }
            break;
        }
        }
    }
    return d;
}

QMap<QString, QString> autoPalette(QStringList values)
{
    // Light, distinguishable fills (shape text stays readable on them).
    static const QStringList palette{
        QStringLiteral("#BFDBFE"), QStringLiteral("#BBF7D0"), QStringLiteral("#FDE68A"), QStringLiteral("#FECACA"),
        QStringLiteral("#DDD6FE"), QStringLiteral("#A5F3FC"), QStringLiteral("#FBCFE8"), QStringLiteral("#FED7AA"),
        QStringLiteral("#D9F99D"), QStringLiteral("#E5E7EB"), QStringLiteral("#C7D2FE"), QStringLiteral("#99F6E4")};
    QSet<QString> seen;
    QStringList distinct;
    for (const QString& v : values) {
        const QString k = v.trimmed().toLower();
        if (!k.isEmpty() && !seen.contains(k)) {
            seen.insert(k);
            distinct.append(k);
        }
    }
    std::sort(distinct.begin(), distinct.end());
    QMap<QString, QString> out;
    for (int i = 0; i < distinct.size(); ++i)
        out.insert(distinct[i], palette[i % palette.size()]);
    return out;
}

QStringList iconNames()
{
    return {QStringLiteral("ok"), QStringLiteral("warning"), QStringLiteral("error"), QStringLiteral("info"),
            QStringLiteral("off")};
}

QColor iconColor(const QString& icon)
{
    if (icon == QLatin1String("ok"))
        return QColor(0x16, 0xA3, 0x4A);
    if (icon == QLatin1String("warning"))
        return QColor(0xF5, 0x9E, 0x0B);
    if (icon == QLatin1String("error"))
        return QColor(0xDC, 0x26, 0x26);
    if (icon == QLatin1String("info"))
        return QColor(0x25, 0x63, 0xEB);
    return QColor(0x94, 0xA3, 0xB8); // off
}

} // namespace visio
