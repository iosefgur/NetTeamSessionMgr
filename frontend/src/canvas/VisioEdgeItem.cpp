#include "canvas/VisioEdgeItem.h"

#include "canvas/TextStyle.h"
#include "canvas/CoreAdapters.h"
#include "canvas/VisioScene.h"

#include <QFontMetricsF>
#include <QGraphicsSceneMouseEvent>
#include <QStyleOptionGraphicsItem>
#include <QJsonArray>
#include <QPainter>
#include <QPainterPathStroker>

#include <algorithm>

namespace visio {

namespace {

QFont edgeBadgeFont()
{
    QFont f;
    f.setPointSizeF(8.0);
    f.setBold(true);
    return f;
}

constexpr qreal kArrowSize = 9.0;

QFont edgeLabelFont(const QJsonObject& props)
{
    QFont f;
    f.setPointSizeF(9.0);
    return fontFromProperties(props, f);
}

} // namespace

VisioEdgeItem::VisioEdgeItem(const QString& id, const EdgeEndpoints& endpoints, QGraphicsItem* parent)
    : QGraphicsPathItem(parent)
    , m_id(id)
    , m_endpoints(endpoints)
{
    setFlag(ItemIsSelectable);
    setZValue(-5.0); // above containers, below nodes
    setPen(QPen(QColor(0x33, 0x41, 0x55), 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
}

core::PortSide VisioEdgeItem::sourceSide() const { return parsePort(m_endpoints.sourcePort, core::PortSide::East); }
core::PortSide VisioEdgeItem::targetSide() const { return parsePort(m_endpoints.targetPort, core::PortSide::West); }

void VisioEdgeItem::applyProperties(const QJsonObject& props)
{
    prepareGeometryChange(); // label / width may change the bounding rect
    for (auto it = props.constBegin(); it != props.constEnd(); ++it) {
        if (it.value().isNull() || it.value().isUndefined())
            m_props.remove(it.key());
        else
            m_props.insert(it.key(), it.value());
    }
    QColor color = QColor::fromString(m_props.value(QStringLiteral("line_color")).toString());
    if (!color.isValid())
        color = QColor(0x33, 0x41, 0x55);
    const qreal width = std::clamp(m_props.value(QStringLiteral("line_width")).toDouble(2.0), 0.5, 12.0);
    QPen p(color, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    const QString pattern = m_props.value(QStringLiteral("line_pattern")).toString();
    if (pattern == QLatin1String("dash"))
        p.setStyle(Qt::DashLine);
    else if (pattern == QLatin1String("dot"))
        p.setStyle(Qt::DotLine);
    else if (pattern == QLatin1String("dashdot"))
        p.setStyle(Qt::DashDotLine);
    setPen(p);
    update();
}

QString VisioEdgeItem::routingStyle() const
{
    const QString s = m_props.value(QStringLiteral("style")).toString();
    if (s == QLatin1String("straight") || s == QLatin1String("curved"))
        return s;
    return QStringLiteral("orthogonal");
}

QStringList VisioEdgeItem::arrowKinds()
{
    return {QStringLiteral("none"), QStringLiteral("arrow"), QStringLiteral("open"), QStringLiteral("diamond"),
            QStringLiteral("circle")};
}

QPolygonF VisioEdgeItem::manualWaypoints() const
{
    // Accept [{"x":..,"y":..}, ...] and [[x, y], ...].
    QPolygonF pts;
    const QJsonArray arr = m_props.value(QStringLiteral("waypoints")).toArray();
    for (const QJsonValue& v : arr) {
        if (v.isObject()) {
            const QJsonObject o = v.toObject();
            pts.append(QPointF(o.value(QStringLiteral("x")).toDouble(), o.value(QStringLiteral("y")).toDouble()));
        } else if (v.isArray()) {
            const QJsonArray a = v.toArray();
            if (a.size() >= 2)
                pts.append(QPointF(a.at(0).toDouble(), a.at(1).toDouble()));
        }
    }
    return pts;
}

QPolygonF VisioEdgeItem::currentInteriorPoints() const
{
    if (m_route.size() <= 2)
        return {};
    return m_route.mid(1, m_route.size() - 2);
}

QJsonArray VisioEdgeItem::waypointsToJson(const QPolygonF& pts)
{
    QJsonArray arr;
    for (const QPointF& p : pts)
        arr.append(QJsonObject{{QStringLiteral("x"), p.x()}, {QStringLiteral("y"), p.y()}});
    return arr;
}

void VisioEdgeItem::setLockState(const QString& lockedBy, bool local)
{
    prepareGeometryChange(); // badge changes the bounding rect
    m_lockedBy = lockedBy;
    m_hasLocalLock = local && !lockedBy.isEmpty();
    update();
}

void VisioEdgeItem::setRoute(const QPolygonF& polyline)
{
    prepareGeometryChange();
    m_route = polyline;
    QPainterPath plain;
    if (!polyline.isEmpty()) {
        plain.moveTo(polyline.first());
        for (int i = 1; i < polyline.size(); ++i)
            plain.lineTo(polyline.at(i));
    }
    setPath(plain);
    m_jumps.clear(); // recomputed by the scene once routing settles
    m_hopPath = QPainterPath();
    if (auto* vs = qobject_cast<VisioScene*>(scene()))
        vs->scheduleLineJumps();
}

bool VisioEdgeItem::showsHandles() const
{
    const auto* vs = qobject_cast<const VisioScene*>(scene());
    return vs && vs->singleSelection() == m_id && !isLockedByOther() && m_route.size() >= 2 && !vs->isExporting();
}

QPointF VisioEdgeItem::segmentHandle(int segment) const
{
    return (m_route.at(segment) + m_route.at(segment + 1)) / 2.0;
}

VisioEdgeItem::Handle VisioEdgeItem::handleAt(const QPointF& scenePos, int* segment) const
{
    if (!showsHandles())
        return Handle::None;
    const auto* vs = qobject_cast<const VisioScene*>(scene());
    const qreal r = 7.0 / (vs ? vs->viewScale() : 1.0);
    if (QLineF(scenePos, m_route.first()).length() <= r)
        return Handle::Source;
    if (QLineF(scenePos, m_route.last()).length() <= r)
        return Handle::Target;
    if (routingStyle() == QLatin1String("orthogonal") || routingStyle().isEmpty()) {
        // Inner segments only: the first and the last stay attached to their ports.
        for (int k = 1; k + 2 < m_route.size(); ++k)
            if (QLineF(scenePos, segmentHandle(k)).length() <= r) {
                if (segment)
                    *segment = k;
                return Handle::Segment;
            }
    }
    return Handle::None;
}

void VisioEdgeItem::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
    auto* vs = qobject_cast<VisioScene*>(scene());
    int segment = -1;
    const Handle h = event->button() == Qt::LeftButton ? handleAt(event->scenePos(), &segment) : Handle::None;
    if (!vs || h == Handle::None) {
        QGraphicsPathItem::mousePressEvent(event);
        return;
    }
    event->accept();
    m_drag = h;
    m_pressPos = event->scenePos();
    if (h == Handle::Segment) {
        m_dragSegment = segment;
        m_dragStart = m_route;
    } else {
        vs->beginReattach(this, h == Handle::Source);
    }
}

void VisioEdgeItem::mouseMoveEvent(QGraphicsSceneMouseEvent* event)
{
    auto* vs = qobject_cast<VisioScene*>(scene());
    if (!vs || m_drag == Handle::None) {
        QGraphicsPathItem::mouseMoveEvent(event);
        return;
    }
    if (m_drag != Handle::Segment) {
        vs->updateConnection(event->scenePos());
        return;
    }
    // Move the segment across its direction; its neighbours stretch to follow.
    QPolygonF r = m_dragStart;
    const QPointF a = r.at(m_dragSegment), b = r.at(m_dragSegment + 1);
    QPointF d = event->scenePos() - m_pressPos;
    if (vs->snapToGrid())
        d = QPointF(std::round(d.x() / VisioScene::kGridSize) * VisioScene::kGridSize,
                    std::round(d.y() / VisioScene::kGridSize) * VisioScene::kGridSize);
    const bool horizontal = std::abs(a.y() - b.y()) < std::abs(a.x() - b.x());
    const QPointF shift = horizontal ? QPointF(0, d.y()) : QPointF(d.x(), 0);
    r[m_dragSegment] += shift;
    r[m_dragSegment + 1] += shift;
    setRoute(r); // preview only; saved on release
}

void VisioEdgeItem::mouseReleaseEvent(QGraphicsSceneMouseEvent* event)
{
    auto* vs = qobject_cast<VisioScene*>(scene());
    const Handle h = std::exchange(m_drag, Handle::None);
    if (!vs || h == Handle::None) {
        QGraphicsPathItem::mouseReleaseEvent(event);
        return;
    }
    if (h != Handle::Segment) {
        vs->finishConnection(event->scenePos()); // re-attach (or nothing when not over a port)
        return;
    }
    if (m_route == m_dragStart)
        return;
    vs->requestWaypoints(this, m_route.mid(1, m_route.size() - 2)); // the interior points
}

void VisioEdgeItem::setJumps(const QVector<QVector<qreal>>& perSegment, qreal radius)
{
    if (perSegment == m_jumps && radius == m_jumpRadius)
        return;
    // Hops stay inside the connector's margin: no geometry change (re-indexing
    // thousands of connectors is what made hops expensive), just a repaint.
    m_jumps = perSegment;
    m_jumpRadius = radius;
    rebuildHopPath();
    update();
}

int VisioEdgeItem::jumpCount() const
{
    int n = 0;
    for (const auto& seg : m_jumps)
        n += int(seg.size());
    return n;
}

void VisioEdgeItem::rebuildHopPath()
{
    m_hopPath = QPainterPath();
    if (m_jumps.isEmpty() || m_route.isEmpty() || m_jumpRadius <= 0.0)
        return;
    m_hopPath.moveTo(m_route.first());
    for (int i = 1; i < m_route.size(); ++i) {
        const QPointF a = m_route.at(i - 1), b = m_route.at(i);
        const QVector<qreal> hops = i - 1 < m_jumps.size() ? m_jumps.at(i - 1) : QVector<qreal>();
        const qreal len = QLineF(a, b).length();
        if (!hops.isEmpty() && len > 0.0) {
            const QPointF d = (b - a) / len;
            // The hop bulges up (or left for vertical segments), like Visio.
            QPointF n(d.y(), -d.x());
            if (n.y() > 1e-9 || (std::abs(n.y()) <= 1e-9 && n.x() > 0))
                n = -n;
            const qreal r = m_jumpRadius, k = r * 4.0 / 3.0; // cubic ~ half circle
            for (const qreal t : hops) {
                const QPointF s = a + d * (t - r), e = a + d * (t + r);
                m_hopPath.lineTo(s);
                m_hopPath.cubicTo(s + n * k, e + n * k, e);
            }
        }
        m_hopPath.lineTo(b);
    }
}

QRectF VisioEdgeItem::badgeRect() const
{
    if (!isLockedByOther() || m_route.size() < 2)
        return {};
    const QPointF mid = path().pointAtPercent(0.5);
    const QFontMetricsF fm(edgeBadgeFont());
    const QString text = QStringLiteral("Locked: %1").arg(m_lockedBy);
    const qreal w = fm.horizontalAdvance(text) + 12.0;
    const qreal h = fm.height() + 4.0;
    return {mid.x() - w / 2.0, mid.y() - h - 6.0, w, h};
}

QRectF VisioEdgeItem::labelRect() const
{
    const QString text = m_props.value(QStringLiteral("label")).toString();
    if (text.isEmpty() || m_route.size() < 2)
        return {};
    const QPointF mid = path().pointAtPercent(0.5);
    const QFontMetricsF fm(edgeLabelFont(m_props));
    const qreal w = fm.horizontalAdvance(text) + 8.0;
    const qreal h = fm.height() + 2.0;
    return {mid.x() - w / 2.0, mid.y() - h / 2.0, w, h};
}

QRectF VisioEdgeItem::boundingRect() const
{
    const qreal m = kArrowSize + 4 + pen().widthF() * 2;
    QRectF r = path().boundingRect().adjusted(-m, -m, m, m);
    const QRectF b = badgeRect();
    if (!b.isNull())
        r = r.united(b.adjusted(-1, -1, 1, 1));
    const QRectF l = labelRect();
    if (!l.isNull())
        r = r.united(l.adjusted(-1, -1, 1, 1));
    return r;
}

void VisioEdgeItem::drawArrow(QPainter* painter, const QPointF& tip, const QPointF& from, const QString& kind,
                              const QColor& color) const
{
    const QLineF seg(from, tip);
    if (kind == QLatin1String("none") || seg.length() < 0.1)
        return;
    const qreal size = kArrowSize + pen().widthF();
    const QPointF dir = (tip - from) / seg.length();
    const QPointF perp(-dir.y(), dir.x());
    painter->save();
    painter->setPen(QPen(color, std::max(1.0, pen().widthF() * 0.75)));
    if (kind == QLatin1String("circle")) {
        painter->setBrush(color);
        painter->drawEllipse(tip - dir * (size * 0.4), size * 0.4, size * 0.4);
    } else if (kind == QLatin1String("diamond")) {
        painter->setBrush(Qt::white);
        QPolygonF d;
        d << tip << tip - dir * (size * 0.6) + perp * (size * 0.4) << tip - dir * (size * 1.2)
          << tip - dir * (size * 0.6) - perp * (size * 0.4);
        painter->drawPolygon(d);
    } else if (kind == QLatin1String("open")) {
        painter->setBrush(Qt::NoBrush);
        painter->drawLine(tip, tip - dir * size + perp * (size * 0.5));
        painter->drawLine(tip, tip - dir * size - perp * (size * 0.5));
    } else { // filled arrow
        painter->setPen(Qt::NoPen);
        painter->setBrush(color);
        QPolygonF head;
        head << tip << tip - dir * size + perp * (size * 0.45) << tip - dir * size - perp * (size * 0.45);
        painter->drawPolygon(head);
    }
    painter->restore();
}

QPainterPath VisioEdgeItem::shape() const
{
    QPainterPathStroker stroker;
    stroker.setWidth(10.0); // easier to click than a 2px line
    return stroker.createStroke(path());
}

void VisioEdgeItem::paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget*)
{
    if (m_route.size() < 2)
        return;
    painter->setRenderHint(QPainter::Antialiasing);

    QPen p = pen();
    const auto* vs = qobject_cast<const VisioScene*>(scene());
    const bool exporting = vs && vs->isExporting();
    if (exporting) {
        // file export: the connector's own look only
    } else if (isLockedByOther()) {
        p = QPen(QColor(0xDC, 0x26, 0x26), 2.0, Qt::DashLine);
    } else if (m_hasLocalLock || isSelected()) {
        p.setColor(QColor(0x25, 0x63, 0xEB));
    }
    painter->setPen(p);
    painter->setBrush(Qt::NoBrush);
    // Hops smaller than ~2 screen pixels are invisible but costly to draw (thousands
    // of curves on a zoomed-out network): draw the plain route then.
    const qreal lod = option ? option->levelOfDetailFromTransform(painter->worldTransform()) : 1.0;
    painter->drawPath(!m_hopPath.isEmpty() && m_jumpRadius * lod >= 2.0 ? m_hopPath : path());

    if (showsHandles()) {
        // Ends: re-attach; inner segment middles: reshape.
        const qreal r = 4.5 / (vs ? vs->viewScale() : 1.0);
        painter->save();
        painter->setPen(QPen(QColor(0x25, 0x63, 0xEB), 0));
        painter->setBrush(QColor(0x22, 0xC5, 0x5E));
        for (const QPointF& end : {m_route.first(), m_route.last()})
            painter->drawRect(QRectF(end.x() - r, end.y() - r, 2 * r, 2 * r));
        painter->setBrush(Qt::white);
        if (routingStyle() == QLatin1String("orthogonal") || routingStyle().isEmpty())
            for (int k = 1; k + 2 < m_route.size(); ++k)
                painter->drawEllipse(segmentHandle(k), r * 0.8, r * 0.8);
        painter->restore();
    }
    drawArrow(painter, m_route.last(), m_route.at(m_route.size() - 2),
              m_props.value(QStringLiteral("end_arrow")).toString(QStringLiteral("arrow")), p.color());
    drawArrow(painter, m_route.first(), m_route.at(1),
              m_props.value(QStringLiteral("begin_arrow")).toString(QStringLiteral("none")), p.color());

    const QRectF lr = labelRect();
    if (!lr.isNull()) {
        painter->setPen(Qt::NoPen);
        painter->setBrush(QColor(255, 255, 255, 230));
        painter->drawRect(lr);
        painter->setPen(textColorFromProperties(m_props, QColor(0x1E, 0x29, 0x3B)));
        painter->setFont(edgeLabelFont(m_props));
        painter->drawText(lr, Qt::AlignCenter, m_props.value(QStringLiteral("label")).toString());
    }

    // Manual waypoints get small square handles.
    if (!exporting && hasManualWaypoints() && isSelected()) {
        painter->setPen(QPen(QColor(0x25, 0x63, 0xEB), 1.0));
        painter->setBrush(Qt::white);
        for (const QPointF& w : manualWaypoints())
            painter->drawRect(QRectF(w.x() - 3, w.y() - 3, 6, 6));
    }

    const QRectF badge = badgeRect();
    if (!exporting && !badge.isNull()) {
        painter->setPen(Qt::NoPen);
        painter->setBrush(QColor(0xDC, 0x26, 0x26));
        painter->drawRoundedRect(badge, 4, 4);
        painter->setPen(Qt::white);
        painter->setFont(edgeBadgeFont());
        painter->drawText(badge, Qt::AlignCenter, QStringLiteral("Locked: %1").arg(m_lockedBy));
    }
}

} // namespace visio
