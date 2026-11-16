#pragma once
// Conversions between Qt geometry and the Qt-free visio::core types.

#include "core/Geometry.h"

#include <QLineF>
#include <QPointF>
#include <QPolygonF>
#include <QRectF>
#include <QString>
#include <QVector>

#include <vector>

namespace visio {

inline core::Point toCore(const QPointF& p) { return {p.x(), p.y()}; }
inline core::Rect toCore(const QRectF& r) { return {r.x(), r.y(), r.width(), r.height()}; }
inline QPointF toQt(const core::Point& p) { return {p.x, p.y}; }
inline QRectF toQt(const core::Rect& r) { return {r.x, r.y, r.w, r.h}; }
inline QLineF toQt(const core::Segment& s) { return {toQt(s.a), toQt(s.b)}; }

inline QPolygonF toQtPolygon(const std::vector<core::Point>& pts)
{
    QPolygonF poly;
    poly.reserve(static_cast<int>(pts.size()));
    for (const core::Point& p : pts)
        poly.append(toQt(p));
    return poly;
}

inline QVector<QLineF> toQtLines(const std::vector<core::Segment>& segs)
{
    QVector<QLineF> out;
    out.reserve(static_cast<int>(segs.size()));
    for (const core::Segment& s : segs)
        out.append(toQt(s));
    return out;
}

inline QString portName(core::PortSide side) { return QString::fromLatin1(core::portSideName(side)); }

inline core::PortSide parsePort(const QString& name, core::PortSide fallback = core::PortSide::East)
{
    core::PortSide side = fallback;
    const QByteArray latin = name.trimmed().toUpper().toLatin1();
    if (!core::parsePortSide(std::string_view(latin.constData(), static_cast<std::size_t>(latin.size())), side))
        return fallback;
    return side;
}

} // namespace visio
