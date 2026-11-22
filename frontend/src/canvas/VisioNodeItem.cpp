#include "canvas/VisioNodeItem.h"

#include <QSet>

#include "canvas/TextStyle.h"
#include "canvas/CoreAdapters.h"
#include "canvas/VisioScene.h"
#include "core/GuideSnap.h"
#include "model/GraphTypes.h"
#include "model/DataGraphics.h"
#include "model/Pages.h"

#include <QCursor>
#include <QFontMetricsF>
#include <QJsonArray>
#include <QGraphicsSceneHoverEvent>
#include <QGraphicsSceneMouseEvent>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>

namespace visio {

namespace {

QFont badgeFont()
{
    QFont f;
    f.setPointSizeF(8.0);
    f.setBold(true);
    return f;
}

QColor shapeColor(const QString& shape)
{
    if (shape == QLatin1String("router"))
        return QColor(0x0E, 0xA5, 0xE9);
    if (shape == QLatin1String("switch"))
        return QColor(0x10, 0xB9, 0x81);
    if (shape == QLatin1String("firewall"))
        return QColor(0xF9, 0x73, 0x16);
    if (shape == QLatin1String("server"))
        return QColor(0x63, 0x66, 0xF1);
    if (shape == QLatin1String("workstation"))
        return QColor(0x8B, 0x5C, 0xF6);
    if (shape == QLatin1String("access_point"))
        return QColor(0xEC, 0x48, 0x99);
    if (shape == QLatin1String("database"))
        return QColor(0xD9, 0x77, 0x06);
    if (shape == QLatin1String("cloud"))
        return QColor(0x38, 0xBD, 0xF8);
    return QColor(0x64, 0x74, 0x8B);
}

QColor colorProp(const QJsonObject& props, const char* key, const QColor& fallback)
{
    const QColor c = QColor::fromString(props.value(QLatin1String(key)).toString());
    return c.isValid() ? c : fallback;
}

// Outline of the "basic" shapes, which are drawn as the shape body itself.
QPainterPath basicShapePath(const QString& shape, const QRectF& r)
{
    QPainterPath p;
    if (shape == QLatin1String("ellipse")) {
        p.addEllipse(r);
    } else if (shape == QLatin1String("rounded")) {
        const qreal rad = std::min(r.width(), r.height()) * 0.2;
        p.addRoundedRect(r, rad, rad);
    } else if (shape == QLatin1String("diamond")) {
        QPolygonF poly;
        poly << QPointF(r.center().x(), r.top()) << QPointF(r.right(), r.center().y())
             << QPointF(r.center().x(), r.bottom()) << QPointF(r.left(), r.center().y());
        p.addPolygon(poly);
        p.closeSubpath();
    } else if (shape == QLatin1String("cloud")) {
        const qreal w = r.width(), h = r.height();
        p.moveTo(r.left() + w * 0.25, r.bottom() - h * 0.1);
        p.cubicTo(r.left() - w * 0.05, r.bottom() - h * 0.1, r.left() - w * 0.02, r.top() + h * 0.4,
                  r.left() + w * 0.2, r.top() + h * 0.42);
        p.cubicTo(r.left() + w * 0.18, r.top() + h * 0.05, r.left() + w * 0.5, r.top() - h * 0.02,
                  r.left() + w * 0.58, r.top() + h * 0.22);
        p.cubicTo(r.left() + w * 0.7, r.top() + h * 0.02, r.right() - w * 0.05, r.top() + h * 0.2,
                  r.right() - w * 0.15, r.top() + h * 0.45);
        p.cubicTo(r.right() + w * 0.05, r.top() + h * 0.5, r.right() + w * 0.02, r.bottom() - h * 0.1,
                  r.right() - w * 0.2, r.bottom() - h * 0.1);
        p.closeSubpath();
    } else if (shape == QLatin1String("database")) {
        const qreal e = std::min(r.height() * 0.3, r.width() * 0.25);
        p.moveTo(r.left(), r.top() + e / 2);
        p.lineTo(r.left(), r.bottom() - e / 2);
        p.arcTo(QRectF(r.left(), r.bottom() - e, r.width(), e), 180, 180);
        p.lineTo(r.right(), r.top() + e / 2);
        p.arcTo(QRectF(r.left(), r.top(), r.width(), e), 0, 180);
        p.closeSubpath();
        p.addEllipse(QRectF(r.left(), r.top(), r.width(), e));
    } else { // rectangle, text, unknown
        p.addRect(r);
    }
    return p;
}

Qt::PenStyle penStyleFor(const QString& pattern)
{
    if (pattern == QLatin1String("dash"))
        return Qt::DashLine;
    if (pattern == QLatin1String("dot"))
        return Qt::DotLine;
    if (pattern == QLatin1String("dashdot"))
        return Qt::DashDotLine;
    return Qt::SolidLine;
}

const core::PortSide kAllPorts[4] = {core::PortSide::North, core::PortSide::South, core::PortSide::East,
                                     core::PortSide::West};

} // namespace

// ---------------------------------------------------------------------------
// LockBadgeItem
// ---------------------------------------------------------------------------

LockBadgeItem::LockBadgeItem(QGraphicsItem* parent)
    : QGraphicsItem(parent)
{
    setZValue(100.0);
    setAcceptedMouseButtons(Qt::NoButton);
    setVisible(false);
}

void LockBadgeItem::setText(const QString& text)
{
    prepareGeometryChange();
    m_text = text;
    const QFontMetricsF fm(badgeFont());
    const qreal w = fm.horizontalAdvance(m_text) + 12.0;
    const qreal h = fm.height() + 4.0;
    m_rect = QRectF(-w / 2.0, -h, w, h); // anchored at bottom-centre
    update();
}

QRectF LockBadgeItem::boundingRect() const { return m_rect.adjusted(-1, -1, 1, 1); }

void LockBadgeItem::paint(QPainter* painter, const QStyleOptionGraphicsItem*, QWidget*)
{
    if (const auto* vs = qobject_cast<const VisioScene*>(scene()); vs && vs->isExporting())
        return;
    painter->setRenderHint(QPainter::Antialiasing);
    painter->setPen(Qt::NoPen);
    painter->setBrush(QColor(0xDC, 0x26, 0x26));
    painter->drawRoundedRect(m_rect, 4, 4);
    painter->setPen(Qt::white);
    painter->setFont(badgeFont());
    painter->drawText(m_rect, Qt::AlignCenter, m_text);
}

// ---------------------------------------------------------------------------
// VisioNodeItem
// ---------------------------------------------------------------------------

VisioNodeItem::VisioNodeItem(const QString& id, const QString& objectType, QGraphicsItem* parent)
    : QGraphicsItem(parent)
    , m_id(id)
    , m_objectType(objectType)
    , m_badge(new LockBadgeItem(this))
{
    setFlags(ItemIsSelectable | ItemSendsGeometryChanges | ItemSendsScenePositionChanges);
    setAcceptHoverEvents(true);
    setZValue(isContainer() ? -10.0 : 0.0);
}

bool VisioNodeItem::isContainer() const { return m_objectType == kTypeContainer; }

VisioScene* VisioNodeItem::visioScene() const { return qobject_cast<VisioScene*>(scene()); }

QString VisioNodeItem::label() const
{
    // No label at all: show the kind ("router"). An explicitly empty label stays
    // empty (imported drawings: lines and boxes without text).
    const QJsonValue l = m_props.value(QStringLiteral("label"));
    return l.isUndefined() ? shapeName() : l.toString();
}

QString VisioNodeItem::shapeName() const
{
    const QString s = m_props.value(QStringLiteral("shape")).toString();
    if (!s.isEmpty())
        return s;
    return isContainer() ? QStringLiteral("container") : QStringLiteral("router");
}

QString VisioNodeItem::linkTarget() const { return m_props.value(kLinkTargetKey).toString(); }

bool VisioNodeItem::isCollapsed() const
{
    return isContainer() && m_props.value(QStringLiteral("collapsed")).toBool(false);
}

QSizeF VisioNodeItem::defaultSize(const QString& shape)
{
    if (shape == QLatin1String("container"))
        return {320.0, 220.0};
    if (shape == QLatin1String("text"))
        return {120.0, 40.0};
    return {120.0, 80.0};
}

const QStringList& VisioNodeItem::knownShapes()
{
    static const QStringList shapes{
        QStringLiteral("router"),   QStringLiteral("switch"),      QStringLiteral("firewall"),
        QStringLiteral("server"),   QStringLiteral("workstation"), QStringLiteral("access_point"),
        QStringLiteral("database"), QStringLiteral("cloud"),       QStringLiteral("rectangle"),
        QStringLiteral("rounded"),  QStringLiteral("ellipse"),     QStringLiteral("diamond"),
        QStringLiteral("text"),     QStringLiteral("container")};
    return shapes;
}

bool VisioNodeItem::isBasicShape(const QString& shape)
{
    static const QStringList basic{QStringLiteral("rectangle"), QStringLiteral("rounded"), QStringLiteral("ellipse"),
                                   QStringLiteral("diamond"),   QStringLiteral("text"),    QStringLiteral("cloud"),
                                   QStringLiteral("database")};
    return basic.contains(shape);
}

Qt::PenStyle VisioNodeItem::penStyle(const QString& pattern) { return penStyleFor(pattern); }

qreal VisioNodeItem::baseZ() const
{
    return (isContainer() ? -10.0 : 0.0) + m_props.value(QStringLiteral("z_index")).toDouble(0.0);
}

QSizeF VisioNodeItem::size() const
{
    const QSizeF def = defaultSize(shapeName());
    const qreal w = m_props.value(QStringLiteral("width")).toDouble(def.width());
    const qreal h = m_props.value(QStringLiteral("height")).toDouble(def.height());
    return {w > 1.0 ? w : def.width(), h > 1.0 ? h : def.height()};
}

QRectF VisioNodeItem::bodyRect() const
{
    const QSizeF s = size();
    if (isCollapsed())
        return {0.0, 0.0, s.width(), kHeaderHeight};
    return {0.0, 0.0, s.width(), s.height()};
}

QRectF VisioNodeItem::boundingRect() const
{
    const qreal m = kPortRadius + 2.0;
    const QRectF r = bodyRect().adjusted(-m, -m, m, m);
    // Data graphics draw callouts around the shape (above / below / right).
    if (const VisioScene* vs = visioScene(); vs && vs->dataGraphicsActive() && !isContainer())
        return r.adjusted(-12.0, -24.0, 110.0, 56.0);
    return r;
}

void VisioNodeItem::dataGraphicsChanged()
{
    prepareGeometryChange();
    update();
}

QJsonObject VisioNodeItem::geometryProperties() const
{
    return QJsonObject{{QStringLiteral("x"), pos().x()}, {QStringLiteral("y"), pos().y()}};
}

void VisioNodeItem::applyProperties(const QJsonObject& props)
{
    prepareGeometryChange();
    const bool wasCollapsed = isCollapsed();
    for (auto it = props.constBegin(); it != props.constEnd(); ++it) {
        if (it.value().isNull() || it.value().isUndefined())
            m_props.remove(it.key());
        else
            m_props.insert(it.key(), it.value());
    }
    if (props.contains(QStringLiteral("x")) || props.contains(QStringLiteral("y"))) {
        const QPointF p(m_props.value(QStringLiteral("x")).toDouble(pos().x()),
                        m_props.value(QStringLiteral("y")).toDouble(pos().y()));
        m_applyingRemote = true; // server values are authoritative: no grid snap
        setPos(p);
        m_applyingRemote = false;
    }
    m_badge->setPos(size().width() / 2.0, -3.0);
    setZValue(baseZ());
    if (wasCollapsed != isCollapsed())
        applyCollapsedVisibility();
    if (props.contains(kPageKey) || props.contains(kLayersKey))
        if (VisioScene* vs = visioScene())
            vs->applyVisibility(this); // moved to another page / layer
    update();
    if (VisioScene* vs = visioScene())
        vs->nodeGeometryChanged(this);
}

void VisioNodeItem::applyCollapsedVisibility()
{
    const bool collapsed = isCollapsed();
    const QList<QGraphicsItem*> kids = childItems();
    for (QGraphicsItem* child : kids) {
        if (child->type() == VisioNodeItem::Type) {
            if (VisioScene* vs = visioScene())
                child->setVisible(vs->nodeShown(static_cast<VisioNodeItem*>(child))); // + layers
            else
                child->setVisible(!collapsed);
        }
    }
    if (VisioScene* vs = visioScene())
        vs->nodeGeometryChanged(this); // hidden/shown children: dirty areas + their edges
}

void VisioNodeItem::setLockState(const QString& lockedBy, bool local)
{
    m_lockedBy = lockedBy;
    m_hasLocalLock = local && !lockedBy.isEmpty();
    const bool showBadge = isLockedByOther();
    if (showBadge)
        m_badge->setText(QStringLiteral("Locked: %1").arg(m_lockedBy));
    m_badge->setPos(size().width() / 2.0, -3.0);
    m_badge->setVisible(showBadge);
    update();
}

QPointF VisioNodeItem::portScenePos(core::PortSide side) const
{
    const QRectF r = bodyRect();
    QPointF local;
    switch (side) {
    case core::PortSide::North: local = QPointF(r.center().x(), r.top()); break;
    case core::PortSide::South: local = QPointF(r.center().x(), r.bottom()); break;
    case core::PortSide::East: local = QPointF(r.right(), r.center().y()); break;
    case core::PortSide::West: local = QPointF(r.left(), r.center().y()); break;
    }
    return mapToScene(local);
}

bool VisioNodeItem::portAt(const QPointF& scenePos, qreal radius, core::PortSide* side) const
{
    qreal best = radius;
    bool found = false;
    for (core::PortSide s : kAllPorts) {
        const QPointF d = portScenePos(s) - scenePos;
        const qreal dist = std::hypot(d.x(), d.y());
        if (dist <= best) {
            best = dist;
            found = true;
            if (side)
                *side = s;
        }
    }
    return found;
}

bool VisioNodeItem::isAncestorOf(const VisioNodeItem* other) const
{
    for (const QGraphicsItem* p = other ? other->parentItem() : nullptr; p; p = p->parentItem())
        if (p == this)
            return true;
    return false;
}

// ---------------------------------------------------------------------------
// Painting
// ---------------------------------------------------------------------------

void VisioNodeItem::paintGlyph(QPainter* painter, const QString& shape, const QRectF& rect)
{
    const QColor c = shapeColor(shape);
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    QPen pen(c.darker(130), 1.6);
    pen.setCapStyle(Qt::RoundCap);
    painter->setPen(pen);
    const QRectF r = rect.adjusted(2, 2, -2, -2);

    if (shape == QLatin1String("router")) {
        painter->setBrush(c.lighter(160));
        painter->drawEllipse(r);
        const QPointF ctr = r.center();
        const qreal a = r.width() * 0.28;
        painter->drawLine(QPointF(ctr.x() - a, ctr.y()), QPointF(ctr.x() + a, ctr.y()));
        painter->drawLine(QPointF(ctr.x(), ctr.y() - a), QPointF(ctr.x(), ctr.y() + a));
        const qreal t = a * 0.35;
        painter->drawLine(QPointF(ctr.x() + a, ctr.y()), QPointF(ctr.x() + a - t, ctr.y() - t));
        painter->drawLine(QPointF(ctr.x() - a, ctr.y()), QPointF(ctr.x() - a + t, ctr.y() + t));
        painter->drawLine(QPointF(ctr.x(), ctr.y() - a), QPointF(ctr.x() + t, ctr.y() - a + t));
        painter->drawLine(QPointF(ctr.x(), ctr.y() + a), QPointF(ctr.x() - t, ctr.y() + a - t));
    } else if (shape == QLatin1String("switch")) {
        const QRectF box(r.left(), r.center().y() - r.height() * 0.3, r.width(), r.height() * 0.6);
        painter->setBrush(c.lighter(160));
        painter->drawRoundedRect(box, 3, 3);
        const qreal y1 = box.top() + box.height() / 3.0;
        const qreal y2 = box.top() + 2.0 * box.height() / 3.0;
        const qreal l = box.left() + 4, rr = box.right() - 4;
        painter->drawLine(QPointF(l, y1), QPointF(rr, y1));
        painter->drawLine(QPointF(rr, y1), QPointF(rr - 4, y1 - 3));
        painter->drawLine(QPointF(l, y2), QPointF(rr, y2));
        painter->drawLine(QPointF(l, y2), QPointF(l + 4, y2 + 3));
    } else if (shape == QLatin1String("firewall")) {
        painter->setBrush(c.lighter(150));
        painter->drawRect(r);
        const int rows = 3;
        const qreal rh = r.height() / rows;
        for (int i = 1; i < rows; ++i)
            painter->drawLine(QPointF(r.left(), r.top() + i * rh), QPointF(r.right(), r.top() + i * rh));
        for (int i = 0; i < rows; ++i) {
            const qreal off = (i % 2 == 0) ? r.width() / 2.0 : r.width() / 4.0;
            for (qreal x = r.left() + off; x < r.right() - 1; x += r.width() / 2.0)
                painter->drawLine(QPointF(x, r.top() + i * rh), QPointF(x, r.top() + (i + 1) * rh));
        }
    } else if (shape == QLatin1String("server")) {
        const QRectF tower(r.center().x() - r.width() * 0.3, r.top(), r.width() * 0.6, r.height());
        painter->setBrush(c.lighter(160));
        painter->drawRoundedRect(tower, 2, 2);
        for (int i = 1; i <= 3; ++i) {
            const qreal y = tower.top() + i * tower.height() / 4.5;
            painter->drawLine(QPointF(tower.left() + 3, y), QPointF(tower.right() - 3, y));
        }
        painter->setBrush(c.darker(120));
        painter->drawEllipse(QPointF(tower.center().x(), tower.bottom() - tower.height() * 0.12), 1.5, 1.5);
    } else if (shape == QLatin1String("workstation")) {
        const QRectF screen(r.left() + r.width() * 0.1, r.top() + r.height() * 0.08, r.width() * 0.8,
                            r.height() * 0.55);
        painter->setBrush(c.lighter(160));
        painter->drawRoundedRect(screen, 2, 2);
        painter->drawLine(QPointF(r.center().x(), screen.bottom()),
                          QPointF(r.center().x(), r.bottom() - r.height() * 0.15));
        painter->drawLine(QPointF(r.left() + r.width() * 0.25, r.bottom() - r.height() * 0.12),
                          QPointF(r.right() - r.width() * 0.25, r.bottom() - r.height() * 0.12));
    } else if (shape == QLatin1String("access_point")) {
        const QPointF base(r.center().x(), r.bottom() - r.height() * 0.15);
        painter->setBrush(c.lighter(160));
        painter->drawEllipse(base, r.width() * 0.08, r.width() * 0.08);
        painter->setBrush(Qt::NoBrush);
        for (int i = 1; i <= 3; ++i) {
            const qreal rad = r.width() * 0.15 * i;
            painter->drawArc(QRectF(base.x() - rad, base.y() - rad, rad * 2, rad * 2), 45 * 16, 90 * 16);
        }
    } else if (shape != QLatin1String("container")) { // basic shapes, database, cloud, unknown
        if (shape == QLatin1String("text")) {
            painter->drawText(r, Qt::AlignCenter, QStringLiteral("Abc"));
        } else {
            painter->setBrush(c.lighter(170));
            const bool full = shape == QLatin1String("database") || shape == QLatin1String("cloud");
            const QRectF inner = full ? r : r.adjusted(0, r.height() * 0.15, 0, -r.height() * 0.15);
            painter->drawPath(basicShapePath(shape, inner));
        }
    } else { // container
        QPen dashed = pen;
        dashed.setStyle(Qt::DashLine);
        painter->setPen(dashed);
        painter->setBrush(c.lighter(185));
        painter->drawRect(r);
        painter->setPen(pen);
        painter->setBrush(c.lighter(150));
        painter->drawRect(QRectF(r.left(), r.top(), r.width(), r.height() * 0.25));
    }
    painter->restore();
}

void VisioNodeItem::paintDecoration(QPainter* painter, const QRectF& body, const Decoration& deco) const
{
    painter->save();
    QFont f = painter->font();
    f.setPointSizeF(std::max(6.0, f.pointSizeF() * 0.85));
    painter->setFont(f);
    const QFontMetricsF fm(f);
    const qreal lh = fm.height();
    // Text callouts: stacked per position.
    qreal below = body.bottom() + 2.0, above = body.top() - 2.0, right = body.top() + 2.0;
    qreal inside = body.bottom() - 2.0;
    painter->setPen(QColor(0x33, 0x41, 0x55));
    for (const Decoration::Text& t : deco.texts) {
        const QString text = fm.elidedText(t.text, Qt::ElideRight, 200.0);
        if (t.position == QLatin1String("above")) {
            painter->drawText(QRectF(body.center().x() - 100, above - lh, 200, lh), Qt::AlignHCenter | Qt::AlignBottom, text);
            above -= lh;
        } else if (t.position == QLatin1String("right")) {
            painter->drawText(QRectF(body.right() + 6, right, 100, lh), Qt::AlignLeft | Qt::AlignTop,
                              fm.elidedText(t.text, Qt::ElideRight, 100.0));
            right += lh;
        } else if (t.position == QLatin1String("inside")) {
            painter->drawText(QRectF(body.left() + 4, inside - lh, body.width() - 8, lh), Qt::AlignRight | Qt::AlignBottom,
                              fm.elidedText(t.text, Qt::ElideRight, body.width() - 8));
            inside -= lh;
        } else { // below
            painter->drawText(QRectF(body.center().x() - 100, below, 200, lh), Qt::AlignHCenter | Qt::AlignTop, text);
            below += lh;
        }
    }
    // Data bar.
    if (deco.bar >= 0.0) {
        const QRectF bar = deco.barPosition == QLatin1String("below")
                               ? QRectF(body.center().x() - 30, below + 2, 60, 7)
                               : QRectF(body.right() + 6, right + 3, 60, 7);
        painter->setPen(QPen(QColor(0x94, 0xA3, 0xB8), 0.8));
        painter->setBrush(QColor(0xF1, 0xF5, 0xF9));
        painter->drawRect(bar);
        const QColor c = deco.bar < 0.6 ? QColor(0x16, 0xA3, 0x4A) : deco.bar < 0.85 ? QColor(0xF5, 0x9E, 0x0B)
                                                                                    : QColor(0xDC, 0x26, 0x26);
        painter->setPen(Qt::NoPen);
        painter->setBrush(c);
        painter->drawRect(QRectF(bar.left(), bar.top(), bar.width() * deco.bar, bar.height()));
        painter->setPen(QColor(0x33, 0x41, 0x55));
        painter->drawText(QRectF(bar.right() + 3, bar.center().y() - lh / 2, 40, lh), Qt::AlignLeft | Qt::AlignVCenter,
                          deco.barText);
    }
    // Status icon at the top-left corner.
    if (!deco.icon.isEmpty()) {
        const QPointF c = body.topLeft() + QPointF(2.0, 2.0);
        const qreal r = 7.0;
        painter->setPen(QPen(Qt::white, 1.4));
        painter->setBrush(iconColor(deco.icon));
        painter->drawEllipse(c, r, r);
        painter->setPen(QPen(Qt::white, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        if (deco.icon == QLatin1String("ok")) {
            painter->drawPolyline(QPolygonF{c + QPointF(-3.2, 0.2), c + QPointF(-0.8, 2.6), c + QPointF(3.4, -2.4)});
        } else if (deco.icon == QLatin1String("error")) {
            painter->drawLine(c + QPointF(-2.6, -2.6), c + QPointF(2.6, 2.6));
            painter->drawLine(c + QPointF(2.6, -2.6), c + QPointF(-2.6, 2.6));
        } else if (deco.icon == QLatin1String("warning")) {
            painter->drawLine(c + QPointF(0, -3.4), c + QPointF(0, 0.8));
            painter->drawPoint(c + QPointF(0, 3.2));
        } else if (deco.icon == QLatin1String("info")) {
            painter->drawLine(c + QPointF(0, -0.6), c + QPointF(0, 3.4));
            painter->drawPoint(c + QPointF(0, -3.0));
        } else { // off
            painter->drawLine(c + QPointF(-3.0, 0), c + QPointF(3.0, 0));
        }
    }
    painter->restore();
}

void VisioNodeItem::paint(QPainter* painter, const QStyleOptionGraphicsItem*, QWidget*)
{
    painter->setRenderHint(QPainter::Antialiasing);
    const QRectF body = bodyRect();
    const QString shape = shapeName();
    const QColor accent = shapeColor(shape);

    QColor lineColor = colorProp(m_props, "line_color", accent.darker(120));
    if (const VisioScene* layerScene = visioScene()) // a layer colour overrides the shape's outline
        if (const QColor c = QColor::fromString(layerScene->layerColor(m_props)); c.isValid())
            lineColor = c;
    QPen border(lineColor,
                m_props.value(QStringLiteral("line_width")).toDouble(1.2),
                penStyleFor(m_props.value(QStringLiteral("line_pattern")).toString()));
    const VisioScene* exportScene = visioScene();
    const bool exporting = exportScene && exportScene->isExporting();
    const Decoration deco = exportScene && !isContainer() ? exportScene->decorationFor(m_props) : Decoration();
    if (exporting) {
        // file export: the shape's own look only
    } else if (isLockedByOther()) {
        border = QPen(QColor(0xDC, 0x26, 0x26), 2.0, Qt::DashLine);
    } else if (m_hasLocalLock) {
        border = QPen(QColor(0x25, 0x63, 0xEB), 2.0);
    } else if (isSelected()) {
        border = QPen(QColor(0x25, 0x63, 0xEB), 1.6, Qt::DotLine);
    }

    if (isContainer()) {
        painter->setPen(Qt::NoPen);
        painter->setBrush(QColor(0xF8, 0xFA, 0xFC, 220));
        painter->drawRect(body);
        const QRectF header(body.left(), body.top(), body.width(), kHeaderHeight);
        painter->setBrush(QColor(0xE2, 0xE8, 0xF0));
        painter->drawRect(header);
        if (exporting || (!isLockedByOther() && !m_hasLocalLock && !isSelected()))
            border.setStyle(Qt::DashLine);
        painter->setPen(border);
        painter->setBrush(Qt::NoBrush);
        painter->drawRect(body);
        painter->setPen(textColorFromProperties(m_props, QColor(0x1E, 0x29, 0x3B)));
        painter->setFont(fontFromProperties(m_props, painter->font()));
        const QString marker = isCollapsed() ? QStringLiteral("[+] ") : QStringLiteral("[-] ");
        const QRectF textRect = header.adjusted(8, 0, -8, 0);
        painter->drawText(textRect, Qt::AlignVCenter | Qt::AlignLeft,
                          painter->fontMetrics().elidedText(marker + label(), Qt::ElideRight,
                                                            static_cast<int>(textRect.width())));
    } else if (shape == QLatin1String("path")) {
        // Free-form line / polygon (imported drawings): points are 0..1 of the box.
        QPolygonF poly;
        for (const QJsonValue& v : m_props.value(QStringLiteral("points")).toArray()) {
            const QJsonArray xy = v.toArray();
            if (xy.size() >= 2)
                poly.append(QPointF(body.left() + xy.at(0).toDouble() * body.width(),
                                    body.top() + xy.at(1).toDouble() * body.height()));
        }
        painter->setPen(border);
        if (m_props.value(QStringLiteral("closed")).toBool() && poly.size() > 2) {
            painter->setBrush(colorProp(m_props, "fill", Qt::transparent));
            painter->drawPolygon(poly);
        } else {
            painter->setBrush(Qt::NoBrush);
            painter->drawPolyline(poly);
        }
        if (!exporting && (isSelected() || m_hasLocalLock || isLockedByOther())) {
            painter->setPen(QPen(border.color(), 1.0, Qt::DotLine));
            painter->setBrush(Qt::NoBrush);
            painter->drawRect(body); // thin lines are hard to see as selected otherwise
        }
        if (!label().isEmpty()) {
            painter->setFont(fontFromProperties(m_props, painter->font()));
            painter->setPen(textColorFromProperties(m_props, QColor(0x1E, 0x29, 0x3B)));
            painter->drawText(body, Qt::AlignCenter | Qt::TextWordWrap, label());
        }
    } else {
        const bool basic = isBasicShape(shape);
        const bool textOnly = shape == QLatin1String("text");
        QColor fill =
            colorProp(m_props, "fill", basic && !textOnly ? accent.lighter(175) : QColor(0xFF, 0xFF, 0xFF));
        if (deco.fill.isValid()) // data graphics: colour by value
            fill = deco.fill;
        const QColor textColor = textColorFromProperties(m_props, QColor(0x1E, 0x29, 0x3B));
        painter->setFont(fontFromProperties(m_props, painter->font()));

        if (basic) {
            if (!textOnly || (!exporting && (isSelected() || m_hasLocalLock || isLockedByOther()))) {
                painter->setPen(textOnly && !isLockedByOther() ? QPen(border.color(), 1.0, Qt::DotLine) : border);
                painter->setBrush(textOnly ? QBrush(Qt::NoBrush) : QBrush(fill));
                painter->drawPath(basicShapePath(textOnly ? QStringLiteral("rectangle") : shape, body));
            }
            painter->setPen(textColor);
            painter->drawText(body.adjusted(6, 4, -6, -4), Qt::AlignCenter | Qt::TextWordWrap, label());
        } else {
            painter->setPen(border);
            painter->setBrush(fill);
            painter->drawRoundedRect(body, 6, 6);
            const qreal icon = std::min(body.height() - 16.0, 48.0);
            const QRectF iconRect(body.left() + 8.0, body.center().y() - icon / 2.0, icon, icon);
            paintGlyph(painter, shape, iconRect);
            painter->setPen(textColor);
            const QRectF textRect(iconRect.right() + 6.0, body.top() + 4.0, body.right() - iconRect.right() - 12.0,
                                  body.height() - 8.0);
            painter->drawText(textRect, Qt::AlignVCenter | Qt::AlignLeft | Qt::TextWordWrap, label());
        }
    }

    if (!deco.isEmpty())
        paintDecoration(painter, body, deco);

    const VisioScene* vs = visioScene();
    if (!exporting && vs && vs->singleSelection() == m_id && !isCollapsed() && !isLockedByOther()) {
        painter->setPen(QPen(QColor(0x25, 0x63, 0xEB), 1.0));
        painter->setBrush(Qt::white);
        for (int c = 0; c < 4; ++c)
            painter->drawRect(handleRect(c));
    }
    // Magnetic ports: visible on hover, while a connector is being drawn, or when selected.
    const bool showPorts = !exporting && (m_hovered || isSelected() || (vs && vs->isConnecting()));
    if (showPorts) {
        for (core::PortSide s : kAllPorts) {
            const QPointF p = mapFromScene(portScenePos(s));
            const bool hot = vs && vs->isHighlightedPort(this, s);
            painter->setPen(QPen(QColor(0x25, 0x63, 0xEB), 1.2));
            painter->setBrush(hot ? QColor(0x25, 0x63, 0xEB) : QColor(0xFF, 0xFF, 0xFF));
            painter->drawEllipse(p, hot ? kPortRadius + 1.5 : kPortRadius, hot ? kPortRadius + 1.5 : kPortRadius);
        }
    }
}

// ---------------------------------------------------------------------------
// Snap-to-grid + scene notifications
// ---------------------------------------------------------------------------

QVariant VisioNodeItem::itemChange(GraphicsItemChange change, const QVariant& value)
{
    if (change == ItemPositionChange && scene() && !m_applyingRemote) {
        QPointF p = value.toPointF();
        if (const VisioScene* snapScene = visioScene(); snapScene && !snapScene->snapToGrid())
            return p;
        if (!m_guideHoldX)
            p.setX(core::snapToGrid(p.x(), VisioScene::kGridSize));
        if (!m_guideHoldY)
            p.setY(core::snapToGrid(p.y(), VisioScene::kGridSize));
        return p;
    }
    if (change == ItemScenePositionHasChanged) {
        if (VisioScene* vs = visioScene())
            vs->nodeGeometryChanged(this);
    }
    return QGraphicsItem::itemChange(change, value);
}

// ---------------------------------------------------------------------------
// Mouse: lock-on-press drag, port connector drag
// ---------------------------------------------------------------------------

void VisioNodeItem::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
    VisioScene* vs = visioScene();
    if (vs && vs->isLayerLocked(m_id)) {
        vs->showStatus(QObject::tr("\"%1\" is on a locked layer").arg(label()));
        event->ignore(); // the view rubber-bands instead
        return;
    }
    if (!vs || event->button() != Qt::LeftButton) {
        QGraphicsItem::mousePressEvent(event);
        return;
    }
    if (vs->selectedConnectorHandleAt(event->scenePos())) {
        event->ignore(); // the selected connector's end / segment handle is under this shape's port
        return;
    }

    // Resize handle of the selected shape: lock, then resize (like a drag).
    if (const int corner = handleAt(event->scenePos()); corner >= 0 && !m_hasLocalLock) {
        m_mode = Mode::Resizing;
        m_resizeCorner = corner;
        m_moved = false;
        m_awaitingLock = true;
        m_pressScenePos = event->scenePos();
        m_resizeStart = QRectF(pos(), size());
        event->accept();
        vs->requestDragLock(this, {});
        return;
    }
    // Ctrl+drag: drop a copy of the selection (Ctrl+click still toggles the selection).
    if (event->modifiers() & Qt::ControlModifier) {
        QGraphicsItem::mousePressEvent(event);
        event->accept();
        m_mode = Mode::CopyDrag;
        m_moved = false;
        m_pressScenePos = event->scenePos();
        return;
    }

    core::PortSide side = core::PortSide::East;
    const qreal grab = vs->portHitRadius(this);
    if (vs->connectorTool() && !isContainer() && !portAt(event->scenePos(), grab, &side)) {
        // Connector tool: start from the port nearest to the click.
        qreal best = 1e18;
        for (core::PortSide s : kAllPorts) {
            const qreal d = QLineF(portScenePos(s), event->scenePos()).length();
            if (d < best) {
                best = d;
                side = s;
            }
        }
        m_mode = Mode::Connecting;
        vs->beginConnection(this, side);
        event->accept();
        return;
    }
    if (portAt(event->scenePos(), grab, &side)) {
        m_mode = Mode::Connecting;
        vs->beginConnection(this, side);
        event->accept();
        return;
    }

    QGraphicsItem::mousePressEvent(event); // selection handling
    event->accept();

    if (isLockedByOther()) {
        m_mode = Mode::None;
        vs->showStatus(QObject::tr("\"%1\" is locked by %2").arg(label(), m_lockedBy));
        return;
    }
    if (m_hasLocalLock) {
        // Held by an in-flight undo/redo or delete; do not interfere with it.
        m_mode = Mode::None;
        vs->showStatus(QObject::tr("\"%1\" is busy, try again").arg(label()));
        return;
    }

    m_mode = Mode::Dragging;
    m_moved = false;
    m_awaitingLock = true;
    m_pressScenePos = event->scenePos();
    m_pressPos = pos();
    // The other selected shapes and the members of their groups move along.
    vs->requestDragLock(this, vs->dragFollowers(this)); // LOCK; movement starts only after LOCK_ACK
}

bool VisioNodeItem::acceptDragLock(const QStringList& ids, const QStringList& followers)
{
    if ((m_mode != Mode::Dragging && m_mode != Mode::Resizing) || !m_awaitingLock)
        return false;
    if (m_mode == Mode::Resizing) {
        m_awaitingLock = false;
        m_dragLockIds = ids;
        m_resizeStart = QRectF(pos(), size()); // may have changed remotely before the ACK
        m_throttle.start();
        return true;
    }
    m_awaitingLock = false;
    m_dragLockIds = ids;
    m_pressPos = pos(); // may have changed remotely between press and ACK
    m_followers.clear();
    if (VisioScene* vs = visioScene())
        for (const QString& id : followers)
            if (const VisioNodeItem* f = vs->node(id))
                m_followers.append({id, f->pos()});
    m_throttle.start();
    return true;
}

void VisioNodeItem::setPosUnsnapped(const QPointF& p)
{
    m_applyingRemote = true; // no grid snap: the leader snapped, followers keep their offsets
    setPos(p);
    m_applyingRemote = false;
}

void VisioNodeItem::dragLockDenied()
{
    if (m_mode == Mode::Dragging || m_mode == Mode::Resizing) {
        m_mode = Mode::None;
        m_awaitingLock = false;
    }
}

QRectF VisioNodeItem::handleRect(int corner) const
{
    const VisioScene* vs = visioScene();
    const qreal h = std::min(6.0, 4.5 / (vs ? vs->viewScale() : 1.0)); // ~9 px squares, within the margin
    const QRectF b = bodyRect();
    const QPointF c = corner == 0 ? b.topLeft() : corner == 1 ? b.topRight() : corner == 2 ? b.bottomRight() : b.bottomLeft();
    return QRectF(c.x() - h, c.y() - h, 2 * h, 2 * h);
}

int VisioNodeItem::handleAt(const QPointF& scenePos) const
{
    const VisioScene* vs = visioScene();
    if (!vs || vs->singleSelection() != m_id || isCollapsed() || isLockedByOther())
        return -1;
    const QPointF local = mapFromScene(scenePos);
    for (int c = 0; c < 4; ++c)
        if (handleRect(c).adjusted(-2, -2, 2, 2).contains(local))
            return c;
    return -1;
}

QJsonObject VisioNodeItem::resizeProps(const QRectF& r) const
{
    return QJsonObject{{QStringLiteral("x"), r.x()}, {QStringLiteral("y"), r.y()},
                       {QStringLiteral("width"), r.width()}, {QStringLiteral("height"), r.height()}};
}

void VisioNodeItem::mouseMoveEvent(QGraphicsSceneMouseEvent* event)
{
    VisioScene* vs = visioScene();
    if (!vs)
        return;
    if (m_mode == Mode::Connecting) {
        vs->updateConnection(event->scenePos());
        return;
    }
    if (m_mode == Mode::CopyDrag) {
        const QPointF delta = event->scenePos() - m_pressScenePos;
        if (!m_moved && delta.manhattanLength() >= 4.0)
            m_moved = true;
        if (m_moved)
            vs->setCopyGhost(this, delta);
        return;
    }
    if (m_mode == Mode::Resizing) {
        if (m_awaitingLock || !m_hasLocalLock)
            return;
        // The dragged corner follows the mouse; the opposite one stays put.
        const QPointF parentOrigin = parentItem() ? parentItem()->scenePos() : QPointF();
        QPointF corner = event->scenePos() - parentOrigin;
        if (vs->snapToGrid()) {
            corner.setX(core::snapToGrid(corner.x(), VisioScene::kGridSize));
            corner.setY(core::snapToGrid(corner.y(), VisioScene::kGridSize));
        }
        const QRectF s = m_resizeStart;
        const QPointF fixed = m_resizeCorner == 0 ? s.bottomRight() : m_resizeCorner == 1 ? s.bottomLeft()
                              : m_resizeCorner == 2 ? s.topLeft()
                                                    : s.topRight();
        constexpr qreal kMin = 20.0;
        qreal w = std::max(kMin, std::abs(corner.x() - fixed.x()));
        qreal h = std::max(kMin, std::abs(corner.y() - fixed.y()));
        if (event->modifiers() & Qt::ShiftModifier) { // keep proportions
            const qreal k = std::max(w / s.width(), h / s.height());
            w = std::max(kMin, s.width() * k);
            h = std::max(kMin, s.height() * k);
        }
        const bool left = m_resizeCorner == 0 || m_resizeCorner == 3;
        const bool top = m_resizeCorner == 0 || m_resizeCorner == 1;
        const QRectF r(left ? fixed.x() - w : fixed.x(), top ? fixed.y() - h : fixed.y(), w, h);
        if (r != QRectF(pos(), size())) {
            m_moved = true;
            applyProperties(resizeProps(r));
        }
        if (m_moved && m_throttle.elapsed() >= VisioScene::kUpdateThrottleMs) {
            vs->sendLiveUpdate(m_id, resizeProps(QRectF(pos(), size())));
            m_throttle.restart();
        }
        return;
    }
    if (m_mode != Mode::Dragging || m_awaitingLock || !m_hasLocalLock)
        return; // no drag before LOCK_ACK

    const QPointF raw = m_pressPos + (event->scenePos() - m_pressScenePos);
    const QPointF parentOrigin = parentItem() ? parentItem()->scenePos() : QPointF();
    const QRectF body = bodyRect();
    const core::Rect rawRect = toCore(QRectF(parentOrigin + raw + body.topLeft(), body.size()));

    QSet<QString> movingAlong;
    for (const auto& f : std::as_const(m_followers))
        movingAlong.insert(f.first);
    const std::vector<core::Rect> others = vs->guideCandidates(this, movingAlong);
    const core::GuideSnapResult snap = core::computeGuideSnap(rawRect, others, core::kGuideSnapThreshold);

    QPointF target = raw;
    if (snap.snappedX)
        target.rx() += snap.dx;
    if (snap.snappedY)
        target.ry() += snap.dy;
    m_guideHoldX = snap.snappedX; // the guide wins over the grid on that axis
    m_guideHoldY = snap.snappedY;
    setPos(target);
    m_guideHoldX = m_guideHoldY = false;

    vs->setGuideLines(toQtLines(core::alignmentGuides(toCore(bodySceneRect()), others)));

    const QPointF delta = pos() - m_pressPos;
    for (const auto& f : std::as_const(m_followers))
        if (VisioNodeItem* n = vs->node(f.first))
            n->setPosUnsnapped(f.second + delta);
    if (pos() != m_pressPos)
        m_moved = true;
    if (m_moved && m_throttle.elapsed() >= VisioScene::kUpdateThrottleMs) {
        vs->sendLiveGeometry(this);
        // Live position of a few followers too; large selections are sent on release
        // only (CLAUDE.md rule 4: don't flood PostgreSQL).
        if (m_followers.size() <= kLiveFollowers)
            for (const auto& f : std::as_const(m_followers))
                if (VisioNodeItem* n = vs->node(f.first))
                    vs->sendLiveGeometry(n);
        m_throttle.restart();
    }
}

void VisioNodeItem::mouseReleaseEvent(QGraphicsSceneMouseEvent* event)
{
    VisioScene* vs = visioScene();
    if (m_mode == Mode::Connecting) {
        m_mode = Mode::None;
        if (vs)
            vs->finishConnection(event->scenePos());
        return;
    }
    if (m_mode == Mode::CopyDrag) {
        QGraphicsItem::mouseReleaseEvent(event); // an unmoved Ctrl+click toggles the selection
        m_mode = Mode::None;
        if (vs) {
            vs->clearCopyGhost();
            if (m_moved)
                vs->requestCopyDrag(this, event->scenePos() - m_pressScenePos);
        }
        return;
    }
    if (m_mode == Mode::Resizing) {
        const bool held = !m_awaitingLock && m_hasLocalLock && !m_dragLockIds.isEmpty();
        const QStringList lockIds = m_dragLockIds;
        m_mode = Mode::None;
        m_awaitingLock = false;
        m_dragLockIds.clear();
        if (vs && held)
            vs->commitNodeResize(this, resizeProps(m_resizeStart), resizeProps(QRectF(pos(), size())), m_moved,
                                 lockIds);
        return;
    }
    QGraphicsItem::mouseReleaseEvent(event);
    if (m_mode != Mode::Dragging)
        return;

    const bool held = !m_awaitingLock && m_hasLocalLock && !m_dragLockIds.isEmpty();
    const QStringList lockIds = m_dragLockIds;
    const QVector<QPair<QString, QPointF>> followers = m_followers;
    m_mode = Mode::None;
    m_awaitingLock = false; // a late LOCK_ACK will be released by the scene
    m_dragLockIds.clear();
    m_followers.clear();
    if (vs) {
        vs->clearGuideLines();
        if (held)
            vs->commitNodeDrag(this, m_pressPos, m_moved, lockIds, followers); // final UPDATEs + UNLOCK
    }
}

void VisioNodeItem::hoverMoveEvent(QGraphicsSceneHoverEvent* event)
{
    const int c = handleAt(event->scenePos());
    if (c < 0)
        unsetCursor();
    else
        setCursor(c == 0 || c == 2 ? Qt::SizeFDiagCursor : Qt::SizeBDiagCursor);
    QGraphicsItem::hoverMoveEvent(event);
}

void VisioNodeItem::hoverEnterEvent(QGraphicsSceneHoverEvent* event)
{
    m_hovered = true;
    update();
    QGraphicsItem::hoverEnterEvent(event);
}

void VisioNodeItem::hoverLeaveEvent(QGraphicsSceneHoverEvent* event)
{
    m_hovered = false;
    update();
    QGraphicsItem::hoverLeaveEvent(event);
}

} // namespace visio
