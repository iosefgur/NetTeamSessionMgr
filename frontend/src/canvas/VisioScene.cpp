#include "canvas/VisioScene.h"

#include "canvas/CoreAdapters.h"
#include "canvas/VisioEdgeItem.h"
#include "canvas/VisioNodeItem.h"
#include "core/LineJumps.h"
#include "core/OrthoRouter.h"
#include "model/Clipboard.h"
#include "model/Pages.h"
#include "model/Validator.h"
#include "net/SyncClient.h"

#include <thread>
#include <atomic>
#include <QDebug>
#include <QGraphicsPathItem>
#include <QGraphicsView>
#include <QPainter>
#include <QSet>
#include <QScopeGuard>
#include <QTimer>

#include <algorithm>
#include <memory>
#include <optional>
#include <utility>

namespace visio {

VisioScene::VisioScene(SyncClient* sync, QObject* parent)
    : QGraphicsScene(parent)
    , m_sync(sync)
    , m_heartbeat(new QTimer(this))
    , m_rerouteTimer(new QTimer(this))
{
    setSceneRect(-2000, -2000, 8000, 6000);
    setItemIndexMethod(QGraphicsScene::BspTreeIndex);
    // Link badges: which shapes have one, and whether the target still exists.
    connect(this, &VisioScene::objectChanged, this, [this](const QString& id) { refreshLinks(id); });
    connect(this, &VisioScene::objectsChanged, this, [this] { refreshLinks(); });
    connect(this, &VisioScene::graphReset, this, [this] { refreshLinks(); }); // snapshot loaded
    connect(this, &VisioScene::currentPageChanged, this, [this] { refreshLinks(); });

    m_heartbeat->setInterval(kLockHeartbeatMs);
    connect(m_heartbeat, &QTimer::timeout, this, &VisioScene::heartbeatLocks);
    m_rerouteTimer->setSingleShot(true);
    m_rerouteTimer->setInterval(60);
    connect(m_rerouteTimer, &QTimer::timeout, this, &VisioScene::rerouteDirty);
    m_graphicsTimer = new QTimer(this);
    m_graphicsTimer->setSingleShot(true);
    m_graphicsTimer->setInterval(150);
    connect(m_graphicsTimer, &QTimer::timeout, this, &VisioScene::updateDataGraphics);
    auto dataEdited = [this] {
        if (dataGraphicsActive())
            m_graphicsTimer->start();
    };
    connect(this, &VisioScene::objectChanged, this, dataEdited);
    connect(this, &VisioScene::objectsChanged, this, dataEdited);
    m_rerouteSoonTimer = new QTimer(this);
    m_rerouteSoonTimer->setSingleShot(true);
    m_rerouteSoonTimer->setInterval(0);
    connect(m_rerouteSoonTimer, &QTimer::timeout, this, &VisioScene::flushReroutes);
    // Line jumps: recomputed for all visible connectors once routing has settled
    // (a drag reroutes every 50 ms; the timer restarts until it stops).
    m_jumpTimer = new QTimer(this);
    m_jumpTimer->setSingleShot(true);
    m_jumpTimer->setInterval(80);
    connect(m_jumpTimer, &QTimer::timeout, this, &VisioScene::updateLineJumps);
    // Group selection: once per event-loop pass (selecting N items emits N signals).
    m_groupSelTimer = new QTimer(this);
    m_groupSelTimer->setSingleShot(true);
    m_groupSelTimer->setInterval(0);
    connect(m_groupSelTimer, &QTimer::timeout, this, &VisioScene::applyGroupSelection);
    connect(this, &QGraphicsScene::selectionChanged, this, [this] {
        if (!m_applyingGroupSel)
            m_groupSelTimer->start();
    });

    if (m_sync) {
        connect(m_sync, &SyncClient::initGraph, this, &VisioScene::loadSnapshot);
        connect(m_sync, &SyncClient::objectCreated, this, &VisioScene::onObjectCreated);
        connect(m_sync, &SyncClient::objectsCreated, this, &VisioScene::onObjectsCreated);
        connect(m_sync, &SyncClient::objectsDeleted, this, &VisioScene::onObjectsDeleted);
        connect(m_sync, &SyncClient::objectUpdated, this, &VisioScene::onObjectUpdated);
        connect(m_sync, &SyncClient::objectsLocked, this, &VisioScene::onObjectsLocked);
        connect(m_sync, &SyncClient::objectsUnlocked, this, &VisioScene::onObjectsUnlocked);
        connect(m_sync, &SyncClient::conflictReceived, this, &VisioScene::onConflict);
    }
}

VisioScene::~VisioScene()
{
    m_destroying = true;
    clearGraph();
}

QString VisioScene::localUser() const { return m_sync ? m_sync->userId() : QString(); }

void VisioScene::setShowGrid(bool on)
{
    m_showGrid = on;
    invalidate(sceneRect(), QGraphicsScene::BackgroundLayer);
}

QList<VisioNodeItem*> VisioScene::selectedNodes() const
{
    QList<VisioNodeItem*> out;
    for (QGraphicsItem* it : selectedItems())
        if (it->type() == VisioNodeItem::Type)
            out.append(static_cast<VisioNodeItem*>(it));
    return out;
}

QList<VisioEdgeItem*> VisioScene::selectedEdges() const
{
    QList<VisioEdgeItem*> out;
    for (QGraphicsItem* it : selectedItems())
        if (it->type() == VisioEdgeItem::Type)
            out.append(static_cast<VisioEdgeItem*>(it));
    return out;
}

// ---------------------------------------------------------------------------
// Lookup helpers
// ---------------------------------------------------------------------------

int VisioScene::knownVersion(const QString& id) const
{
    if (const VisioNodeItem* n = node(id))
        return n->version();
    if (const VisioEdgeItem* e = edge(id))
        return e->version();
    return 0;
}

QStringList VisioScene::descendantIds(const QString& id) const
{
    QStringList out;
    QStringList frontier{id};
    QSet<QString> seen{id};
    while (!frontier.isEmpty()) {
        const QString cur = frontier.takeFirst();
        for (const VisioNodeItem* n : m_nodes) {
            if (n->parentObjectId() == cur && !seen.contains(n->id())) {
                seen.insert(n->id());
                out.append(n->id());
                frontier.append(n->id());
            }
        }
    }
    return out;
}

QList<VisioEdgeItem*> VisioScene::edgesAttachedTo(const QString& nodeId) const
{
    return m_edgesByNode.value(nodeId); // edge endpoints never change after creation
}

QStringList VisioScene::deleteClosure(const QStringList& ids) const
{
    QSet<QString> set;
    for (const QString& id : ids) {
        set.insert(id);
        if (m_nodes.contains(id))
            for (const QString& d : descendantIds(id))
                set.insert(d);
    }
    const QSet<QString> objects = set;
    for (const QString& id : objects)
        if (m_nodes.contains(id))
            for (const VisioEdgeItem* e : edgesAttachedTo(id))
                set.insert(e->id());
    return SyncClient::sortedUnique(QStringList(set.begin(), set.end()));
}

int VisioScene::depthOf(const QString& nodeId) const
{
    int depth = 0;
    const VisioNodeItem* n = node(nodeId);
    while (n && !n->parentObjectId().isEmpty() && depth < 64) {
        n = node(n->parentObjectId());
        ++depth;
    }
    return depth;
}

std::optional<ObjectRecord> VisioScene::snapshotObject(const QString& id) const
{
    if (const VisioNodeItem* n = node(id)) {
        ObjectRecord r;
        r.id = id;
        r.objectType = n->objectType();
        r.parentId = n->parentObjectId();
        r.properties = n->properties();
        r.version = n->version();
        r.lockedBy = n->lockedBy();
        return r;
    }
    if (const VisioEdgeItem* e = edge(id)) {
        ObjectRecord r;
        r.id = id;
        r.objectType = kTypeEdge;
        r.properties = e->properties();
        r.version = e->version();
        r.lockedBy = e->lockedBy();
        r.endpoints = e->endpoints();
        return r;
    }
    return std::nullopt;
}

QVector<ObjectRecord> VisioScene::snapshotObjects(const QStringList& ids) const
{
    QVector<ObjectRecord> nodes;
    QVector<ObjectRecord> edges;
    for (const QString& id : ids) {
        if (auto rec = snapshotObject(id))
            (rec->isEdge() ? edges : nodes).append(*rec);
    }
    // Parents before children so re-creation satisfies parent_id references.
    std::stable_sort(nodes.begin(), nodes.end(),
                     [this](const ObjectRecord& a, const ObjectRecord& b) { return depthOf(a.id) < depthOf(b.id); });
    return nodes + edges;
}

QJsonObject VisioScene::currentProperties(const QString& id) const
{
    if (const VisioNodeItem* n = node(id))
        return n->properties();
    if (const VisioEdgeItem* e = edge(id))
        return e->properties();
    return {};
}

VisioNodeItem* VisioScene::containerAt(const QPointF& scenePos) const
{
    const QList<QGraphicsItem*> hits = items(scenePos);
    for (QGraphicsItem* it : hits) {
        if (it->type() != VisioNodeItem::Type)
            continue;
        auto* n = static_cast<VisioNodeItem*>(it);
        if (n->isContainer() && !n->isCollapsed() && n->isVisible() && n->bodySceneRect().contains(scenePos))
            return n;
    }
    return nullptr;
}

QString VisioScene::dropContainerFor(const VisioNodeItem* n, const QSet<const VisioNodeItem*>& moving) const
{
    const QPointF c = n->bodySceneRect().center();
    for (QGraphicsItem* it : items(c)) { // topmost first
        if (it->type() != VisioNodeItem::Type)
            continue;
        const auto* cand = static_cast<const VisioNodeItem*>(it);
        if (!cand->isContainer() || cand->isCollapsed() || !cand->isVisible() || !cand->bodySceneRect().contains(c))
            continue;
        const bool movingToo = std::any_of(moving.cbegin(), moving.cend(), [cand](const VisioNodeItem* m) {
            return m == cand || m->isAncestorOf(cand);
        });
        if (!movingToo)
            return cand->id();
    }
    return {};
}

void VisioScene::revertToConfirmed(const QString& id)
{
    if (VisioNodeItem* n = node(id))
        n->applyProperties(n->confirmedProperties());
    else if (VisioEdgeItem* e = edge(id))
        e->applyProperties(e->confirmedProperties());
}

// ---------------------------------------------------------------------------
// Local application
// ---------------------------------------------------------------------------

void VisioScene::attachToParent(VisioNodeItem* n, const QString& parentId)
{
    VisioNodeItem* parentNode = node(parentId);
    if (!parentNode || parentNode == n || n->isAncestorOf(parentNode)) {
        m_pendingParent.insert(n->id(), parentId);
        return;
    }
    m_pendingParent.remove(n->id());
    if (n->parentItem() != parentNode)
        n->setParentItem(parentNode);
    // x/y of a child are relative to its container: re-apply them in the new frame.
    const QJsonObject props = n->properties();
    n->applyProperties(QJsonObject{{QStringLiteral("x"), props.value(QStringLiteral("x"))},
                                   {QStringLiteral("y"), props.value(QStringLiteral("y"))}});
    n->setVisible(nodeShown(n)); // collapsed container / hidden layer
}

void VisioScene::reparentLocal(VisioNodeItem* n, const QString& parentId)
{
    if (n->parentObjectId() == parentId && !m_pendingParent.contains(n->id()))
        return;
    nodeGeometryChanged(n); // the area it leaves
    n->setParentObjectId(parentId);
    if (!parentId.isEmpty()) {
        attachToParent(n, parentId);
    } else {
        m_pendingParent.remove(n->id());
        if (n->parentItem())
            n->setParentItem(nullptr); // stays in the scene as a top-level item
        const QJsonObject props = n->properties();
        n->applyProperties(QJsonObject{{QStringLiteral("x"), props.value(QStringLiteral("x"))},
                                       {QStringLiteral("y"), props.value(QStringLiteral("y"))}});
    }
    applyVisibility(n);
    nodeGeometryChanged(n);
    emit objectsChanged(); // panels that show the container tree
}

// v1.13: strips the client-only parent key; nullopt = the parent does not change.
static std::optional<QString> takeParentKey(QJsonObject& props)
{
    if (!props.contains(kParentKey))
        return std::nullopt;
    return props.take(kParentKey).toString(); // null / "" = top level
}

void VisioScene::reparentPending()
{
    const QList<QString> children = m_pendingParent.keys();
    for (const QString& childId : children) {
        VisioNodeItem* child = node(childId);
        if (!child) {
            m_pendingParent.remove(childId);
            continue;
        }
        if (node(m_pendingParent.value(childId)))
            attachToParent(child, m_pendingParent.value(childId));
    }
}

void VisioScene::ensureObject(const ObjectRecord& rec)
{
    if (rec.id.isEmpty())
        return;
    const auto notify = qScopeGuard([this] {
        if (m_batchApply == 0)
            emit objectsChanged();
    });

    if (rec.isEdge()) {
        VisioEdgeItem* e = edge(rec.id);
        if (!e) {
            e = new VisioEdgeItem(rec.id, rec.endpoints);
            addItem(e); // scene takes ownership
            m_edges.insert(rec.id, e);
            m_edgesByNode[rec.endpoints.sourceNodeId].append(e);
            if (rec.endpoints.targetNodeId != rec.endpoints.sourceNodeId)
                m_edgesByNode[rec.endpoints.targetNodeId].append(e);
            e->setVersion(rec.version);
            e->setLockState(rec.lockedBy, false);
        } else if (rec.version > e->version()) {
            e->setVersion(rec.version);
        }
        e->applyProperties(rec.properties);
        e->setConfirmedProperties(e->properties());
        if (m_bulkLoading)
            return; // routed with everything at the end of the load
        if (m_deferReroutes > 0)
            rerouteSoon(e); // a burst: once its shapes are all there
        else
            rerouteEdge(e);
        return;
    }

    VisioNodeItem* n = node(rec.id);
    const bool fresh = (n == nullptr);
    if (fresh) {
        n = new VisioNodeItem(rec.id, rec.objectType);
        n->setParentObjectId(rec.parentId);
        addItem(n); // scene owns top-level items; containers own their children
        m_nodes.insert(rec.id, n);
        n->setVersion(rec.version);
        n->setLockState(rec.lockedBy, false);
    } else if (rec.version > n->version()) {
        n->setVersion(rec.version);
    }
    n->applyProperties(rec.properties);
    n->setConfirmedProperties(n->properties());
    if (fresh && !rec.parentId.isEmpty())
        attachToParent(n, rec.parentId);
    if (fresh || rec.properties.contains(kPageKey) || rec.properties.contains(kLayersKey))
        applyVisibility(n); // page / layers
    if (fresh)
        reparentPending(); // children that arrived before this container
    nodeGeometryChanged(n);
}

void VisioScene::ensureObjects(const QVector<ObjectRecord>& records, bool onlyMissing)
{
    bool any = false;
    ++m_deferReroutes;
    ++m_batchApply;
    for (const ObjectRecord& rec : records) {
        if (onlyMissing && containsObject(rec.id))
            continue;
        ensureObject(rec);
        any = true;
    }
    --m_batchApply;
    --m_deferReroutes;
    if (!any)
        return;
    if (m_deferReroutes == 0 && !m_bulkLoading && !m_destroying) {
        // Right away, in one pass: connectors near the new shapes first (this also
        // routes new connectors whose window meets them), then the rest of the new
        // ones (each connector exactly once: rerouteEdge() drops it from the queue).
        m_rerouteTimer->stop();
        rerouteDirty();
        flushReroutes();
    }
    if (m_batchApply == 0)
        emit objectsChanged();
}

void VisioScene::onObjectsCreated(const QJsonArray& objects, const QString& createdBy)
{
    QVector<ObjectRecord> records;
    records.reserve(objects.size());
    const bool foreign = createdBy != localUser();
    for (const QJsonValue& v : objects) {
        const QJsonObject item = v.toObject();
        ObjectRecord rec = objectRecordFromJson(item.value(QStringLiteral("object")).toObject());
        if (rec.id.isEmpty())
            continue;
        if (rec.isEdge()) {
            const QJsonValue edgeJson = item.value(QStringLiteral("edge"));
            if (!edgeJson.isObject()) {
                qWarning().noquote() << "[scene] OBJECTS_CREATED edge without endpoints:" << rec.id;
                continue;
            }
            rec.endpoints = edgeEndpointsFromJson(edgeJson.toObject());
        }
        if (foreign)
            m_foreignVersion.insert(rec.id, rec.version);
        else
            m_foreignVersion.remove(rec.id); // a fresh incarnation (e.g. undo of a delete)
        records.append(rec);
    }
    ensureObjects(records);
}

QVector<VisioNodeItem*> VisioScene::nodesDeepestFirst(const QStringList& ids) const
{
    QVector<VisioNodeItem*> out;
    for (const QString& id : ids)
        if (VisioNodeItem* n = node(id))
            out.append(n);
    std::stable_sort(out.begin(), out.end(), [this](const VisioNodeItem* a, const VisioNodeItem* b) {
        return depthOf(a->id()) > depthOf(b->id());
    });
    return out;
}

void VisioScene::removeObjectsLocal(const QStringList& ids)
{
    const QStringList closure = deleteClosure(ids);
    bool removedAny = false;

    for (const QString& id : closure) {
        m_foreignVersion.remove(id);
        if (VisioEdgeItem* e = m_edges.take(id)) {
            for (const QString& nid : {e->endpoints().sourceNodeId, e->endpoints().targetNodeId}) {
                auto it = m_edgesByNode.find(nid);
                if (it != m_edgesByNode.end()) {
                    it->removeAll(e);
                    if (it->isEmpty())
                        m_edgesByNode.erase(it);
                }
            }
            delete e; // removes itself from the scene
            removedAny = true;
        }
    }
    // Detach every doomed node from the maps before deleting anything, then
    // delete deepest first so no parent deletes a child we still reference.
    const QVector<VisioNodeItem*> doomed = nodesDeepestFirst(closure);
    for (VisioNodeItem* n : doomed) {
        m_foreignVersion.remove(n->id());
        const QRectF area = m_knownArea.take(n->id());
        markDirty(area); // its obstacle area is free now
        indexArea(n, area, false);
        m_nodes.remove(n->id());
        m_pendingParent.remove(n->id());
        m_dragLocks.remove(n->id());
        if (n->id() == m_connectSourceId || n->id() == m_hoverTargetId)
            cancelConnection();
    }
    for (VisioNodeItem* n : doomed) {
        delete n;
        removedAny = true;
    }
    if (removedAny) {
        if (!m_dirtyAreas.isEmpty() || !m_occupiedAreas.isEmpty())
            m_rerouteTimer->start();
        emit objectsChanged();
    }
}

void VisioScene::applyPropertiesLocal(const QString& id, const QJsonObject& propsIn, int version)
{
    ++m_deferReroutes; // an undo step applies many objects: route once afterwards
    const auto done = qScopeGuard([this] { --m_deferReroutes; });
    QJsonObject props = propsIn;
    const std::optional<QString> parent = takeParentKey(props);
    if (VisioNodeItem* n = node(id)) {
        if (parent)
            reparentLocal(n, *parent); // before x/y: they are in the new frame
        n->applyProperties(props);
        if (parent)
            applyVisibility(n); // a page key may have come with it
        n->setConfirmedProperties(n->properties());
        if (version > n->version())
            n->setVersion(version);
        emit objectChanged(id); // geometry changes were noted by nodeGeometryChanged()
    } else if (VisioEdgeItem* e = edge(id)) {
        e->applyProperties(props);
        e->setConfirmedProperties(e->properties());
        if (version > e->version())
            e->setVersion(version);
        rerouteSoon(e);
        emit objectChanged(id);
    }
}

void VisioScene::clearGraph()
{
    cancelConnection();
    const QList<VisioEdgeItem*> edges = m_edges.values();
    m_edges.clear();
    m_edgesByNode.clear();
    m_knownArea.clear();
    m_nodeGrid.clear();
    m_dirtyAreas.clear();
    m_occupiedAreas.clear();
    m_fullRerouteDue = false;
    qDeleteAll(edges);
    const QVector<VisioNodeItem*> nodes = nodesDeepestFirst(m_nodes.keys());
    m_nodes.clear();
    for (VisioNodeItem* n : nodes)
        delete n;
    m_pendingParent.clear();
    m_dragLocks.clear();
    m_foreignVersion.clear();
    m_heartbeat->stop();
    m_guides.clear();
}

// ---------------------------------------------------------------------------
// Server events
// ---------------------------------------------------------------------------

void VisioScene::loadSnapshot(const QJsonArray& objects, const QJsonArray& edges)
{
    clearGraph();

    QHash<QString, EdgeEndpoints> endpoints;
    for (const QJsonValue& v : edges) {
        const QJsonObject e = v.toObject();
        endpoints.insert(edgeIdFromJson(e), edgeEndpointsFromJson(e));
    }

    QVector<ObjectRecord> containers, nodes, edgeRecords;
    for (const QJsonValue& v : objects) {
        ObjectRecord r = objectRecordFromJson(v.toObject());
        m_foreignVersion.insert(r.id, r.version); // origin unknown: treat as foreign
        if (r.isEdge()) {
            if (!endpoints.contains(r.id)) {
                qWarning().noquote() << "[scene] INIT_GRAPH edge without graph_edges row:" << r.id;
                continue;
            }
            r.endpoints = endpoints.value(r.id);
            edgeRecords.append(r);
        } else if (r.isContainer()) {
            containers.append(r);
        } else {
            nodes.append(r);
        }
    }
    // One batch: listeners of objectsChanged (link index, validation, Find...) run
    // once at the end, not once per object - per object is O(n^2) on a large diagram.
    ++m_batchApply;
    m_bulkLoading = true;
    for (const ObjectRecord& r : containers)
        ensureObject(r);
    for (const ObjectRecord& r : nodes)
        ensureObject(r);
    reparentPending();
    for (const ObjectRecord& r : edgeRecords)
        ensureObject(r);
    m_bulkLoading = false;
    --m_batchApply;
    for (VisioNodeItem* n : std::as_const(m_nodes)) // only the current page (and visible layers)
        n->setVisible(nodeShown(n));
    rebuildIndexAndRoutes();
    growSceneRect(itemsBoundingRect());
    updateDataGraphics();
    emit graphReset();
    if (m_batchApply == 0)
        emit objectsChanged();
    showStatus(tr("Loaded %1 objects").arg(m_nodes.size() + m_edges.size()), 3000);
}

void VisioScene::updateDataGraphics()
{
    m_graphicsTimer->stop();
    QJsonObject json;
    if (m_pages)
        if (const Page* p = m_pages->page(m_currentPage))
            json = p->graphics;
    const DataGraphics next = DataGraphics::fromJson(json);
    // Automatic colours: the distinct values on this page, per colour item without a map.
    AutoColors colors;
    for (const GraphicItem& g : next.items) {
        if (g.type != GraphicItem::Type::Color || !g.map.isEmpty())
            continue;
        QStringList values;
        for (const VisioNodeItem* n : std::as_const(m_nodes))
            if (!n->isContainer() && (!m_pages || pageOfObject(n->id()) == m_currentPage))
                values.append(dataText(n->properties().value(QStringLiteral("data")).toObject(), g.key));
        colors.insert(g.key, autoPalette(values));
    }
    const bool geometry = next.isEmpty() != m_graphics.isEmpty(); // margins for callouts
    if (json == m_graphicsJson && colors == m_autoColors)
        return;
    m_graphicsJson = json;
    m_graphics = next;
    m_autoColors = colors;
    for (VisioNodeItem* n : std::as_const(m_nodes)) {
        if (geometry)
            n->dataGraphicsChanged(); // bounding rect grows / shrinks
        else
            n->update();
    }
    emit dataGraphicsChanged();
}

Decoration VisioScene::decorationFor(const QJsonObject& nodeProperties) const
{
    if (m_graphics.isEmpty())
        return {};
    return decorate(m_graphics, nodeProperties.value(QStringLiteral("data")).toObject(), m_autoColors);
}

QVector<VisioScene::LegendSection> VisioScene::legend() const
{
    QVector<LegendSection> out;
    if (m_graphics.isEmpty() || !m_graphics.legend)
        return out;
    for (const GraphicItem& g : m_graphics.items) {
        LegendSection s;
        s.title = g.key;
        if (g.type == GraphicItem::Type::Color) {
            const QMap<QString, QString> map = g.map.isEmpty() ? m_autoColors.value(g.key) : g.map;
            for (auto it = map.constBegin(); it != map.constEnd(); ++it)
                s.entries.append({it.key(), it.value()});
        } else if (g.type == GraphicItem::Type::Icon) {
            for (auto it = g.map.constBegin(); it != g.map.constEnd(); ++it)
                s.entries.append({it.key(), QStringLiteral("icon:") + it.value()});
        } else {
            continue;
        }
        if (!s.entries.isEmpty())
            out.append(s);
    }
    return out;
}

void VisioScene::rerouteSoon(VisioEdgeItem* e)
{
    m_rerouteSoon.insert(e->id());
    if (!m_rerouteSoonTimer->isActive())
        m_rerouteSoonTimer->start();
}

void VisioScene::flushReroutes()
{
    m_rerouteSoonTimer->stop();
    const QSet<QString> ids = std::exchange(m_rerouteSoon, {});
    QVector<VisioEdgeItem*> edges;
    for (const QString& id : ids)
        if (VisioEdgeItem* e = edge(id)) // may have been deleted meanwhile
            edges.append(e);
    rerouteEdges(edges);
}

void VisioScene::setLineJumps(bool on)
{
    if (on == m_lineJumps)
        return;
    m_lineJumps = on;
    updateLineJumps();
}

void VisioScene::scheduleLineJumps()
{
    if (m_jumpTimer && !m_destroying && !m_bulkLoading)
        m_jumpTimer->start();
}

void VisioScene::updateLineJumps()
{
    if (m_destroying)
        return;
    m_jumpTimer->stop();
    QVector<VisioEdgeItem*> shown;
    std::vector<std::vector<core::Point>> routes;
    for (VisioEdgeItem* e : std::as_const(m_edges)) {
        if (!m_lineJumps || !e->isVisible() || e->routingStyle() == QLatin1String("curved")) {
            e->setJumps({}, 0.0);
            continue;
        }
        shown.append(e);
        std::vector<core::Point> pts;
        for (const QPointF& p : e->route())
            pts.push_back({p.x(), p.y()});
        routes.push_back(std::move(pts));
    }
    const core::LineJumps jumps = core::computeLineJumps(routes, kJumpRadius);
    for (int i = 0; i < shown.size(); ++i) {
        QVector<QVector<qreal>> perSegment;
        bool any = false;
        for (const auto& seg : jumps[size_t(i)]) {
            perSegment.append(QVector<qreal>(seg.begin(), seg.end()));
            any = any || !seg.empty();
        }
        shown[i]->setJumps(any ? perSegment : QVector<QVector<qreal>>(), kJumpRadius);
    }
}

void VisioScene::rebuildIndexAndRoutes()
{
    m_knownArea.clear();
    m_nodeGrid.clear();
    for (VisioNodeItem* n : std::as_const(m_nodes)) { // positions final after reparenting
        const QRectF area = n->isVisible() ? n->bodySceneRect() : QRectF();
        m_knownArea.insert(n->id(), area);
        indexArea(n, area, true);
    }
    m_dirtyAreas.clear();
    m_occupiedAreas.clear();
    m_fullRerouteDue = false;
    m_rerouteTimer->stop();
    rerouteAll(); // each connector exactly once
    scheduleLineJumps();
}

// ---------------------------------------------------------------------------
// Pages & layers
// ---------------------------------------------------------------------------

void VisioScene::setPages(PageSet* pages)
{
    m_pages = pages;
    if (pages && m_sync) {
        pages->setLocalUser(m_sync->userId());
        connect(m_sync, &SyncClient::connected, pages, [pages, sync = m_sync] { pages->setLocalUser(sync->userId()); });
    }
    if (pages)
        connect(pages, &PageSet::changed, this, [this] {
            if (!m_pages)
                return;
            // The current page may have been deleted (by anyone): fall back to the first.
            if (m_pages->loaded() && !m_pages->page(m_currentPage)) {
                m_shownLayers.clear();
                setCurrentPage(m_pages->firstPageId());
                return;
            }
            // Only a change of the shown page's layers changes what is visible
            // (renaming / reordering pages must not re-route thousands of connectors).
            QVector<Layer> layers;
            if (const Page* p = m_pages->page(m_currentPage))
                layers = p->layers;
            if (layers != m_shownLayers) {
                m_shownLayers = layers;
                refreshVisibility();
            }
            updateDataGraphics(); // no-op unless this page's graphics changed
        });
}

void VisioScene::setCurrentPage(const QString& pageId)
{
    if (pageId == m_currentPage) {
        refreshVisibility();
        return;
    }
    clearSelection();
    m_currentPage = pageId;
    m_shownLayers.clear();
    if (m_pages)
        if (const Page* p = m_pages->page(pageId))
            m_shownLayers = p->layers;
    refreshVisibility();
    updateDataGraphics();
    emit currentPageChanged(pageId);
}

QString VisioScene::pageOfObject(const QString& id) const
{
    if (const VisioEdgeItem* e = edge(id)) // a connector is on the page of its shapes
        return pageOfObject(e->endpoints().sourceNodeId);
    const VisioNodeItem* n = node(id);
    while (n && !n->parentObjectId().isEmpty() && node(n->parentObjectId()))
        n = node(n->parentObjectId()); // contents are on their container's page
    if (!n)
        return {};
    return m_pages ? m_pages->pageOf(n->properties()) : kDefaultPageId;
}

bool VisioScene::nodeShown(const VisioNodeItem* n) const
{
    if (!n)
        return false;
    const QGraphicsItem* parent = n->parentItem();
    if (parent && parent->type() == VisioNodeItem::Type && static_cast<const VisioNodeItem*>(parent)->isCollapsed())
        return false;
    if (!m_pages || !m_pages->loaded())
        return true;
    // Top level decides the page (children follow their container through Qt).
    if (!parent && m_pages->pageOf(n->properties()) != (m_currentPage.isEmpty() ? m_pages->firstPageId() : m_currentPage))
        return false;
    return !m_pages->hiddenByLayers(n->properties(), pageOfObject(n->id())); // contents: their container's page
}

void VisioScene::applyVisibility(VisioNodeItem* n)
{
    if (!n)
        return;
    const bool locked = isLayerLocked(n->id());
    if (n->flags().testFlag(QGraphicsItem::ItemIsSelectable) == locked) {
        n->setFlag(QGraphicsItem::ItemIsSelectable, !locked);
        if (locked)
            n->setSelected(false);
    }
    const bool shown = nodeShown(n);
    if (n->isVisible() == shown && n->isVisibleTo(n->parentItem()) == shown)
        return;
    n->setVisible(shown);
    if (!m_bulkLoading)
        nodeGeometryChanged(n); // index + connectors
}

void VisioScene::refreshVisibility()
{
    if (m_destroying)
        return;
    bool changed = false;
    for (VisioNodeItem* n : std::as_const(m_nodes)) {
        const bool locked = isLayerLocked(n->id());
        if (n->flags().testFlag(QGraphicsItem::ItemIsSelectable) == locked) {
            n->setFlag(QGraphicsItem::ItemIsSelectable, !locked);
            if (locked)
                n->setSelected(false);
        }
        const bool shown = nodeShown(n);
        if (n->isVisibleTo(n->parentItem()) != shown) {
            n->setVisible(shown);
            changed = true;
        }
    }
    for (VisioEdgeItem* e : std::as_const(m_edges)) {
        const bool locked = isLayerLocked(e->id());
        if (e->flags().testFlag(QGraphicsItem::ItemIsSelectable) == locked) {
            e->setFlag(QGraphicsItem::ItemIsSelectable, !locked);
            if (locked)
                e->setSelected(false);
        }
        if (e->properties().contains(kLayersKey))
            changed = true; // connector layers are decided in rerouteEdge
    }
    if (changed)
        rebuildIndexAndRoutes(); // one pass (a page switch can show / hide thousands)
    repaintViews();
}

bool VisioScene::isLayerLocked(const QString& id) const
{
    if (!m_pages)
        return false;
    return m_pages->lockedByLayers(currentProperties(id), pageOfObject(id));
}

QString VisioScene::layerColor(const QString& objectId) const
{
    return m_pages ? m_pages->layerColor(currentProperties(objectId), pageOfObject(objectId)) : QString();
}

QRectF VisioScene::visibleItemsBoundingRect() const
{
    QRectF r;
    for (const VisioNodeItem* n : m_nodes)
        if (n->isVisible())
            r = r.isNull() ? n->sceneBoundingRect() : r.united(n->sceneBoundingRect());
    for (const VisioEdgeItem* e : m_edges)
        if (e->isVisible())
            r = r.isNull() ? e->sceneBoundingRect() : r.united(e->sceneBoundingRect());
    return r;
}

QStringList VisioScene::objectsOnPage(const QString& pageId) const
{
    QStringList out;
    for (const VisioNodeItem* n : m_nodes)
        if (pageOfObject(n->id()) == pageId)
            out.append(n->id());
    for (const VisioEdgeItem* e : m_edges)
        if (pageOfObject(e->id()) == pageId)
            out.append(e->id());
    return out;
}

void VisioScene::onObjectCreated(const QJsonObject& object, const QJsonObject& edgeJson, const QString& createdBy)
{
    ObjectRecord rec = objectRecordFromJson(object);
    if (createdBy != localUser())
        m_foreignVersion.insert(rec.id, rec.version);
    else
        m_foreignVersion.remove(rec.id); // a fresh incarnation (e.g. undo of a delete)
    if (rec.isEdge()) {
        if (edgeJson.isEmpty()) {
            qWarning().noquote() << "[scene] OBJECT_CREATED for edge without endpoints:" << rec.id;
            return;
        }
        rec.endpoints = edgeEndpointsFromJson(edgeJson);
    }
    ensureObject(rec); // a new node's area is noted by nodeGeometryChanged()
}

void VisioScene::onObjectsDeleted(const QStringList& ids, const QString&) { removeObjectsLocal(ids); }

void VisioScene::onObjectUpdated(const QString& id, const QJsonObject& propsIn, int version, const QString& updatedBy)
{
    QJsonObject props = propsIn;
    const std::optional<QString> parent = takeParentKey(props);
    if (!containsObject(id))
        return;
    if (version <= knownVersion(id))
        return; // stale / already reflected (skill: ignore version <= known)

    const bool own = !updatedBy.isEmpty() && updatedBy == localUser();
    if (!own)
        m_foreignVersion.insert(id, version);
    VisioNodeItem* n = node(id);
    // Our own echoes during/just after a drag carry older positions than the
    // item already shows; only adopt their version until the last one lands.
    const bool skipVisual = own && (m_sync->pendingUpdateCount(id) > 0 || (n && n->isDragging()));

    ++m_deferReroutes; // updates come in bursts (another user's Re-Layout): route once per pass
    const auto done = qScopeGuard([this] { --m_deferReroutes; });
    if (n) {
        n->setVersion(version);
        const bool moves = parent && *parent != n->parentObjectId();
        if (moves && !skipVisual)
            reparentLocal(n, *parent); // before x/y: they are in the new frame
        n->setConfirmedProperties(props);
        if (!skipVisual)
            n->applyProperties(props);
        if (moves && !skipVisual)
            applyVisibility(n);
    } else if (VisioEdgeItem* e = edge(id)) {
        e->setVersion(version);
        e->setConfirmedProperties(props);
        if (!skipVisual) {
            e->applyProperties(props);
            rerouteSoon(e);
        }
    }
    // Moved obstacles: connectors near the old/new area are rerouted by the
    // debounced dirty pass that nodeGeometryChanged() scheduled.
    emit objectChanged(id);
}

void VisioScene::onObjectsLocked(const QStringList& ids, const QString& lockedBy)
{
    for (const QString& id : ids)
        setLockState(id, lockedBy, false);
}

void VisioScene::onObjectsUnlocked(const QStringList& ids)
{
    for (const QString& id : ids)
        setLockState(id, QString(), false);
}

void VisioScene::onConflict(const QString& id, int currentVersion, const QJsonObject& currentProperties)
{
    // Adopt server truth (this is NOT applying the rejected undo/redo).
    if (!containsObject(id) || currentVersion <= knownVersion(id))
        return;
    m_foreignVersion.insert(id, currentVersion); // written by someone else
    applyPropertiesLocal(id, currentProperties, currentVersion);
}

// ---------------------------------------------------------------------------
// Locks
// ---------------------------------------------------------------------------

void VisioScene::setLockState(const QString& id, const QString& lockedBy, bool local)
{
    if (VisioNodeItem* n = node(id))
        n->setLockState(lockedBy, local);
    else if (VisioEdgeItem* e = edge(id))
        e->setLockState(lockedBy, local);
}

void VisioScene::markLocalLocks(const QStringList& ids)
{
    const QString me = localUser();
    for (const QString& id : ids)
        setLockState(id, me, true);
}

void VisioScene::unlockObjects(const QStringList& ids)
{
    if (ids.isEmpty())
        return;
    for (const QString& id : ids) {
        const VisioNodeItem* n = node(id);
        const VisioEdgeItem* e = edge(id);
        if ((n && n->hasLocalLock()) || (e && e->hasLocalLock()))
            setLockState(id, QString(), false);
    }
    m_sync->unlock(ids);
}

void VisioScene::heartbeatLocks()
{
    if (m_dragLocks.isEmpty()) {
        m_heartbeat->stop();
        return;
    }
    // Re-LOCK of ids we hold refreshes the 30s TTL (protocol v1.1).
    for (auto it = m_dragLocks.constBegin(); it != m_dragLocks.constEnd(); ++it) {
        m_sync->lock(it.value(), this, [this](const SyncClient::LockResult& r) {
            if (!r.success)
                showStatus(tr("Lock refresh failed: %1").arg(r.message), 5000);
        });
    }
}

// ---------------------------------------------------------------------------
// Drag protocol
// ---------------------------------------------------------------------------

QStringList VisioScene::dragFollowers(const VisioNodeItem* leader) const
{
    QStringList ids;
    for (const VisioNodeItem* n : selectedNodes())
        ids.append(n->id());
    if (!ids.contains(leader->id()))
        ids.append(leader->id());
    ids = clip::withGroupMembers(this, ids);
    QSet<const VisioNodeItem*> moving;
    for (const QString& id : std::as_const(ids))
        if (const VisioNodeItem* n = node(id); n && n->isVisible())
            moving.insert(n);
    auto ancestorMoving = [&moving](const VisioNodeItem* n) {
        for (const QGraphicsItem* p = n->parentItem(); p; p = p->parentItem())
            if (p->type() == VisioNodeItem::Type && moving.contains(static_cast<const VisioNodeItem*>(p)))
                return true;
        return false;
    };
    if (ancestorMoving(leader))
        return {}; // dragging a shape inside a selected container: just that shape
    QStringList out;
    for (const VisioNodeItem* n : std::as_const(moving))
        if (n != leader && !ancestorMoving(n)) // contents move with their container
            out.append(n->id());
    return SyncClient::sortedUnique(out);
}

void VisioScene::requestDragLock(VisioNodeItem* n, const QStringList& followers)
{
    const QString id = n->id();
    // One LOCK for the whole moving set (sorted ids, CLAUDE.md rule 1).
    m_sync->lock(SyncClient::sortedUnique(QStringList{id} + followers), this,
                 [this, id, followers](const SyncClient::LockResult& r) {
        VisioNodeItem* target = node(id);
        if (!r.success) {
            if (target)
                target->dragLockDenied();
            if (r.reason == QLatin1String("LOCKED"))
                showStatus(tr("Cannot move: locked by %1").arg(r.lockedBy.isEmpty() ? tr("another user") : r.lockedBy));
            else
                showStatus(tr("Cannot lock (%1): %2").arg(r.reason, r.message));
            return;
        }
        markLocalLocks(r.ids); // full closure incl. container descendants
        if (!target || !target->acceptDragLock(r.ids, followers)) {
            unlockObjects(r.ids); // mouse was released before LOCK_ACK arrived
            return;
        }
        m_dragLocks.insert(id, r.ids);
        if (!m_heartbeat->isActive())
            m_heartbeat->start();
    });
}

void VisioScene::sendLiveGeometry(VisioNodeItem* n)
{
    m_sync->update(n->id(), n->geometryProperties(), std::nullopt);
}

void VisioScene::sendLiveUpdate(const QString& id, const QJsonObject& props)
{
    m_sync->update(id, props, std::nullopt);
}

void VisioScene::commitNodeResize(VisioNodeItem* n, const QJsonObject& before, const QJsonObject& after, bool changed,
                                  const QStringList& lockIds)
{
    const QString id = n->id();
    m_dragLocks.remove(id);
    if (m_dragLocks.isEmpty())
        m_heartbeat->stop();
    if (changed && before != after) {
        m_sync->update(id, after, std::nullopt, this, [this, id, before, after](const SyncClient::OpResult& r) {
            if (r.success) {
                emit propertiesCommitted(id, before, after, r.version);
                return;
            }
            showStatus(tr("Resize rejected (%1): %2").arg(r.errorCode, r.message), 6000);
            if (VisioNodeItem* target = node(id))
                target->applyProperties(target->confirmedProperties());
        });
    }
    unlockObjects(lockIds); // the server handles the UPDATE before the UNLOCK
}

bool VisioScene::selectedConnectorHandleAt(const QPointF& scenePos) const
{
    const VisioEdgeItem* e = edge(m_single);
    return e && e->handleAt(scenePos) != VisioEdgeItem::Handle::None;
}

void VisioScene::setCopyGhost(VisioNodeItem* pressed, const QPointF& delta)
{
    QRectF dirty;
    for (const QRectF& r : std::as_const(m_copyGhost))
        dirty |= r;
    m_copyGhost.clear();
    const QList<VisioNodeItem*> selected = selectedNodes(); // one list: begin and end of the same one
    QSet<VisioNodeItem*> nodes(selected.cbegin(), selected.cend());
    nodes.insert(pressed);
    for (VisioNodeItem* n : std::as_const(nodes)) {
        const QRectF r = n->bodySceneRect().translated(delta);
        m_copyGhost.append(r);
        dirty |= r;
    }
    update(dirty.adjusted(-4, -4, 4, 4));
}

void VisioScene::clearCopyGhost()
{
    QRectF dirty;
    for (const QRectF& r : std::as_const(m_copyGhost))
        dirty |= r;
    m_copyGhost.clear();
    if (!dirty.isNull())
        update(dirty.adjusted(-4, -4, 4, 4));
}

void VisioScene::requestCopyDrag(VisioNodeItem* pressed, const QPointF& delta)
{
    QStringList ids;
    for (const QGraphicsItem* it : selectedItems()) {
        if (it->type() == VisioNodeItem::Type)
            ids.append(static_cast<const VisioNodeItem*>(it)->id());
        else if (it->type() == VisioEdgeItem::Type)
            ids.append(static_cast<const VisioEdgeItem*>(it)->id());
    }
    if (!ids.contains(pressed->id()))
        ids.append(pressed->id());
    emit copyDragRequested(clip::withGroupMembers(this, ids), delta);
}

void VisioScene::commitNodeDrag(VisioNodeItem* n, const QPointF& fromPos, bool moved, const QStringList& lockIds,
                                const QVector<QPair<QString, QPointF>>& followers)
{
    const QString id = n->id();
    const QPointF to = n->pos();
    m_dragLocks.remove(id);
    if (m_dragLocks.isEmpty())
        m_heartbeat->stop();

    if (moved && commitReparentDrop(n, fromPos, lockIds, followers))
        return; // the UndoCoordinator finishes the drop and releases the locks

    if (moved && !followers.isEmpty()) {
        // Several shapes: one final UPDATE each; the confirmed ones become one undo step.
        QVector<NodeMove> moves{{id, fromPos, to, 0}};
        for (const auto& f : followers)
            if (const VisioNodeItem* fn = node(f.first); fn && fn->pos() != f.second)
                moves.append({f.first, f.second, fn->pos(), 0});
        struct Pending {
            QVector<NodeMove> confirmed;
            int left = 0;
            int rejected = 0;
        };
        auto state = std::make_shared<Pending>();
        state->left = int(moves.size());
        for (const NodeMove& m : std::as_const(moves)) {
            const VisioNodeItem* mn = node(m.id);
            if (!mn) {
                --state->left;
                continue;
            }
            m_sync->update(m.id, mn->geometryProperties(), std::nullopt, this,
                           [this, m, state](const SyncClient::OpResult& r) {
                               if (r.success) {
                                   NodeMove done = m;
                                   done.version = r.version;
                                   state->confirmed.append(done);
                               } else {
                                   ++state->rejected;
                                   if (VisioNodeItem* target = node(m.id))
                                       target->applyProperties(target->confirmedProperties());
                               }
                               if (--state->left > 0)
                                   return;
                               if (state->rejected)
                                   showStatus(tr("%n shape(s) could not be moved", nullptr, state->rejected), 6000);
                               if (!state->confirmed.isEmpty())
                                   emit movesCommitted(state->confirmed);
                           });
        }
    } else if (moved && to != fromPos) {
        // Final UPDATE (always sent, regardless of the throttle).
        m_sync->update(id, n->geometryProperties(), std::nullopt, this,
                       [this, id, fromPos, to](const SyncClient::OpResult& r) {
                           if (r.success) {
                               emit moveCommitted(id, fromPos, to, r.version);
                               return;
                           }
                           showStatus(tr("Move rejected (%1): %2").arg(r.errorCode, r.message), 6000);
                           if (VisioNodeItem* target = node(id))
                               target->applyProperties(target->confirmedProperties());
                       });
    }
    unlockObjects(lockIds); // server processes UPDATE before UNLOCK (in-order per socket)
    if (!m_dirtyAreas.isEmpty() || !m_occupiedAreas.isEmpty())
        m_rerouteTimer->start();
}

bool VisioScene::commitReparentDrop(VisioNodeItem* leader, const QPointF& fromPos, const QStringList& lockIds,
                                    const QVector<QPair<QString, QPointF>>& followers)
{
    QVector<QPair<VisioNodeItem*, QPointF>> moved{{leader, fromPos}};
    for (const auto& f : followers)
        if (VisioNodeItem* fn = node(f.first))
            moved.append({fn, f.second});
    QSet<const VisioNodeItem*> moving;
    for (const auto& m : std::as_const(moved))
        moving.insert(m.first);

    QVector<NodeReparent> changes;
    bool reparents = false;
    for (const auto& m : std::as_const(moved)) {
        VisioNodeItem* mn = m.first;
        const QPointF from = m.second;
        const QString oldParent = mn->parentObjectId();
        const QString target = dropContainerFor(mn, moving);
        NodeReparent c;
        c.id = mn->id();
        c.before = QJsonObject{{QStringLiteral("x"), from.x()}, {QStringLiteral("y"), from.y()}};
        if (target == oldParent) {
            if (mn->pos() == from)
                continue;
            c.after = mn->geometryProperties();
        } else {
            reparents = true;
            const VisioNodeItem* t = target.isEmpty() ? nullptr : node(target);
            const QPointF p = t ? t->mapFromScene(mn->scenePos()) : mn->scenePos();
            c.after = QJsonObject{{QStringLiteral("x"), p.x()}, {QStringLiteral("y"), p.y()}, {kParentKey, target}};
            c.before.insert(kParentKey, oldParent);
            if (target.isEmpty() && !currentPage().isEmpty()) {
                // Contents show on their container's page; a top-level shape needs its own.
                const QJsonObject props = mn->properties();
                if (props.contains(kPageKey))
                    c.before.insert(kPageKey, props.value(kPageKey));
                c.after.insert(kPageKey, currentPage());
            }
        }
        changes.append(c);
    }
    if (!reparents)
        return false;
    emit reparentRequested(changes, lockIds);
    if (!m_dirtyAreas.isEmpty() || !m_occupiedAreas.isEmpty())
        m_rerouteTimer->start();
    return true;
}

void VisioScene::applyGroupSelection()
{
    QSet<QString> now;
    for (const QGraphicsItem* it : selectedItems()) {
        if (it->type() == VisioNodeItem::Type)
            now.insert(static_cast<const VisioNodeItem*>(it)->id());
        else if (it->type() == VisioEdgeItem::Type)
            now.insert(static_cast<const VisioEdgeItem*>(it)->id());
    }
    // Groups whose selection changed in this pass.
    QSet<QString> touched;
    auto note = [this, &touched](const QString& id) {
        if (const QString g = clip::outermostGroup(currentProperties(id)); !g.isEmpty())
            touched.insert(g);
    };
    for (const QString& id : std::as_const(now))
        if (!m_prevSelection.contains(id))
            note(id);
    QSet<QString> removed;
    for (const QString& id : std::as_const(m_prevSelection))
        if (!now.contains(id)) {
            removed.insert(id);
            note(id);
        }
    QHash<QString, QStringList> members;
    if (!touched.isEmpty()) {
        members = clip::groupMembers(this);
        m_applyingGroupSel = true;
        for (const QString& g : std::as_const(touched)) {
            const QStringList ids = members.value(g);
            int selectedNow = 0, removedNow = 0;
            for (const QString& id : ids) {
                selectedNow += now.contains(id);
                removedNow += removed.contains(id);
            }
            // Ctrl+click on a member of a selected group deselects the group; a plain
            // click (Qt keeps only the clicked item) or a new selection selects all of it.
            const bool select = selectedNow > 0 && !(removedNow > 0 && removedNow < selectedNow);
            for (const QString& id : ids) {
                QGraphicsItem* item = node(id);
                if (!item)
                    item = edge(id);
                if (item && item->isVisible() && item->isSelected() != select)
                    item->setSelected(select);
            }
        }
        m_applyingGroupSel = false;
        now.clear();
        for (const QGraphicsItem* it : selectedItems()) {
            if (it->type() == VisioNodeItem::Type)
                now.insert(static_cast<const VisioNodeItem*>(it)->id());
            else if (it->type() == VisioEdgeItem::Type)
                now.insert(static_cast<const VisioEdgeItem*>(it)->id());
        }
    }
    m_prevSelection = now;
    // Resize handles: only on a lone selected shape.
    const QString single = now.size() == 1 ? *now.cbegin() : QString(); // a shape or a connector
    if (single != m_single) {
        const QString old = std::exchange(m_single, single);
        for (const QString& id : {old, single}) {
            if (VisioNodeItem* n = node(id))
                n->update();
            else if (VisioEdgeItem* e = edge(id))
                e->update();
        }
    }
    // Frames of the selected groups (drawn in drawForeground).
    QSet<QString> groups;
    for (const QString& id : std::as_const(now))
        if (const QString g = clip::outermostGroup(currentProperties(id)); !g.isEmpty())
            groups.insert(g);
    QHash<QString, QStringList> frames;
    if (!groups.isEmpty()) {
        if (members.isEmpty())
            members = clip::groupMembers(this);
        for (const QString& g : std::as_const(groups))
            frames.insert(g, members.value(g));
    }
    if (frames != m_selectedGroups || !frames.isEmpty()) {
        m_selectedGroups = frames;
        repaintViews();
    }
}

QRectF VisioScene::groupFrame(const QString& groupId) const
{
    QRectF r;
    for (const QString& id : m_selectedGroups.value(groupId)) {
        QRectF b;
        if (const VisioNodeItem* n = node(id); n && n->isVisible())
            b = n->bodySceneRect();
        else if (const VisioEdgeItem* e = edge(id); e && e->isVisible())
            b = e->route().boundingRect();
        if (!b.isNull())
            r = r.isNull() ? b : r.united(b);
    }
    return r;
}

bool VisioScene::hasActiveInteraction() const
{
    if (!m_dragLocks.isEmpty() || isConnecting())
        return true;
    for (const VisioNodeItem* n : m_nodes)
        if (n->isDragging())
            return true;
    return false;
}

// ---------------------------------------------------------------------------
// Guides
// ---------------------------------------------------------------------------

static QRectF linesBounds(const QVector<QLineF>& lines)
{
    QRectF r;
    for (const QLineF& l : lines)
        r = r.united(QRectF(l.p1(), l.p2()).normalized().adjusted(-2, -2, 2, 2));
    return r;
}

void VisioScene::setGuideLines(const QVector<QLineF>& lines)
{
    const QRectF dirty = linesBounds(m_guides).united(linesBounds(lines));
    m_guides = lines;
    if (!dirty.isNull())
        update(dirty);
}

void VisioScene::clearGuideLines() { setGuideLines({}); }

QRectF VisioScene::visibleSceneRect() const
{
    const QList<QGraphicsView*> vs = views();
    if (vs.isEmpty())
        return sceneRect();
    const QGraphicsView* view = vs.first();
    return view->mapToScene(view->viewport()->rect()).boundingRect();
}

std::vector<core::Rect> VisioScene::guideCandidates(const VisioNodeItem* moving, const QSet<QString>& exclude) const
{
    std::vector<core::Rect> out;
    if (!m_smartGuides)
        return out;
    const QList<QGraphicsItem*> visible = items(visibleSceneRect());
    for (const QGraphicsItem* it : visible) {
        if (it->type() != VisioNodeItem::Type || it == moving || !it->isVisible())
            continue;
        const auto* n = static_cast<const VisioNodeItem*>(it);
        if (moving->isAncestorOf(n) || n->isAncestorOf(moving) || exclude.contains(n->id()))
            continue;
        out.push_back(toCore(n->bodySceneRect()));
    }
    return out;
}

// ---------------------------------------------------------------------------
// Routing
// ---------------------------------------------------------------------------

VisioNodeItem* VisioScene::effectiveEndpoint(const QString& nodeId) const
{
    VisioNodeItem* n = node(nodeId);
    // Endpoints hidden inside a collapsed container attach to the container.
    while (n && !n->isVisible()) {
        QGraphicsItem* p = n->parentItem();
        n = (p && p->type() == VisioNodeItem::Type) ? static_cast<VisioNodeItem*>(p) : nullptr;
    }
    return n;
}

QPolygonF VisioScene::computeRoute(VisioNodeItem* s, core::PortSide ss, VisioNodeItem* t, core::PortSide ts) const
{
    return toQtPolygon(core::routeOrthogonal(routeRequest(s, ss, t, ts)).points);
}

core::RouteRequest VisioScene::routeRequest(VisioNodeItem* s, core::PortSide ss, VisioNodeItem* t,
                                            core::PortSide ts) const
{
    core::RouteRequest req;
    req.source = toCore(s->portScenePos(ss));
    req.sourceSide = ss;
    req.target = toCore(t->portScenePos(ts));
    req.targetSide = ts;
    const QRectF window = routeWindow(s->portScenePos(ss), t->portScenePos(ts));
    req.bounds = toCore(window);
    // Only shapes inside the window can block this route (node grid lookup).
    for (const VisioNodeItem* n : nodesIn(window)) {
        if (!n->isVisible())
            continue;
        if (n->isContainer() && (n->isAncestorOf(s) || n->isAncestorOf(t)))
            continue; // never treat an enclosing container as an obstacle
        req.obstacles.push_back(toCore(n->bodySceneRect()));
    }
    return req;
}

void VisioScene::rerouteEdge(VisioEdgeItem* e)
{
    core::RouteRequest req;
    if (prepareRoute(e, &req))
        e->setRoute(toQtPolygon(core::routeOrthogonal(req).points));
}

void VisioScene::rerouteEdges(const QVector<VisioEdgeItem*>& edges)
{
    QVector<VisioEdgeItem*> searched;
    std::vector<core::RouteRequest> requests;
    for (VisioEdgeItem* e : edges) {
        core::RouteRequest req;
        if (prepareRoute(e, &req)) {
            searched.append(e);
            requests.push_back(std::move(req));
        }
    }
    std::vector<std::vector<core::Point>> results(requests.size());
    const int workers = std::min<int>(int(std::max(1u, std::thread::hardware_concurrency())),
                                      int(requests.size() / 8)); // small sets: not worth a thread
    std::atomic<size_t> next{0};
    auto work = [&] {
        for (size_t i = next++; i < requests.size(); i = next++)
            results[i] = core::routeOrthogonal(requests[i]).points; // pure; thread_local workspace
    };
    if (workers > 1) {
        std::vector<std::thread> pool;
        for (int w = 1; w < workers; ++w)
            pool.emplace_back(work);
        work(); // this thread too
        for (std::thread& th : pool)
            th.join();
    } else {
        work();
    }
    for (int i = 0; i < searched.size(); ++i)
        searched[i]->setRoute(toQtPolygon(results[size_t(i)]));
}

bool VisioScene::prepareRoute(VisioEdgeItem* e, core::RouteRequest* request)
{
    if (m_destroying || !e)
        return false;
    if (!m_rerouteSoon.isEmpty())
        m_rerouteSoon.remove(e->id()); // routed now: not again on the next flush
    VisioNodeItem* s = effectiveEndpoint(e->endpoints().sourceNodeId);
    VisioNodeItem* t = effectiveEndpoint(e->endpoints().targetNodeId);
    const QString edgePage = m_pages ? pageOfObject(e->id()) : QString(); // its shapes' page
    const bool layerLocked = m_pages && m_pages->lockedByLayers(e->properties(), edgePage);
    if (e->flags().testFlag(QGraphicsItem::ItemIsSelectable) == layerLocked)
        e->setFlag(QGraphicsItem::ItemIsSelectable, !layerLocked);
    if (!s || !t || s == t || (m_pages && m_pages->hiddenByLayers(e->properties(), edgePage))) {
        e->setVisible(false);
        return false;
    }
    e->setVisible(true);

    const QString style = e->routingStyle();
    if (style == QLatin1String("straight")) {
        e->setRoute(QPolygonF{s->portScenePos(e->sourceSide()), t->portScenePos(e->targetSide())});
        return false;
    }
    if (style == QLatin1String("curved")) {
        // Cubic Bezier leaving/entering along the port normals, sampled as a polyline
        // so selection, arrow heads and labels work exactly like the other styles.
        const QPointF p0 = s->portScenePos(e->sourceSide());
        const QPointF p3 = t->portScenePos(e->targetSide());
        const qreal reach = std::max(40.0, QLineF(p0, p3).length() * 0.4);
        const core::Point n0 = core::portNormal(e->sourceSide());
        const core::Point n3 = core::portNormal(e->targetSide());
        const QPointF c1 = p0 + QPointF(n0.x, n0.y) * reach;
        const QPointF c2 = p3 + QPointF(n3.x, n3.y) * reach;
        QPolygonF poly;
        constexpr int kSteps = 40;
        for (int i = 0; i <= kSteps; ++i) {
            const qreal u = static_cast<qreal>(i) / kSteps;
            const qreal v = 1.0 - u;
            poly.append(v * v * v * p0 + 3 * v * v * u * c1 + 3 * v * u * u * c2 + u * u * u * p3);
        }
        e->setRoute(poly);
        return false;
    }

    const QPolygonF manual = e->manualWaypoints();
    if (!manual.isEmpty()) {
        QPolygonF poly;
        poly.append(s->portScenePos(e->sourceSide()));
        poly += manual;
        poly.append(t->portScenePos(e->targetSide()));
        e->setRoute(poly);
        return false;
    }
    *request = routeRequest(s, e->sourceSide(), t, e->targetSide());
    return true;
}

void VisioScene::rerouteAll()
{
    rerouteEdges(QVector<VisioEdgeItem*>(m_edges.cbegin(), m_edges.cend()));
}

void VisioScene::scheduleFullReroute()
{
    if (m_destroying)
        return;
    m_fullRerouteDue = true;
    m_rerouteTimer->start();
}

QRectF VisioScene::routeWindow(const QPointF& sourcePort, const QPointF& targetPort)
{
    const QRectF span = QRectF(sourcePort, targetPort).normalized();
    // Room for detours around obstacles near the straight path; grows slowly with
    // the span (long connectors would otherwise search, and be invalidated by, huge areas).
    const qreal margin = std::max<qreal>(240.0, 0.1 * std::max(span.width(), span.height()));
    return span.adjusted(-margin, -margin, margin, margin);
}

namespace {
quint64 cellKey(int cx, int cy) { return (quint64(quint32(cx)) << 32) | quint32(cy); }
} // namespace

void VisioScene::indexArea(VisioNodeItem* n, const QRectF& area, bool insert)
{
    if (area.isEmpty())
        return;
    const int x0 = int(std::floor(area.left() / kIndexCell)), x1 = int(std::floor(area.right() / kIndexCell));
    const int y0 = int(std::floor(area.top() / kIndexCell)), y1 = int(std::floor(area.bottom() / kIndexCell));
    for (int cx = x0; cx <= x1; ++cx) {
        for (int cy = y0; cy <= y1; ++cy) {
            if (insert) {
                m_nodeGrid[cellKey(cx, cy)].append(n);
            } else {
                auto it = m_nodeGrid.find(cellKey(cx, cy));
                if (it == m_nodeGrid.end())
                    continue;
                it->removeOne(n);
                if (it->isEmpty())
                    m_nodeGrid.erase(it);
            }
        }
    }
}

QVector<VisioNodeItem*> VisioScene::nodesIn(const QRectF& r) const
{
    QVector<VisioNodeItem*> out;
    QSet<const VisioNodeItem*> seen;
    const int x0 = int(std::floor(r.left() / kIndexCell)), x1 = int(std::floor(r.right() / kIndexCell));
    const int y0 = int(std::floor(r.top() / kIndexCell)), y1 = int(std::floor(r.bottom() / kIndexCell));
    for (int cx = x0; cx <= x1; ++cx) {
        for (int cy = y0; cy <= y1; ++cy) {
            const auto it = m_nodeGrid.constFind(cellKey(cx, cy));
            if (it == m_nodeGrid.constEnd())
                continue;
            for (VisioNodeItem* n : *it)
                if (m_knownArea.value(n->id()).intersects(r) && !seen.contains(n)) {
                    seen.insert(n);
                    out.append(n);
                }
        }
    }
    return out;
}

void VisioScene::growSceneRect(const QRectF& area)
{
    if (area.isEmpty() || sceneRect().contains(area))
        return;
    constexpr qreal kPageMargin = 400.0; // room to drop new shapes next to the content
    setSceneRect(sceneRect().united(area.adjusted(-kPageMargin, -kPageMargin, kPageMargin, kPageMargin)));
}

void VisioScene::markDirty(const QRectF& sceneRect)
{
    if (!sceneRect.isEmpty())
        m_dirtyAreas.append(sceneRect);
}

void VisioScene::noteNodeArea(VisioNodeItem* n)
{
    const QRectF now = n->isVisible() ? n->bodySceneRect() : QRectF();
    const QRectF before = m_knownArea.value(n->id());
    if (now == before)
        return;
    markDirty(before); // vacated: routes nearby may get shorter
    if (!now.isEmpty())
        m_occupiedAreas.append(now); // covered: only routes through it must move
    indexArea(n, before, false);
    indexArea(n, now, true);
    m_knownArea.insert(n->id(), now);
    if (!m_bulkLoading && !sceneRect().contains(now))
        growSceneRect(now);
    if (!m_bulkLoading && !m_destroying)
        m_rerouteTimer->start(); // debounced: one pass after a burst of moves
}

void VisioScene::rerouteDirty()
{
    if (m_destroying)
        return;
    if (m_fullRerouteDue) {
        m_fullRerouteDue = false;
        m_dirtyAreas.clear();
        m_occupiedAreas.clear();
        rerouteAll();
        return;
    }
    if (m_dirtyAreas.isEmpty() && m_occupiedAreas.isEmpty())
        return;
    const QVector<QRectF> dirty = std::exchange(m_dirtyAreas, {});
    QRectF all;
    for (const QRectF& r : dirty)
        all |= r;
    // Covered areas, grown by the router's clearance: a grid point closer than
    // obstacleMargin + gridSize / 2 to a shape is blocked (core/OrthoRouter).
    const core::RouterConfig router;
    const qreal reach = router.obstacleMargin + router.gridSize / 2.0 + 1.0;
    QVector<QRectF> occupied = std::exchange(m_occupiedAreas, {});
    QRectF allOccupied;
    for (QRectF& r : occupied) {
        r.adjust(-reach, -reach, reach, reach);
        allOccupied |= r;
    }
    // The router adds port stubs and a 3-cell border to the window: test a bit wider.
    constexpr qreal kSlack = 80.0;
    QVector<VisioEdgeItem*> due;
    for (VisioEdgeItem* e : std::as_const(m_edges)) {
        const VisioNodeItem* s = effectiveEndpoint(e->endpoints().sourceNodeId);
        const VisioNodeItem* t = effectiveEndpoint(e->endpoints().targetNodeId);
        if (!s || !t)
            continue;
        bool reroute = false;
        if (!dirty.isEmpty()) {
            const QRectF w = routeWindow(s->portScenePos(e->sourceSide()), t->portScenePos(e->targetSide()))
                                 .adjusted(-kSlack, -kSlack, kSlack, kSlack);
            if (w.intersects(all))
                for (const QRectF& r : dirty)
                    if (w.intersects(r)) {
                        reroute = true;
                        break;
                    }
        }
        if (!reroute && !occupied.isEmpty())
            reroute = routeBlockedBy(e, occupied, allOccupied);
        if (reroute)
            due.append(e);
    }
    rerouteEdges(due);
}

bool VisioScene::routeBlockedBy(const VisioEdgeItem* e, const QVector<QRectF>& areas, const QRectF& all) const
{
    // A connector not routed yet (new, hidden) is routed by whoever queued it.
    const QPolygonF& route = e->route();
    if (route.size() < 2 || !route.boundingRect().adjusted(-1, -1, 1, 1).intersects(all))
        return false;
    for (int i = 1; i < route.size(); ++i) {
        // Orthogonal segments: their bounding box is the segment (others: conservative).
        const QRectF seg = QRectF(route[i - 1], route[i]).normalized().adjusted(-0.5, -0.5, 0.5, 0.5);
        if (!seg.intersects(all))
            continue;
        for (const QRectF& r : areas)
            if (seg.intersects(r))
                return true;
    }
    return false;
}

void VisioScene::nodeGeometryChanged(VisioNodeItem* n)
{
    if (m_destroying || !n || !m_nodes.contains(n->id()))
        return;
    // Obstacle index first: the connectors below are routed around the new areas.
    noteNodeArea(n);
    if (n->isContainer()) // children moved/hid with it
        for (const QString& d : descendantIds(n->id()))
            if (VisioNodeItem* child = node(d))
                noteNodeArea(child);
    QSet<VisioEdgeItem*> affected;
    for (VisioEdgeItem* e : edgesAttachedTo(n->id()))
        affected.insert(e);
    if (n->isContainer())
        for (const QString& d : descendantIds(n->id()))
            for (VisioEdgeItem* e : edgesAttachedTo(d))
                affected.insert(e);
    for (VisioEdgeItem* e : affected) {
        if (m_deferReroutes > 0)
            rerouteSoon(e);
        else
            rerouteEdge(e);
    }
    // Find-hit halos are foreground drawings around (and slightly outside) the
    // items; repaint so a moving hit does not leave halo trails.
    if (!m_searchHits.isEmpty())
        repaintViews();
}

// ---------------------------------------------------------------------------
// Connector creation
// ---------------------------------------------------------------------------

qreal VisioScene::viewScale() const
{
    const QList<QGraphicsView*> vs = views();
    if (vs.isEmpty())
        return 1.0;
    const qreal s = std::abs(vs.first()->transform().m11());
    return s > 0.001 ? s : 1.0;
}

qreal VisioScene::portHitRadius(const VisioNodeItem* node) const
{
    const QSizeF size = node->bodyRect().size();
    const qreal cap = 0.3 * std::min(size.width(), size.height());
    return std::max(VisioNodeItem::kPortHitRadius, std::min(VisioNodeItem::kPortHitRadius / viewScale(), cap));
}

bool VisioScene::findMagneticPort(const QPointF& scenePos, VisioNodeItem** out, core::PortSide* side) const
{
    // Over a shape's body: its nearest port (the innermost shape wins, so a device
    // inside a container is picked over the container). Lets a connector be
    // dropped on shapes that are tiny at the current zoom.
    VisioNodeItem* under = nullptr;
    for (QGraphicsItem* it : items(scenePos)) {
        if (it->type() != VisioNodeItem::Type)
            continue;
        auto* n = static_cast<VisioNodeItem*>(it);
        if (n->id() == m_connectSourceId || !n->isVisible() || !n->bodySceneRect().contains(scenePos))
            continue;
        if (!under || under->isAncestorOf(n))
            under = n;
    }
    if (under) {
        qreal bestD = 1e18;
        for (core::PortSide s : {core::PortSide::North, core::PortSide::South, core::PortSide::East,
                                 core::PortSide::West}) {
            const qreal d = QLineF(under->portScenePos(s), scenePos).length();
            if (d < bestD) {
                bestD = d;
                *side = s;
            }
        }
        *out = under;
        return true;
    }
    // Near a port: magnet radius in screen pixels.
    qreal best = kMagnetRadius / viewScale();
    bool found = false;
    for (VisioNodeItem* n : m_nodes) {
        if (n->id() == m_connectSourceId || !n->isVisible())
            continue;
        core::PortSide s = core::PortSide::West;
        if (n->portAt(scenePos, best, &s)) {
            const QPointF d = n->portScenePos(s) - scenePos;
            best = std::hypot(d.x(), d.y());
            *out = n;
            *side = s;
            found = true;
        }
    }
    return found;
}

bool VisioScene::isHighlightedPort(const VisioNodeItem* n, core::PortSide side) const
{
    return isConnecting() && n && n->id() == m_hoverTargetId && side == m_hoverTargetSide;
}

void VisioScene::requestLinkActivation(const QString& shapeId)
{
    QMetaObject::invokeMethod(this, [this, shapeId] { emit linkActivated(shapeId); }, Qt::QueuedConnection);
}

QStringList VisioScene::linksTo(const QString& targetId) const
{
    QStringList out;
    for (const QString& id : m_linkers)
        if (const VisioNodeItem* n = node(id); n && n->linkTarget() == targetId)
            out.append(id);
    return out;
}

void VisioScene::rebuildLinkIndex()
{
    m_linkers.clear();
    for (const VisioNodeItem* n : std::as_const(m_nodes))
        if (n->hasLink())
            m_linkers.insert(n->id());
}

void VisioScene::refreshLinks(const QString& changedId)
{
    if (changedId.isEmpty()) { // objects added / removed (a target may be gone or back), page switch
        rebuildLinkIndex();
        if (!m_linkers.isEmpty())
            repaintViews();
        return;
    }
    // One object's properties changed: did it gain, lose or retarget its link? The
    // badge lies inside the shape, so repainting the shape repaints the badge.
    VisioNodeItem* n = node(changedId);
    if (n && n->hasLink())
        m_linkers.insert(changedId);
    else
        m_linkers.remove(changedId);
    if (n)
        n->update();
}

bool VisioScene::linkBadgeRect(const QString& id, QRectF* rect) const
{
    const VisioNodeItem* n = node(id);
    if (!n || !n->hasLink() || !n->isVisible())
        return false;
    const qreal zoom = viewScale();
    const qreal r = 8.0 / zoom; // constant size on screen
    const QRectF body = n->bodySceneRect();
    // Inside the bottom-right corner, clear of the resize handle; on the corner when
    // the shape is too small on screen for that.
    QPointF c = body.bottomRight();
    if (body.width() >= 5 * r && body.height() >= 5 * r)
        c -= QPointF(r + 5.0 / zoom, r + 5.0 / zoom);
    *rect = QRectF(c.x() - r, c.y() - r, 2 * r, 2 * r);
    return true;
}

QString VisioScene::linkBadgeAt(const QPointF& scenePos) const
{
    for (const QString& id : m_linkers) {
        QRectF r;
        if (linkBadgeRect(id, &r) && QLineF(r.center(), scenePos).length() <= r.width() / 2 + 1.0 / viewScale())
            return id;
    }
    return {};
}

QString VisioScene::linkTip(const QString& id) const
{
    const VisioNodeItem* n = node(id);
    if (!n || !n->hasLink())
        return {};
    const VisioNodeItem* target = node(n->linkTarget());
    if (!target)
        return tr("<b>Link</b>: its target was deleted<br>Right-click &gt; Change Link... or Remove Link");
    const QString page = pageOfObject(target->id());
    const QString where =
        !pages() || page == currentPage() ? tr("on this page") : tr("on %1").arg(pages()->nameOf(page));
    return tr("<b>Link</b> to %1 %2<br>Click the badge to go there; Previous View (Alt+Left) comes back")
        .arg(target->label().toHtmlEscaped(), where.toHtmlEscaped());
}

void VisioScene::beginConnection(VisioNodeItem* source, core::PortSide side)
{
    cancelConnection();
    m_connectSourceId = source->id();
    m_connectSide = side;
    m_preview = new QGraphicsPathItem();
    m_preview->setPen(QPen(QColor(0x25, 0x63, 0xEB), 1.5, Qt::DashLine));
    m_preview->setZValue(1000.0);
    m_preview->setAcceptedMouseButtons(Qt::NoButton);
    addItem(m_preview); // scene owns it until cancelConnection()
    update();           // nodes show their ports while connecting
}

void VisioScene::updateConnection(const QPointF& scenePos)
{
    VisioNodeItem* source = node(m_connectSourceId);
    if (!source || !m_preview)
        return;
    VisioNodeItem* target = nullptr;
    core::PortSide targetSide = core::PortSide::West;
    const bool snapped = findMagneticPort(scenePos, &target, &targetSide);

    const QString oldHover = m_hoverTargetId;
    m_hoverTargetId = snapped ? target->id() : QString();
    m_hoverTargetSide = targetSide;
    if (VisioNodeItem* o = node(oldHover))
        o->update();
    if (snapped)
        target->update();

    QPolygonF poly;
    if (snapped) {
        poly = computeRoute(source, m_connectSide, target, targetSide);
    } else {
        const QPointF from = source->portScenePos(m_connectSide);
        const QPointF d = scenePos - from;
        core::PortSide free = core::PortSide::West;
        if (std::abs(d.x()) >= std::abs(d.y()))
            free = d.x() >= 0 ? core::PortSide::West : core::PortSide::East;
        else
            free = d.y() >= 0 ? core::PortSide::North : core::PortSide::South;
        poly = toQtPolygon(core::fallbackRoute(toCore(from), m_connectSide, toCore(scenePos), free, 20.0));
    }
    QPainterPath path;
    if (!poly.isEmpty()) {
        path.moveTo(poly.first());
        for (int i = 1; i < poly.size(); ++i)
            path.lineTo(poly.at(i));
    }
    m_preview->setPath(path);
}

void VisioScene::finishConnection(const QPointF& scenePos)
{
    updateConnection(scenePos);
    const QString sourceId = m_connectSourceId;
    const core::PortSide sourceSide = m_connectSide;
    const QString targetId = m_hoverTargetId;
    const core::PortSide targetSide = m_hoverTargetSide;
    const QString reattach = std::exchange(m_reattachEdge, {});
    cancelConnection();
    if (sourceId.isEmpty() || targetId.isEmpty() || sourceId == targetId)
        return;
    if (!reattach.isEmpty())
        emit reattachRequested(reattach, m_reattachSource, targetId, portName(targetSide));
    else
        emit connectionRequested(sourceId, portName(sourceSide), targetId, portName(targetSide));
}

void VisioScene::beginReattach(VisioEdgeItem* e, bool movingSource)
{
    const EdgeEndpoints& ep = e->endpoints();
    VisioNodeItem* fixed = node(movingSource ? ep.targetNodeId : ep.sourceNodeId);
    if (!fixed)
        return;
    beginConnection(fixed, movingSource ? e->targetSide() : e->sourceSide());
    m_reattachEdge = e->id();
    m_reattachSource = movingSource;
}

void VisioScene::requestWaypoints(VisioEdgeItem* e, const QPolygonF& interior)
{
    emit waypointsRequested(e->id(), VisioEdgeItem::waypointsToJson(interior));
}

void VisioScene::cancelConnection()
{
    if (m_preview) {
        delete m_preview; // removes itself from the scene
        m_preview = nullptr;
    }
    const QString hover = m_hoverTargetId;
    m_connectSourceId.clear();
    m_hoverTargetId.clear();
    if (VisioNodeItem* h = node(hover))
        h->update();
    if (!m_destroying)
        update();
}

// ---------------------------------------------------------------------------
// Painting
// ---------------------------------------------------------------------------

void VisioScene::drawBackground(QPainter* painter, const QRectF& rect)
{
    painter->fillRect(rect, QColor(0xFF, 0xFF, 0xFF));
    if (!m_showGrid)
        return;
    const qreal g = kGridSize;
    const qreal left = std::floor(rect.left() / g) * g;
    const qreal top = std::floor(rect.top() / g) * g;
    const qreal cols = rect.width() / g;
    const qreal rows = rect.height() / g;
    const bool drawMinor = cols < 400 && rows < 400; // skip minor lines when zoomed far out

    QVector<QLineF> minor;
    QVector<QLineF> major;
    for (qreal x = left; x <= rect.right(); x += g) {
        const bool isMajor = (static_cast<long long>(std::llround(x / g)) % 5) == 0;
        if (isMajor)
            major.append(QLineF(x, rect.top(), x, rect.bottom()));
        else if (drawMinor)
            minor.append(QLineF(x, rect.top(), x, rect.bottom()));
    }
    for (qreal y = top; y <= rect.bottom(); y += g) {
        const bool isMajor = (static_cast<long long>(std::llround(y / g)) % 5) == 0;
        if (isMajor)
            major.append(QLineF(rect.left(), y, rect.right(), y));
        else if (drawMinor)
            minor.append(QLineF(rect.left(), y, rect.right(), y));
    }
    painter->setPen(QPen(QColor(0xF1, 0xF5, 0xF9), 0)); // cosmetic
    painter->drawLines(minor);
    painter->setPen(QPen(QColor(0xE2, 0xE8, 0xF0), 0));
    painter->drawLines(major);
}

void VisioScene::setProblemMarkers(const QHash<QString, QString>& markers, const QHash<QString, QString>& tips)
{
    m_problemTips = tips;
    if (markers == m_problems)
        return;
    m_problems = markers;
    repaintViews();
}

bool VisioScene::problemBadgeCenter(const QString& id, QPointF* at) const
{
    if (const VisioNodeItem* n = node(id)) {
        if (!n->isVisible())
            return false;
        *at = n->bodySceneRect().topRight();
        return true;
    }
    if (const VisioEdgeItem* e = edge(id)) {
        const QPolygonF route = e->route();
        if (!e->isVisible() || route.size() < 2)
            return false;
        *at = (route.at(route.size() / 2 - (route.size() % 2 ? 0 : 1)) + route.at(route.size() / 2)) / 2;
        return true;
    }
    return false;
}

QString VisioScene::problemBadgeAt(const QPointF& scenePos) const
{
    const qreal r = 9.0 / viewScale(); // as drawn in drawForeground
    for (auto it = m_problems.constBegin(); it != m_problems.constEnd(); ++it) {
        QPointF at;
        if (problemBadgeCenter(it.key(), &at) && QLineF(at, scenePos).length() <= r)
            return it.key();
    }
    return {};
}

void VisioScene::setSearchHits(const QStringList& ids)
{
    if (ids == m_searchHits)
        return;
    m_searchHits = ids;
    repaintViews();
}

void VisioScene::repaintViews()
{
    // Straight to the viewports: QGraphicsScene::update() is silently dropped
    // while the scene already has a full update pending, which left Find halos
    // undrawn (or stale) until something else repainted the view.
    for (QGraphicsView* v : views())
        v->viewport()->update();
}

void VisioScene::drawForeground(QPainter* painter, const QRectF& rect)
{
    if (!m_searchHits.isEmpty()) {
        // Amber halo around every Find hit, drawn above all items.
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        QPen halo(QColor(0xF5, 0x9E, 0x0B, 200), 5.0);
        halo.setCosmetic(true);
        halo.setJoinStyle(Qt::RoundJoin);
        painter->setBrush(Qt::NoBrush);
        for (const QString& id : std::as_const(m_searchHits)) {
            if (VisioNodeItem* n = node(id)) {
                if (!n->isVisible())
                    continue; // inside a collapsed container
                const QRectF r = n->bodySceneRect().adjusted(-5, -5, 5, 5);
                if (!r.intersects(rect))
                    continue;
                painter->setPen(halo);
                painter->drawRoundedRect(r, 6, 6);
            } else if (VisioEdgeItem* e = edge(id)) {
                if (!e->isVisible() || !e->sceneBoundingRect().intersects(rect))
                    continue;
                painter->setPen(halo);
                painter->drawPath(e->mapToScene(e->path()));
            }
        }
        painter->restore();
    }

    if (!m_copyGhost.isEmpty()) {
        // Ctrl+drag: where the copies will land.
        painter->save();
        QPen pen(QColor(0x25, 0x63, 0xEB), 1.2, Qt::DashLine);
        pen.setCosmetic(true);
        painter->setPen(pen);
        painter->setBrush(QColor(0x25, 0x63, 0xEB, 30));
        for (const QRectF& r : std::as_const(m_copyGhost))
            if (r.intersects(rect))
                painter->drawRect(r);
        painter->restore();
    }

    if (!m_selectedGroups.isEmpty()) {
        // Selected groups: a dashed frame around all of their members.
        painter->save();
        QPen pen(QColor(0x25, 0x63, 0xEB), 1.2, Qt::DashLine);
        pen.setCosmetic(true);
        painter->setPen(pen);
        painter->setBrush(Qt::NoBrush);
        const qreal pad = 6.0 / viewScale();
        for (auto it = m_selectedGroups.constBegin(); it != m_selectedGroups.constEnd(); ++it) {
            const QRectF frame = groupFrame(it.key()).adjusted(-pad, -pad, pad, pad);
            if (!frame.isNull() && frame.intersects(rect))
                painter->drawRect(frame);
        }
        painter->restore();
    }

    if (!m_problems.isEmpty()) {
        // A small "!" badge at the top-right corner of shapes / the middle of connectors.
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        const qreal zoom = viewScale();
        const qreal r = 9.0 / zoom; // constant size on screen
        QFont f = painter->font();
        f.setBold(true);
        f.setPointSizeF(std::max(1.0, 9.0 / zoom));
        painter->setFont(f);
        for (auto it = m_problems.constBegin(); it != m_problems.constEnd(); ++it) {
            QPointF at;
            if (!problemBadgeCenter(it.key(), &at))
                continue;
            const QRectF badge(at.x() - r, at.y() - r, 2 * r, 2 * r);
            if (!badge.intersects(rect))
                continue;
            const QColor c = it.value() == QLatin1String("error")     ? QColor(0xDC, 0x26, 0x26)
                             : it.value() == QLatin1String("warning") ? QColor(0xF5, 0x9E, 0x0B)
                                                                      : QColor(0x25, 0x63, 0xEB);
            painter->setPen(QPen(Qt::white, 1.5 / zoom));
            painter->setBrush(c);
            painter->drawEllipse(badge);
            painter->setPen(Qt::white);
            painter->drawText(badge, Qt::AlignCenter, it.value() == QLatin1String("info") ? QStringLiteral("i")
                                                                                          : QStringLiteral("!"));
        }
        painter->restore();
    }

    if (!m_linkers.isEmpty() && !m_exporting) {
        // Link badges: a chain in a teal disc (red: the target was deleted).
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        const qreal zoom = viewScale();
        for (const QString& id : std::as_const(m_linkers)) {
            QRectF badge;
            if (!linkBadgeRect(id, &badge) || !badge.intersects(rect))
                continue;
            const bool broken = !node(node(id)->linkTarget());
            painter->save();
            painter->translate(badge.center());
            painter->scale(1.0 / zoom, 1.0 / zoom); // draw in screen pixels: radius 8
            painter->setPen(QPen(Qt::white, 1.5));
            painter->setBrush(broken ? QColor(0xDC, 0x26, 0x26) : QColor(0x0D, 0x94, 0x88));
            painter->drawEllipse(QPointF(0, 0), 8.0, 8.0);
            painter->rotate(-45);
            painter->setPen(QPen(Qt::white, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter->setBrush(Qt::NoBrush);
            painter->drawRoundedRect(QRectF(-6.0, -2.4, 7.0, 4.8), 2.4, 2.4);
            painter->drawRoundedRect(QRectF(-1.0, -2.4, 7.0, 4.8), 2.4, 2.4);
            painter->restore();
        }
        painter->restore();
    }

    if (m_guides.isEmpty())
        return;
    QPen pen(QColor(0xEC, 0x48, 0x99)); // #EC4899
    pen.setWidthF(1.0);
    pen.setCosmetic(true);
    pen.setStyle(Qt::DashLine);
    painter->save();
    painter->setPen(pen);
    painter->drawLines(m_guides);
    painter->restore();
}

} // namespace visio
