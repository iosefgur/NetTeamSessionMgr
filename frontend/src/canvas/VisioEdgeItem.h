#pragma once
// Orthogonal connector. Auto-routed with the A* router (visio-routing skill)
// unless properties["waypoints"] is non-empty, in which case the manual elbow
// points are rendered directly until "Reset Routing" clears them.

#include "core/Geometry.h"
#include "model/GraphTypes.h"

#include <QGraphicsPathItem>
#include <QJsonObject>
#include <QPolygonF>
#include <QVector>

namespace visio {

class VisioEdgeItem : public QGraphicsPathItem {
public:
    enum { Type = UserType + 2 };
    int type() const override { return Type; }

    VisioEdgeItem(const QString& id, const EdgeEndpoints& endpoints, QGraphicsItem* parent = nullptr);

    QString id() const { return m_id; }
    const EdgeEndpoints& endpoints() const { return m_endpoints; }
    core::PortSide sourceSide() const;
    core::PortSide targetSide() const;

    void applyProperties(const QJsonObject& props); // shallow merge, null removes
    QJsonObject properties() const { return m_props; }
    QJsonObject confirmedProperties() const { return m_confirmedProps; }
    void setConfirmedProperties(const QJsonObject& p) { m_confirmedProps = p; }
    int version() const { return m_version; }
    void setVersion(int v) { m_version = v; }

    // Connector style properties (all optional):
    //   style: orthogonal | straight | curved      line_color: "#RRGGBB"
    //   line_width: px    line_pattern: solid | dash | dot | dashdot
    //   begin_arrow / end_arrow: none | arrow | open | diamond | circle (end defaults to arrow)
    //   label: text drawn at the middle of the route
    //   font_family / font_size / bold / italic / underline / text_color: label font (canvas/TextStyle.h)
    QString routingStyle() const;
    static QStringList arrowKinds();

    QPolygonF manualWaypoints() const;
    bool hasManualWaypoints() const { return !manualWaypoints().isEmpty(); }
    // Interior points of the current route (for "Freeze route as waypoints").
    QPolygonF currentInteriorPoints() const;
    static QJsonArray waypointsToJson(const QPolygonF& pts);

    QString lockedBy() const { return m_lockedBy; }
    bool hasLocalLock() const { return m_hasLocalLock; }
    bool isLockedByOther() const { return !m_lockedBy.isEmpty() && !m_hasLocalLock; }
    void setLockState(const QString& lockedBy, bool local);

    // Sets the polyline (scene coordinates) and rebuilds the QPainterPath.
    void setRoute(const QPolygonF& polyline);
    QPolygonF route() const { return m_route; }
    // Line jumps (hops) over crossing connectors: per route segment, the distances
    // along it where a hop of `radius` is drawn. Cleared by setRoute().
    void setJumps(const QVector<QVector<qreal>>& perSegment, qreal radius);
    const QVector<QVector<qreal>>& jumps() const { return m_jumps; }
    int jumpCount() const;
    const QPainterPath& hopPath() const { return m_hopPath; } // empty = no hops

    // Handles of the single selected connector: its two ends (re-attach) and the
    // middle points of its inner segments (drag to reshape).
    enum class Handle { None, Source, Target, Segment };
    Handle handleAt(const QPointF& scenePos, int* segment = nullptr) const;
    QPointF segmentHandle(int segment) const; // scene

    QRectF boundingRect() const override;
    QPainterPath shape() const override;
    void paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget) override;

protected:
    void mousePressEvent(QGraphicsSceneMouseEvent* event) override;
    void mouseMoveEvent(QGraphicsSceneMouseEvent* event) override;
    void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override;

public:

private:
    QRectF badgeRect() const;
    QRectF labelRect() const;
    void drawArrow(QPainter* painter, const QPointF& tip, const QPointF& from, const QString& kind,
                   const QColor& color) const;

    QString m_id;
    EdgeEndpoints m_endpoints;
    QJsonObject m_props;
    QJsonObject m_confirmedProps;
    int m_version = 0;
    QString m_lockedBy;
    bool m_hasLocalLock = false;
    QPolygonF m_route;
    QVector<QVector<qreal>> m_jumps;
    QPainterPath m_hopPath; // the route with hops, drawn when hops are at least ~2 px
    qreal m_jumpRadius = 0.0;
    void rebuildHopPath();
    bool showsHandles() const;
    Handle m_drag = Handle::None;
    int m_dragSegment = -1;
    QPolygonF m_dragStart; // route when the segment drag started
    QPointF m_pressPos;
};

} // namespace visio
