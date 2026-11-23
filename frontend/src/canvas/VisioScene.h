#pragma once
// QGraphicsScene that mirrors the server graph:
//  - 20px grid background, smart guides in drawForeground (1px dashed #EC4899)
//  - applies INIT_GRAPH / OBJECT_* events (idempotently, version-gated)
//  - owns all node/edge items (Qt scene ownership) and re-routes edges
//  - runs the node drag protocol: LOCK -> throttled UPDATE -> final UPDATE -> UNLOCK
//  - connector creation by dragging from a magnetic port

#include "core/Geometry.h"
#include "core/OrthoRouter.h"
#include "model/GraphTypes.h"
#include "model/DataGraphics.h"
#include "model/Pages.h"

#include <QGraphicsScene>
#include <QHash>
#include <QLineF>
#include <QPointer>
#include <QPolygonF>
#include <QSet>
#include <QStringList>
#include <QVector>

#include <optional>
#include <vector>

class QGraphicsPathItem;
class QTimer;

namespace visio {

class SyncClient;
class VisioNodeItem;
class VisioEdgeItem;

class VisioScene : public QGraphicsScene {
    Q_OBJECT
public:
    static constexpr qreal kGridSize = 20.0;
    static constexpr int kUpdateThrottleMs = 50;   // CLAUDE.md rule 4
    static constexpr int kLockHeartbeatMs = 10000; // < 30s server TTL
    static constexpr qreal kMagnetRadius = 24.0;

    VisioScene(SyncClient* sync, QObject* parent = nullptr);
    ~VisioScene() override;

    SyncClient* sync() const { return m_sync; }
    QString localUser() const;

    // ---- model lookup ----
    VisioNodeItem* node(const QString& id) const { return m_nodes.value(id, nullptr); }
    VisioEdgeItem* edge(const QString& id) const { return m_edges.value(id, nullptr); }
    bool containsObject(const QString& id) const { return m_nodes.contains(id) || m_edges.contains(id); }
    QList<VisioNodeItem*> allNodes() const { return m_nodes.values(); }
    QList<VisioEdgeItem*> allEdges() const { return m_edges.values(); }
    int knownVersion(const QString& id) const; // 0 if unknown
    // Highest version of `id` written by another user (or of unknown origin, e.g.
    // the INIT_GRAPH snapshot); 0 if every write we saw was our own. Undo/redo of
    // a command that produced version v is safe iff lastForeignVersion(id) <= v.
    int lastForeignVersion(const QString& id) const { return m_foreignVersion.value(id, 0); }
    QStringList descendantIds(const QString& id) const;
    QList<VisioEdgeItem*> edgesAttachedTo(const QString& nodeId) const;
    // Server DELETE closure: ids + container descendants + attached edges (sorted).
    QStringList deleteClosure(const QStringList& ids) const;
    // Snapshot for undo (parents before children, nodes before edges).
    QVector<ObjectRecord> snapshotObjects(const QStringList& ids) const;
    std::optional<ObjectRecord> snapshotObject(const QString& id) const;
    QJsonObject currentProperties(const QString& id) const;
    VisioNodeItem* containerAt(const QPointF& scenePos) const;
    // Container a dragged shape lands in (topmost expanded, visible container under its
    // centre, not one of the moving shapes or their contents); "" = the top level.
    QString dropContainerFor(const VisioNodeItem* n, const QSet<const VisioNodeItem*>& moving) const;
    // Shows the last server-confirmed properties again (a rejected local change).
    void revertToConfirmed(const QString& id);

    // ---- local application (idempotent; used by server events and undo commands) ----
    void ensureObject(const ObjectRecord& record);
    // Many objects at once (a paste, an import, undo of a delete, OBJECTS_CREATED):
    // every connector is routed once at the end, objectsChanged() is emitted once.
    // onlyMissing: objects that exist already are left alone (an undo command's
    // local application after the server's echo created them).
    void ensureObjects(const QVector<ObjectRecord>& records, bool onlyMissing = false);
    void removeObjectsLocal(const QStringList& ids);
    void applyPropertiesLocal(const QString& id, const QJsonObject& props, int version = 0);

    // ---- lock bookkeeping ----
    void markLocalLocks(const QStringList& ids);
    void unlockObjects(const QStringList& ids); // clears local flags + sends UNLOCK

    // ---- smart guides ----
    void setGuideLines(const QVector<QLineF>& lines);
    void clearGuideLines();
    const QVector<QLineF>& guideLines() const { return m_guides; }

    // ---- Find pane: hits are outlined in drawForeground (ids that vanish are skipped) ----
    void setSearchHits(const QStringList& ids);
    // Validation results drawn on the canvas: id -> "error" | "warning" | "info".
    // tips: id -> tooltip text (rich text) shown when hovering the object or its badge.
    void setProblemMarkers(const QHash<QString, QString>& markers, const QHash<QString, QString>& tips = {});
    QString problemTip(const QString& id) const { return m_problemTips.value(id); }
    // Object whose problem badge covers scenePos ("" = none); badges stick out of shapes.
    QString problemBadgeAt(const QPointF& scenePos) const;
    void repaintViews(); // full repaint of every attached view
    const QStringList& searchHits() const { return m_searchHits; }
    QRectF visibleSceneRect() const;
    std::vector<core::Rect> guideCandidates(const VisioNodeItem* moving, const QSet<QString>& exclude = {}) const;

    // ---- drag protocol (called by VisioNodeItem) ----
    // Shapes that move along with `leader`: the other selected shapes and the members
    // of their groups (not the ones inside a moving container: they move with it).
    QStringList dragFollowers(const VisioNodeItem* leader) const;
    void requestDragLock(VisioNodeItem* node, const QStringList& followers = {});
    void sendLiveGeometry(VisioNodeItem* node);
    void sendLiveUpdate(const QString& id, const QJsonObject& props); // throttled by the caller
    // Resize by handles finished: final UPDATE, then propertiesCommitted (one undo step) + UNLOCK.
    void commitNodeResize(VisioNodeItem* node, const QJsonObject& before, const QJsonObject& after, bool changed,
                          const QStringList& lockIds);
    // The only selected object ("" = none or several): it shows resize handles.
    QString singleSelection() const { return m_single; }
    // A handle of the single selected connector under scenePos (shapes let such
    // presses through: a connector's end sits on a shape's port).
    bool selectedConnectorHandleAt(const QPointF& scenePos) const;
    // Ctrl+drag copy: dashed outlines of the copies while dragging; then copyDragRequested.
    void setCopyGhost(VisioNodeItem* pressed, const QPointF& delta);
    void clearCopyGhost();
    void requestCopyDrag(VisioNodeItem* pressed, const QPointF& delta);
    // A drag that dropped shapes into / out of containers: emits reparentRequested()
    // and returns true (the receiver commits it); false = a plain move.
    bool commitReparentDrop(VisioNodeItem* leader, const QPointF& fromPos, const QStringList& lockIds,
                            const QVector<QPair<QString, QPointF>>& followers);
    void commitNodeDrag(VisioNodeItem* node, const QPointF& fromPos, bool moved, const QStringList& lockIds,
                        const QVector<QPair<QString, QPointF>>& followers = {});

    // ---- groups (property "groups", see model/Clipboard.h) ----
    // Selecting a member selects its whole (outermost) group; deselecting the
    // group's members deselects it. Runs once per event-loop pass after selection changes.
    void applyGroupSelection();
    // Selected group ids -> member ids (frames are drawn around them).
    const QHash<QString, QStringList>& selectedGroups() const { return m_selectedGroups; }
    QRectF groupFrame(const QString& groupId) const; // members' scene bounds
    bool hasActiveInteraction() const;

    // ---- connector creation (called by VisioNodeItem) ----
    void beginConnection(VisioNodeItem* source, core::PortSide side);
    // Dragging a selected connector's end: the preview starts at the end that
    // stays; dropping on a port emits reattachRequested.
    void beginReattach(VisioEdgeItem* edge, bool movingSource);
    // A selected connector's middle segment was dragged: its new elbow points.
    void requestWaypoints(VisioEdgeItem* edge, const QPolygonF& interior);
    void updateConnection(const QPointF& scenePos);
    void finishConnection(const QPointF& scenePos);
    bool isConnecting() const { return !m_connectSourceId.isEmpty(); }
    // While true (file export), items paint only their content: no selection,
    // lock or port decorations.
    bool isExporting() const { return m_exporting; }
    void setExporting(bool on) { m_exporting = on; }
    bool isHighlightedPort(const VisioNodeItem* node, core::PortSide side) const;

    // ---- routing ----
    void nodeGeometryChanged(VisioNodeItem* node);
    void rerouteEdge(VisioEdgeItem* edge);
    void rerouteAll();
    void scheduleFullReroute();
    void rerouteDirty(); // pending incremental pass now (normally run by a 60 ms debounce timer)
    // Area an orthogonal connector between these ports is routed in (endpoints +
    // detour margin). Only obstacles inside it can change its route, so changes
    // elsewhere never need to reroute it (keeps 3000+ node diagrams interactive).
    static QRectF routeWindow(const QPointF& sourcePort, const QPointF& targetPort);
    // Zoom of the (first) view; 1 without a view. Hit areas use it so they stay
    // usable on screen when zoomed far out.
    qreal viewScale() const;
    // Radius (scene units) for grabbing a port of `node` to start a connector:
    // kPortHitRadius screen pixels, but never more than 30% of the shape.
    qreal portHitRadius(const VisioNodeItem* node) const;
    VisioNodeItem* effectiveEndpoint(const QString& nodeId) const;

    void showStatus(const QString& message, int timeoutMs = 4000) { emit statusMessage(message, timeoutMs); }

    // ---- Links (properties.link_target on any shape) ----
    // A click on a shape's link badge: emits linkActivated(id) from the event loop (the
    // window then switches pages, which must not happen inside a mouse handler).
    void requestLinkActivation(const QString& shapeId);
    QStringList linksTo(const QString& targetId) const; // shapes whose link points at targetId
    QStringList linkedShapes() const { return QStringList(m_linkers.cbegin(), m_linkers.cend()); }
    void refreshLinks(const QString& changedId = QString()); // after a change ("" = everything)
    // The link badge: a chain in the bottom-right corner of the shape, constant size on
    // screen (drawn in drawForeground, not in exports).
    bool linkBadgeRect(const QString& id, QRectF* rect) const;
    QString linkBadgeAt(const QPointF& scenePos) const; // shape whose badge covers scenePos ("" = none)
    QString linkTip(const QString& id) const;          // rich text: where the link goes ("" = no link)

    // ---- View options (ribbon "View" tab) ----
    bool showGrid() const { return m_showGrid; }
    bool snapToGrid() const { return m_snapToGrid; }
    bool smartGuides() const { return m_smartGuides; }
    bool connectorTool() const { return m_connectorTool; }
    void setShowGrid(bool on);

    // ---- line jumps (hops where connectors cross; Visio default: on) ----
    static constexpr qreal kJumpRadius = 6.0;
    void setLineJumps(bool on);
    bool lineJumps() const { return m_lineJumps; }
    void scheduleLineJumps();   // routes changed: recompute once they settle
    void flushPendingRoutes() { flushReroutes(); } // tests: deferred re-routes now
    void updateLineJumps();     // now (visible connectors of the current page)

    // ---- data graphics of the current page (model/DataGraphics.h) ----
    const DataGraphics& dataGraphics() const { return m_graphics; }
    bool dataGraphicsActive() const { return !m_graphics.isEmpty(); }
    Decoration decorationFor(const QJsonObject& nodeProperties) const;
    struct LegendSection {
        QString title;
        QVector<QPair<QString, QString>> entries; // value -> "#RRGGBB" or "icon:<name>"
    };
    QVector<LegendSection> legend() const; // empty when the page shows no legend
    void updateDataGraphics();               // re-read the page's graphics + automatic colours

    // ---- pages & layers (model/Pages.h) ----
    // Only the current page's objects are shown; layers hide / lock objects on it.
    // Without a page model every object is shown (tests, older servers).
    void setPages(PageSet* pages); // not owned
    PageSet* pages() const { return m_pages; }
    QString currentPage() const { return m_currentPage; }
    void setCurrentPage(const QString& pageId); // clears the selection; re-shows / re-routes
    QString pageOfObject(const QString& id) const;
    bool nodeShown(const VisioNodeItem* n) const;   // page (top level), layers, collapsed parent
    void applyVisibility(VisioNodeItem* n);         // after page / layers / collapse changes
    void refreshVisibility();                       // every object (page switch, layer change)
    bool isLayerLocked(const QString& id) const;    // on a locked layer: not selectable / editable
    QString layerColor(const QString& objectId) const; // its layers' colour on its page, "" = none
    // Layer that new objects on the current page go to ("" = none). Per user, local.
    QString activeLayer() const { return m_activeLayer.value(m_currentPage); }
    void setActiveLayer(const QString& layerId) { m_activeLayer.insert(m_currentPage, layerId); }
    QRectF visibleItemsBoundingRect() const; // the current page's visible objects
    QStringList objectsOnPage(const QString& pageId) const; // every node / edge id
    void setSnapToGrid(bool on) { m_snapToGrid = on; }
    void setSmartGuides(bool on) { m_smartGuides = on; }
    void setConnectorTool(bool on) { m_connectorTool = on; }

    // Selection helpers.
    QList<VisioNodeItem*> selectedNodes() const;
    QList<VisioEdgeItem*> selectedEdges() const;

public slots:
    void loadSnapshot(const QJsonArray& objects, const QJsonArray& edges);
    void onObjectCreated(const QJsonObject& object, const QJsonObject& edge, const QString& createdBy);
    void onObjectsCreated(const QJsonArray& objects, const QString& createdBy); // [{object, edge}]
    void onObjectsDeleted(const QStringList& ids, const QString& deletedBy);
    void onObjectUpdated(const QString& id, const QJsonObject& props, int version, const QString& updatedBy);
    void onObjectsLocked(const QStringList& ids, const QString& lockedBy);
    void onObjectsUnlocked(const QStringList& ids);
    void onConflict(const QString& id, int currentVersion, const QJsonObject& currentProperties);

signals:
    void statusMessage(const QString& message, int timeoutMs);
    // A drag finished and the server confirmed the final UPDATE at `version`.
    void moveCommitted(const QString& id, const QPointF& from, const QPointF& to, int version);
    // A multi-shape drag finished: the moves the server confirmed (one undo step).
    void movesCommitted(const QVector<visio::NodeMove>& moves);
    // A drag dropped shapes into / out of containers (v1.13). Nothing was committed
    // yet: the receiver runs it as one undo step, adopting `lockIds` (the drag's locks).
    void reparentRequested(const QVector<visio::NodeReparent>& changes, const QStringList& lockIds);
    // An interaction (resize) already wrote these properties at `version`.
    void propertiesCommitted(const QString& id, const QJsonObject& before, const QJsonObject& after, int version);
    // Ctrl+drag: copy these objects (the selection + the pressed shape), moved by delta.
    void copyDragRequested(const QStringList& ids, const QPointF& delta);
    void reattachRequested(const QString& edgeId, bool source, const QString& nodeId, const QString& port);
    void waypointsRequested(const QString& edgeId, const QJsonArray& waypoints);
    void connectionRequested(const QString& sourceId, const QString& sourcePort, const QString& targetId,
                             const QString& targetPort);
    void graphReset();
    void currentPageChanged(const QString& pageId);
    void linkActivated(const QString& shapeId); // a shape's link badge was clicked
    void dataGraphicsChanged(); // the shown graphics / legend changed
    // Properties of `id` changed (local apply or remote update) -> refresh panels.
    void objectChanged(const QString& id);
    // Objects were created or removed -> refresh panels that list objects.
    // (Use these instead of QGraphicsScene::changed: connecting to that signal
    // switches Qt to a compatibility repaint path that does not repaint a moved
    // item's children at their old position, leaving lock-badge trails.)
    void objectsChanged();

protected:
    void drawBackground(QPainter* painter, const QRectF& rect) override;
    void drawForeground(QPainter* painter, const QRectF& rect) override;

private:
    void clearGraph();
    void reparentPending();
    void attachToParent(VisioNodeItem* node, const QString& parentId);
    // Moves `node` under another container ("" = top level), keeping its x/y values
    // (they are interpreted in the new frame; the caller applies the new ones).
    void reparentLocal(VisioNodeItem* node, const QString& parentId);
    void setLockState(const QString& id, const QString& lockedBy, bool local);
    void heartbeatLocks();
    QVector<VisioNodeItem*> nodesDeepestFirst(const QStringList& ids) const;
    bool findMagneticPort(const QPointF& scenePos, VisioNodeItem** node, core::PortSide* side) const;
    core::RouteRequest routeRequest(VisioNodeItem* source, core::PortSide sourceSide, VisioNodeItem* target,
                                    core::PortSide targetSide) const;
    // Everything of rerouteEdge() but the A* search: true = *request must be routed.
    bool prepareRoute(VisioEdgeItem* e, core::RouteRequest* request);
    // Many connectors (paste, dirty pass, load, page switch): searched on all cores.
    void rerouteEdges(const QVector<VisioEdgeItem*>& edges);
    QPolygonF computeRoute(VisioNodeItem* source, core::PortSide sourceSide, VisioNodeItem* target,
                           core::PortSide targetSide) const;
    void cancelConnection();
    int depthOf(const QString& nodeId) const;

    SyncClient* m_sync = nullptr; // not owned (sibling child of MainWindow)
    bool m_destroying = false;
    bool m_exporting = false;
    bool m_showGrid = true;
    bool m_snapToGrid = true;
    bool m_smartGuides = true;
    bool m_connectorTool = false;
    QHash<QString, VisioNodeItem*> m_nodes;
    QSet<QString> m_linkers; // shapes with a link_target (refreshLinks)
    void rebuildLinkIndex();
    QHash<QString, VisioEdgeItem*> m_edges;
    QHash<QString, QList<VisioEdgeItem*>> m_edgesByNode; // node id -> attached edges

    // Incremental rerouting. m_dirtyAreas: areas obstacles left (moved away,
    // vanished) - connectors whose routeWindow() meets one may find a shorter
    // route and are rerouted. m_occupiedAreas: areas obstacles newly cover - an
    // added obstacle can only remove options, so only connectors whose current
    // route runs through one (within the router's clearance) are rerouted.
    void noteNodeArea(VisioNodeItem* node);
    void markDirty(const QRectF& sceneRect);
    void growSceneRect(const QRectF& area); // content area always contains every shape
    bool routeBlockedBy(const VisioEdgeItem* e, const QVector<QRectF>& areas, const QRectF& all) const;
    QVector<QRectF> m_dirtyAreas;
    QVector<QRectF> m_occupiedAreas;
    QHash<QString, QRectF> m_knownArea; // node id -> body rect at the last note

    // Uniform grid over m_knownArea for obstacle lookups while routing
    // (QGraphicsScene::items() also returns connectors/labels and sorts by z).
    static constexpr qreal kIndexCell = 512.0;
    QHash<quint64, QVector<VisioNodeItem*>> m_nodeGrid;
    void indexArea(VisioNodeItem* node, const QRectF& area, bool insert);
    QVector<VisioNodeItem*> nodesIn(const QRectF& sceneRect) const;
    bool m_fullRerouteDue = false;
    bool m_bulkLoading = false; // loadSnapshot: route every edge once at the end
    QHash<QString, QString> m_pendingParent; // child id -> parent id not yet known
    QVector<QLineF> m_guides;
    QStringList m_searchHits;
    QHash<QString, QString> m_problems; // see setProblemMarkers()
    QPointer<PageSet> m_pages;
    DataGraphics m_graphics;
    QJsonObject m_graphicsJson;
    AutoColors m_autoColors;
    QTimer* m_graphicsTimer = nullptr; // data edits change automatic colours (debounced)
    // Bursts (a 3000-shape Re-Layout echo, an undo step): connectors are re-routed
    // once, on the next event-loop pass, instead of once per moved end.
    int m_deferReroutes = 0;
    int m_batchApply = 0; // inside ensureObjects(): one objectsChanged() at its end
    QSet<QString> m_rerouteSoon;
    QTimer* m_rerouteSoonTimer = nullptr;
    void rerouteSoon(VisioEdgeItem* e);
    void flushReroutes();
    bool m_lineJumps = true;
    QTimer* m_jumpTimer = nullptr;
    QString m_currentPage;
    QVector<Layer> m_shownLayers; // layers of the current page as last applied
    QHash<QString, QString> m_activeLayer; // page id -> layer id
    void rebuildIndexAndRoutes();
    QTimer* m_groupSelTimer = nullptr;
    QSet<QString> m_prevSelection; // for applyGroupSelection()
    bool m_applyingGroupSel = false;
    QHash<QString, QStringList> m_selectedGroups;
    QString m_single;            // see singleSelection()
    QVector<QRectF> m_copyGhost; // scene rects of the copies being dragged
    QHash<QString, QString> m_problemTips;
    bool problemBadgeCenter(const QString& id, QPointF* at) const;
    QHash<QString, int> m_foreignVersion; // see lastForeignVersion()

    // Drag bookkeeping for lock heartbeats.
    QHash<QString, QStringList> m_dragLocks; // node id -> locked ids
    QTimer* m_heartbeat = nullptr;            // child of this
    QTimer* m_rerouteTimer = nullptr;         // child of this

    // Connector creation state.
    QString m_connectSourceId;
    QString m_reattachEdge;    // connector whose end is being dragged ("" = a new connection)
    bool m_reattachSource = false;
    core::PortSide m_connectSide = core::PortSide::East;
    QString m_hoverTargetId;
    core::PortSide m_hoverTargetSide = core::PortSide::West;
    QGraphicsPathItem* m_preview = nullptr; // owned by the scene while connecting
};

} // namespace visio
