#pragma once
// Network node / container shape.
//  - pos() == properties {x, y} (relative to the parent container if parent_id is set)
//  - snap-to-grid (20px) in itemChange, except on axes held by a smart guide
//  - 4 magnetic ports (NORTH/SOUTH/EAST/WEST); dragging from a port draws a connector
//  - lock-on-press: movement is only allowed after a successful LOCK_ACK
//  - locked by another user: dashed red border + "Locked: <user>" badge, not movable

#include "core/Geometry.h"

#include <QElapsedTimer>
#include <QVector>
#include <QGraphicsItem>
#include <QJsonObject>
#include <QStringList>

namespace visio {

class VisioScene;

class LockBadgeItem : public QGraphicsItem {
public:
    explicit LockBadgeItem(QGraphicsItem* parent);
    void setText(const QString& text);
    QRectF boundingRect() const override;
    void paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget) override;

private:
    QString m_text;
    QRectF m_rect;
};

struct Decoration;

class VisioNodeItem : public QGraphicsItem {
public:
    enum { Type = UserType + 1 };
    int type() const override { return Type; }

    static constexpr qreal kPortRadius = 5.0;
    static constexpr qreal kPortHitRadius = 9.0;
    static constexpr qreal kHeaderHeight = 26.0;
    static constexpr int kLiveFollowers = 20; // followers sent live while dragging (more: on release)

    VisioNodeItem(const QString& id, const QString& objectType, QGraphicsItem* parent = nullptr);

    QString id() const { return m_id; }
    QString objectType() const { return m_objectType; }
    bool isContainer() const;
    QString parentObjectId() const { return m_parentId; }
    void setParentObjectId(const QString& id) { m_parentId = id; }

    // ---- properties / versioning ----
    void applyProperties(const QJsonObject& props); // shallow merge, null removes a key; no snapping
    QJsonObject properties() const { return m_props; }
    QJsonObject geometryProperties() const;
    QJsonObject confirmedProperties() const { return m_confirmedProps; }
    void setConfirmedProperties(const QJsonObject& props) { m_confirmedProps = props; }
    int version() const { return m_version; }
    void setVersion(int v) { m_version = v; }
    QString label() const;
    QString shapeName() const;
    bool isCollapsed() const;

    // ---- Link (a property of any shape) ----
    // properties.link_target = id of another shape / container, on this page or another
    // ("" or missing = no link). The shape stays an ordinary shape (ports, connectors,
    // validation, reports); the scene draws a chain badge on it, and clicking the badge
    // shows the target (VisioScene::linkActivated).
    QString linkTarget() const;
    bool hasLink() const { return !linkTarget().isEmpty(); }

    // ---- locking ----
    QString lockedBy() const { return m_lockedBy; }
    bool hasLocalLock() const { return m_hasLocalLock; }
    bool isLockedByOther() const { return !m_lockedBy.isEmpty() && !m_hasLocalLock; }
    void setLockState(const QString& lockedBy, bool local);

    // ---- geometry ----
    QSizeF size() const;
    QRectF bodyRect() const; // local; collapsed containers shrink to the header
    QRectF bodySceneRect() const { return mapRectToScene(bodyRect()); }
    QPointF portScenePos(core::PortSide side) const;
    bool portAt(const QPointF& scenePos, qreal radius, core::PortSide* side) const;
    bool isAncestorOf(const VisioNodeItem* other) const;

    // ---- drag protocol hooks (called by VisioScene) ----
    bool isDragging() const { return m_mode == Mode::Dragging || m_mode == Mode::Resizing; }
    bool isResizing() const { return m_mode == Mode::Resizing; }
    // Resize handles (single selection): corner 0 top-left, 1 top-right, 2 bottom-right, 3 bottom-left.
    int handleAt(const QPointF& scenePos) const; // -1 = none
    QRectF handleRect(int corner) const;          // local
    // followers: other shapes moved along (selection / group members), already locked.
    bool acceptDragLock(const QStringList& ids, const QStringList& followers = {}); // false => caller unlocks
    void setPosUnsnapped(const QPointF& pos); // follower move: keeps relative positions
    void dataGraphicsChanged();               // callouts appear / disappear: geometry changes
    void dragLockDenied();

    QRectF boundingRect() const override;
    void paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget) override;

    // Shared with the stencil palette so icons match the canvas.
    static void paintGlyph(QPainter* painter, const QString& shape, const QRectF& rect);
    static QSizeF defaultSize(const QString& shape);
    static const QStringList& knownShapes();
    // Basic shapes draw the body as the shape outline with centred text.
    static bool isBasicShape(const QString& shape);
    static Qt::PenStyle penStyle(const QString& pattern); // solid | dash | dot | dashdot
    qreal baseZ() const; // container offset + properties.z_index

protected:
    QVariant itemChange(GraphicsItemChange change, const QVariant& value) override;
    void mousePressEvent(QGraphicsSceneMouseEvent* event) override;
    void mouseMoveEvent(QGraphicsSceneMouseEvent* event) override;
    void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override;
    void hoverEnterEvent(QGraphicsSceneHoverEvent* event) override;
    void hoverMoveEvent(QGraphicsSceneHoverEvent* event) override;
    void hoverLeaveEvent(QGraphicsSceneHoverEvent* event) override;

private:
    enum class Mode { None, Dragging, Connecting, Resizing, CopyDrag };

    VisioScene* visioScene() const;
    void paintDecoration(QPainter* painter, const QRectF& body, const Decoration& deco) const;
    void applyCollapsedVisibility();

    QString m_id;
    QString m_objectType;
    QString m_parentId;
    QJsonObject m_props;
    QJsonObject m_confirmedProps; // last server-confirmed state (revert target)
    int m_version = 0;

    QString m_lockedBy;
    bool m_hasLocalLock = false;
    LockBadgeItem* m_badge = nullptr; // child item (Qt parent ownership)

    Mode m_mode = Mode::None;
    bool m_awaitingLock = false;
    bool m_moved = false;
    bool m_applyingRemote = false;
    bool m_guideHoldX = false;
    bool m_guideHoldY = false;
    bool m_hovered = false;
    QPointF m_pressScenePos;
    QPointF m_pressPos;
    QStringList m_dragLockIds;
    QVector<QPair<QString, QPointF>> m_followers; // id, position at drag start
    int m_resizeCorner = -1;
    QRectF m_resizeStart; // x, y, width, height at the start (parent coordinates)
    QJsonObject resizeProps(const QRectF& r) const;
    QElapsedTimer m_throttle; // 50ms UPDATE throttle (CLAUDE.md rule 4)
};

} // namespace visio
