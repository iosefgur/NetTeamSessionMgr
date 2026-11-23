# Network Designer client: a code-designer analysis

_Level: analysis · Analysis 2 of `D:/proj/NetTeamSessionMgr/frontend` · Generated 2026-11-22T13:20:49+00:00_

## Goal: a shared, live network diagram editor

Qt 6 Widgets / C++17 desktop client ('visio_designer') of NetTeamSessionMgr. Every user edits one shared, live network diagram stored on a FastAPI + PostgreSQL server; the client keeps no local document (there is no Save). It speaks a JSON-over-WebSocket sync protocol (INIT_GRAPH, LOCK/LOCK_ACK, CREATE[_BATCH], UPDATE[_BATCH], DELETE, OBJECT_* broadcasts, CONFLICT, PAGES, RULES, LIBRARY; documented in the repository's sync-protocol skill, outside this scope) and logs in over HTTP (/auth/login, /auth/register). Engineering rules from the repository CLAUDE.md are visible in the code: (1) multi-object LOCKs always use lexicographically sorted ids (SyncClient::sortedUnique), (3) undo/redo is per-user, uses QUndoCommand deltas, locks first and sends expected_version so nobody silently overwrites a newer foreign edit, (4) drag UPDATEs are throttled to 50 ms with QElapsedTimer, (5) Qt parent/child ownership everywhere. Build (CMakeLists.txt) splits the code into three targets: visio_core (Qt-free algorithms, static lib), visio_app (everything except main(), so GUI tests can link it) and the visio_designer executable; 22 QtTest executables plus a manual_shots screenshot tool. Feature surface: stencil (Shapes) libraries per user and team, containers, groups, A*-routed orthogonal connectors with line jumps, smart guides and snap-to-grid, pages and layers, Shape/Connector Data, team-wide validation rules with a Problems pane, Data Graphics, Shape Reports, automatic layouts, links between shapes, Find, a built-in searchable user manual, and import/export of Visio (.vsdx/.vstx/.vssx and macro variants), CSV, SVG, EMF and DXF. Size: about 27,400 lines in src/ (MainWindow.cpp 3134, VisioScene.cpp 2144 and VisioFormat.cpp 1958 lines are the largest files).

## Overview: seven layers plus tests

The client is split into seven layers. The **UI** (`MainWindow` as composition root) wires everything. The **canvas** holds the live replica of the server graph. The **undo** layer turns every edit into a server-confirmed, two-phase command. **Network clients** carry the WebSocket and HTTP traffic. The **domain model** holds pages, rules, libraries and the clipboard. **Import/export** handles Visio, CSV, SVG, EMF and DXF. A **Qt-free algorithm core** supplies routing, snapping, layout and line jumps. Build targets: `visio_core` (static lib), `visio_app` (everything except `main()`, so GUI tests can link it) and the `visio_designer` executable.

**Goal and high-level parts**

```mermaid
flowchart TD
  goal["Network Designer client<br/>shared live network diagram"]
  ui["Application UI<br/>MainWindow, Ribbon, panes, dialogs"]
  canvas["Canvas<br/>VisioScene, node and edge items"]
  undo["Collaborative undo<br/>UndoCoordinator, commands, EditLock"]
  net["Network clients<br/>SyncClient, AuthClient"]
  model["Domain model<br/>pages, rules, libraries, clipboard"]
  io["Import / export<br/>Visio, CSV, SVG, EMF, DXF"]
  core["Algorithm core (Qt-free)<br/>router, guides, layout, hops"]
  server[("Backend server<br/>FastAPI + PostgreSQL")]
  goal --> ui
  ui --> canvas
  ui --> undo
  ui --> io
  ui --> model
  undo --> canvas
  undo --> net
  canvas --> net
  canvas --> core
  canvas --> model
  io --> model
  net <-->|"WebSocket JSON + HTTP auth"| server
```

## Part: Application UI

src/ui and src/main.cpp. main() sets the Fusion style and Segoe UI font, parses --server/--user, shows MainWindow and the login dialog (cancel exits). MainWindow (header 267 lines, implementation 3134 lines) owns and wires everything as Qt children: SyncClient, VisioScene, CanvasView, QUndoStack + UndoCoordinator, personal and shared StencilLibrary, PageSet, RuleSet + RuleHistory, AuthClient, and docks (Shapes palette, Problems, Find). It implements most commands (clipboard, groups, align/distribute, links, pages and layers, Re-Layout, import/export, Shape Data editing, validation scheduling debounced at 400 ms). Ribbon is a Visio-style tabbed toolbar of QActions owned by MainWindow. CanvasView handles stencil drops, zoom/pan, view history and forwards context menus and double-clicks so items are never deleted inside their own handlers. Many dialogs: Login, Rules, BulkEdit, Connect, Format, ShapeData, Layers, DataGraphics, Report, StencilItem; HelpWindow renders the compiled-in user manual with search; InlineTextEditor edits text in place.

## Part: Canvas (shared diagram mirror)

src/canvas. VisioScene (QGraphicsScene) is the live replica of the server graph: it owns VisioNodeItem / VisioEdgeItem objects in hashes by id, applies INIT_GRAPH and OBJECT_* events idempotently and version-gated (version <= known is ignored), tracks lastForeignVersion per object for undo safety, maintains lock state, runs the drag protocol (LOCK -> throttled live UPDATEs -> final UPDATE -> UNLOCK, with a 10 s lock heartbeat under the 30 s server TTL), connector creation from magnetic ports, smart guides, groups, pages/layers visibility, links, data graphics, problem markers and Find halos drawn in drawForeground. Routing is incremental: dirty areas (obstacles left) and occupied areas (obstacles arrived) decide which connectors to reroute, an obstacle grid with 512 px cells replaces QGraphicsScene::items() lookups, bursts are deferred to one pass, and large batches are routed on all cores with std::thread workers. VisioNodeItem: shape/container item (pos == properties x,y relative to the parent container, snap in itemChange, 4 ports, lock-on-press, resize handles, Ctrl+drag copy). VisioEdgeItem: connector (orthogonal / straight / curved, manual waypoints, arrows, label, hops). VisioScene.cpp is 2144 lines and carries many responsibilities.

**Canvas classes**

```mermaid
classDiagram
  class QGraphicsScene
  class VisioScene {
    +loadSnapshot(objects, edges)
    +onObjectUpdated(id, props, version, by)
    +ensureObjects(records)
    +requestDragLock(node, followers)
    +commitNodeDrag(...)
    +rerouteDirty()
    +lastForeignVersion(id) int
  }
  class VisioNodeItem {
    -m_props
    -m_confirmedProps
    -m_version
    -m_throttle
    +acceptDragLock(ids) bool
  }
  class VisioEdgeItem {
    +setRoute(polyline)
    +setJumps(...)
    +manualWaypoints()
  }
  class LockBadgeItem
  class SyncClient
  class PageSet
  QGraphicsScene <|-- VisioScene
  VisioScene o-- VisioNodeItem : m_nodes
  VisioScene o-- VisioEdgeItem : m_edges
  VisioNodeItem *-- LockBadgeItem
  VisioScene --> SyncClient : events / LOCK UPDATE UNLOCK
  VisioScene --> PageSet : visibility
  VisioScene ..> routeOrthogonal : A*
```

## Part: Collaborative undo/redo

src/undo. QUndoCommand::undo()/redo() are synchronous, but every change must first be accepted by the server. GraphCommand splits a command into plan(direction) -> NetPlan (ids to LOCK, creates, updates with expected versions, deletes, page ops, ownSince preconditions, blockedReason) and a purely local, idempotent undo()/redo() that UndoCoordinator calls only after the server confirmed the plan. UndoCoordinator runs one job at a time (later requests queue): plan -> LOCK sorted ids -> check ownSince against lastForeignVersion -> page ops before -> CREATE_BATCH or pipelined CREATEs (window 200) -> UPDATE_BATCH or pipelined UPDATEs (window 200, expected_version) -> DELETE (retry once on LOCK_REQUIRED) -> page ops after -> push/undo/redo on the QUndoStack -> UNLOCK. On CONFLICT/ERROR/timeout it unlocks, shows a status message and leaves the stack untouched (no global rollback). A generation counter invalidates stale callbacks after reset(). EditLock holds a pessimistic lock while a dialog is open (targets plus immediate connections), heartbeats every 10 s, and can hand its locks to the coordinator (takeIds / adoptedLocks) without a gap. PageCommands add undoable page operations; rule and library edits have their own histories in the model layer.

**Undo layer classes**

```mermaid
classDiagram
  class QUndoCommand
  class GraphCommand {
    <<abstract>>
    +plan(direction) NetPlan
    +recordVersions(direction, versions)
  }
  class NetPlan {
    blockedReason
    lockIds
    ownSince
    creates
    updates
    deletes
    pageOpsBefore / After
  }
  class UndoCoordinator {
    +submit(cmd, adoptedLocks)
    +requestUndo()
    +requestRedo()
    -runNext()
  }
  class EditLock {
    +acquire(targets) bool
    +takeIds() list
  }
  QUndoCommand <|-- GraphCommand
  GraphCommand <|-- MoveNodesCommand
  GraphCommand <|-- PropertyCommand
  GraphCommand <|-- MultiPropertyCommand
  GraphCommand <|-- CreateObjectsCommand
  GraphCommand <|-- ReplaceObjectsCommand
  GraphCommand <|-- DeleteObjectsCommand
  GraphCommand <|-- PageCommand
  GraphCommand <|-- DeletePageCommand
  GraphCommand ..> NetPlan : creates
  UndoCoordinator --> GraphCommand : executes
  UndoCoordinator --> QUndoStack : push/undo/redo on success
  EditLock ..> UndoCoordinator : hands over locks
```

## Part: Network clients

src/net. SyncClient wraps one QWebSocket to <base>/ws/<user> with a Bearer token. Fully asynchronous on the GUI thread. Requests carry a req_id; callbacks are invoked exactly once (success, failure, conflict, timeout 8 s for LOCK, op timeout for others, or DISCONNECTED). Correlation: LOCK->LOCK_ACK.req_id; CREATE->OBJECT_CREATED.req_id; UPDATE->CONFLICT/ERROR.req_id or the next own OBJECT_UPDATED for that id (per-id FIFO is exact because the server handles one socket in order); DELETE likewise with a FIFO. Callbacks bound to a destroyed context QObject are skipped (QPointer); a LOCK_ACK for a dead request is answered with UNLOCK. Reconnects with exponential backoff 1 s to 15 s, except on close codes 4401/4409/4000 (session refused) which raise authenticationRequired. AuthClient: HTTP POST login/register/logout on the http(s) base derived from the ws(s) URL; the password is never stored.

**Network and model classes**

```mermaid
classDiagram
  class SyncClient {
    +open(base, user, token)
    +lock(ids, ctx, cb) int
    +create / createBatch
    +update(id, props, expectedVersion)
    +updateBatch / remove / unlock
    -onTextMessage(text)
    -m_locks / m_ops / m_updateFifo
  }
  class AuthClient {
    +login()
    +signUp()
    +logout()
  }
  class ObjectRecord {
    id
    objectType
    parentId
    properties
    version
    lockedBy
    endpoints
  }
  class PageSet
  class RuleSet
  class StencilLibrary
  class RuleHistory
  class LibraryHistory
  AuthClient ..> SyncClient : token
  SyncClient ..> ObjectRecord
  SyncClient --> PageSet : pagesReceived
  SyncClient --> RuleSet : rulesReceived
  SyncClient --> StencilLibrary : libraryReceived
  RuleHistory --> RuleSet
  RuleHistory --> SyncClient
  LibraryHistory --> StencilLibrary
  LibraryHistory --> SyncClient
```

## Part: Domain model

src/model: GUI-free (but Qt Core) domain types. GraphTypes.h: wire records ObjectRecord (one graph_objects row, plus EdgeEndpoints for EDGE rows), NodeMove and JSON parsing helpers; type constants NODE / CONTAINER / EDGE. Pages.h: Page, Layer and PageSet (mirror of the server page list; layer visibility / lock / print / colour rules; a foreign-change sequence counter used for page undo safety; a local layer preview (previewLayers / endPreview) that the Layers dialog shows while it is open and that the server's PAGES echo ends). ValidationRules + Validator: team-wide rules (kinds unconnected, required, pattern, port_capacity, unique, ends_equal ...) evaluated locally and linearly over a GraphView snapshot; RuleSet mirror and RuleHistory (separate undo stack for rule edits). StencilLibrary + LibraryHistory: personal and shared Shapes libraries with their own undo stack. DataGraphics: per-page text/colour/icon/bar decorations. Clipboard: self-contained JSON clip (MIME application/x-netteam-diagram+json) and group helpers. Report: Shape Reports to CSV/TSV/HTML. ObjectSearch: Find matching. NodeDefaults: default Shape Data (vendor, type, ports, port_count, speed, sfp) and Connector Data keys.

## Part: File import and export

src/io. Two pipelines. (a) Structured formats map directly to ObjectRecords: VisioFormat reads/writes Visio 2013+ Open XML packages via ZipArchive (wraps Qt's private QZipReader/QZipWriter from Qt6::CorePrivate), resolving masters, flattening groups, mapping network-stencil masters to device kinds and glued connectors to connections; exported shapes keep the app's own properties in a hidden User cell for lossless round trips; macros are never run; stencils map to Shapes library categories. CsvFormat: one table, forgiving import (separator detection, header aliases, id-or-label references, grid layout when x/y missing). (b) Vector formats go through a neutral VectorDrawing: export paints the scene into a recording paint device (SceneCapture) and SvgFormat / EmfFormat / DxfFormat serialise it; import parses into VectorItems that recordsFromDrawing turns into plain shapes. ImportCommon supplies guessShape, choosePorts, orderForCreate (parents before children, nodes before edges) and newObjectId. MainWindow::importFile caps imports at 20,000 objects and submits them as one CreateObjectsCommand placed right of the existing content.

**Import / export pipelines**

```mermaid
flowchart LR
  subgraph Structured
    vsdx[".vsdx / .vstx"] <--> VF[VisioFormat]
    VF --- ZIP[ZipArchive]
    csv[".csv"] <--> CF[CsvFormat]
  end
  subgraph Vector
    svg[".svg"] <--> SVG[SvgFormat]
    emf[".emf"] <--> EMF[EmfFormat]
    dxf[".dxf"] <--> DXF[DxfFormat]
    SVG <--> VD[VectorDrawing]
    EMF <--> VD
    DXF <--> VD
  end
  VF --> REC[ObjectRecords]
  CF --> REC
  VD -->|recordsFromDrawing| REC
  REC -->|CreateObjectsCommand| UC[UndoCoordinator]
  SCENE[VisioScene] -->|captureScene| VD
  SCENE -->|records + routes| VF
  SCENE -->|records| CF
```

## Part: Algorithm core (visio_core)

Static library src/core, plain C++17 with no Qt dependency (CMake target visio_core). Geometry.h defines Point, Rect, Segment and PortSide (NORTH/SOUTH/EAST/WEST with y-down normals). OrthoRouter: A* on a 20 px grid aligned with the snap grid, obstacles inflated by 10 px, mandatory 20 px port stubs, Manhattan heuristic, +15 turn penalty, collinear simplification, a 250,000-cell guard that falls back to a local window and then to an obstacle-agnostic Z/L route; per-thread reusable workspace (thread_local) with a generation counter so no per-call clearing is needed. GuideSnap: smart-guide snapping (5 px threshold, six lines per rectangle) and grid snapping. Arrange: align / distribute deltas (Visio semantics: anchor = first selected). Layout: Re-Layout Page (hierarchy top-down/left-right with barycentre sweeps, radial, circular, grid; components packed in rows). LineJumps: hop positions where connectors cross, using a uniform grid to stay near-linear. Unit-tested by tst_orthorouter, tst_guidesnap, tst_arrange, tst_layout.

**Algorithm core**

```mermaid
classDiagram
  class Point
  class Rect
  class PortSide
  class RouteRequest
  class RouterConfig
  class LayoutOptions
  routeOrthogonal ..> RouteRequest
  routeOrthogonal ..> RouterConfig
  RouteRequest --> Rect : obstacles
  RouteRequest --> PortSide
  computeGuideSnap ..> Rect
  alignDeltas ..> Rect
  layoutGraph ..> LayoutOptions
  computeLineJumps ..> Point
```

## Part: Tests and tooling

tests/ holds 22 QtTest executables registered with ctest (offscreen platform on Windows). Pure tests link visio_core (orthorouter, guidesnap, arrange); the rest link visio_app. Some are end-to-end against a live backend and skip unless an environment variable is set: tst_undo_e2e (VISIO_E2E_URL; user A undoes and redoes every command type while user B verifies and finally makes a foreign edit that must block A's undo) and tst_perf (VISIO_PERF_URL; 3000-node diagram). tst_findperf builds 3000 devices and 3000 connections in-process; tst_remotedrag compares incremental repaint against a full render to catch stale lock-badge trails. tools/manual_shots.cpp generates the user-manual screenshots.

## Pattern: Server-authoritative replica with signal/slot observers

The server is the single source of truth. SyncClient converts each broadcast into a Qt signal; VisioScene, PageSet, RuleSet and StencilLibrary subscribe and update their mirrors; they in turn emit objectChanged / objectsChanged / changed() that panels (Find, Problems, page tabs, legend) observe, mostly through debounce timers. Applying an event is idempotent and version-gated, so duplicates and late echoes are harmless; own echoes during a drag only adopt the version (skipVisual) to avoid jitter. Library, rule and page edits are not applied locally at all: the reply snapshot replaces the model.

## Pattern: Two-phase network command (Command pattern)

GraphCommand extends QUndoCommand with plan(direction) (a declarative NetPlan) and recordVersions(); undo()/redo() only apply the delta locally. UndoCoordinator is the invoker that executes plans asynchronously and touches the QUndoStack only on success. Concrete commands: MoveNodeCommand, MoveNodesCommand, PropertyCommand, MultiPropertyCommand, CreateObjectsCommand, ReplaceObjectsCommand, DeleteObjectsCommand, PageCommand, DeletePageCommand. Moves and resizes are created after the drag protocol already committed the Do. The same idea is repeated for RuleHistory/RuleCommand and LibraryHistory/LibraryCommand, whose undo()/redo() are empty because the server snapshot drives the model.

## Pattern: Pessimistic object locking with heartbeat

Objects are locked before they change: lock-on-press for drags (movement starts only after LOCK_ACK), EditLock for dialogs and inline text editing (targets plus attached connectors or connector ends), and the coordinator locks a plan's ids. Every LOCK uses sorted unique ids (deadlock-prevention rule). Locks are refreshed every 10 s (server TTL 30 s). Locks held by another local operation are never shared (busy check), because one UNLOCK would release them under the other. Other users' locks render as dashed red border and a badge.

## Pattern: Version-checked writes (optimistic concurrency for undo)

Each object has a server version. Undo/redo UPDATEs carry expected_version (the version known after LOCK_ACK), and the server answers CONFLICT when it is stale. Before writing, the coordinator checks NetPlan::ownSince against VisioScene::lastForeignVersion: if another user wrote the object after this command's version, the step is refused. Deletes, which have no expected_version, rely on that client-side check. Pages use PageSet::seq/foreignChange because re-created pages restart at version 1.

## Pattern: Asynchronous request/response correlation

SyncClient assigns req_ids and keeps PendingLock/PendingOp maps plus per-id UPDATE FIFOs and a DELETE FIFO. Results are delivered exactly once via std::function callbacks guarded by QPointer contexts; timeouts and disconnects fail all pending operations. Nothing blocks the GUI thread, except EditLock::acquire and AuthClient::loginBlocking, which use a nested event loop (EditLock up to about 5 s).

## Pattern: Functional core, imperative shell (ports and adapters)

Algorithms live in visio_core without Qt and take plain structs (RouteRequest, LayoutNode, Rect); canvas/CoreAdapters.h converts between Qt and core types. Model functions such as validate(GraphView, rules), searchObject, decorate and runReport are also pure functions of snapshots. This is why routing can run on worker threads and why most tests need no server.

## Pattern: Intermediate representation for vector formats

VectorDrawing / VectorItem (path, rect, ellipse, text with stroke/fill/font and DXF layer) is a format-neutral model. Export: SceneCapture paints the real items into a recording QPaintDevice so exports match the screen minus decorations, then each writer serialises. Import: each reader produces VectorItems and recordsFromDrawing turns them into ordinary shapes. Adding a format means one reader and one writer (Strategy-like selection by file suffix in MainWindow::importFile/exportFile).

## Pattern map: who takes part in what

| Pattern | Main participants |
|---|---|
| Replica | SyncClient (source of signals), VisioScene, PageSet, RuleSet, StencilLibrary |
| Two-phase command | GraphCommand, NetPlan, UndoCoordinator, RuleHistory, LibraryHistory |
| Pessimistic lock | VisioScene drag protocol, EditLock, UndoCoordinator |
| Version check | UndoCoordinator, NetPlan::ownSince, VisioScene::lastForeignVersion, PageSet::seq |
| Async correlation | SyncClient (PendingLock/PendingOp maps, FIFOs) |
| Functional core | visio_core, CoreAdapters, validate, searchObject, runReport |
| Intermediate model | VectorDrawing, SceneCapture, Svg/Emf/Dxf formats |

## Detail: SyncClient

QObject owning a QWebSocket. API: open/close, lock, create, createBatch, update(id, props, expectedVersion), updateBatch, remove, unlock, library/rule/page ops, pendingUpdateCount, sortedUnique. Signals: connected, disconnected, authenticationRequired, initGraph, objectsLocked/Unlocked, objectUpdated, objectCreated, objectsCreated, objectsDeleted, conflictReceived, libraryReceived, rulesReceived, pagesReceived, serverError. onTextMessage dispatches on 'event'. handleUpdated pops the own oldest FIFO entry before emitting so listeners see an accurate pending count. Reconnect backoff doubles to 15 s; refused sessions stop auto-reconnect.

Code: [src/net/SyncClient.h:36-193](vscode://file/D:/proj/NetTeamSessionMgr/frontend/src/net/SyncClient.h:36)

## Detail: SyncClient::onTextMessage

Parses JSON, ignores malformed messages, routes INIT_GRAPH (emits pagesReceived first so objects land on their page), LOCK_ACK, OBJECT_*, UPDATE_BATCH_ACK, CONFLICT, LIBRARY/PAGES/RULES (resolve req_id after the model is updated) and ERROR.

Code: [src/net/SyncClient.cpp:496-566](vscode://file/D:/proj/NetTeamSessionMgr/frontend/src/net/SyncClient.cpp:496)

## Detail: VisioScene

QGraphicsScene subclass and the client's live graph. State: m_nodes, m_edges, m_edgesByNode, m_foreignVersion, drag locks + heartbeat timer, dirty/occupied route areas, 512 px obstacle grid, deferred reroute set, current page, layers, data graphics, problem markers, search hits, group selection. Public slots apply server events; ensureObject(s) / removeObjectsLocal / applyPropertiesLocal are the idempotent local application used by both events and undo commands. Emits moveCommitted / movesCommitted / propertiesCommitted after the drag protocol, connectionRequested, reattachRequested, waypointsRequested, copyDragRequested, linkActivated, objectChanged, objectsChanged, graphReset. It avoids QGraphicsScene::changed because connecting to it switches Qt to a repaint path that left lock-badge trails (comment in header).

Code: [src/canvas/VisioScene.h:36-374](vscode://file/D:/proj/NetTeamSessionMgr/frontend/src/canvas/VisioScene.h:36)

## Detail: VisioScene::loadSnapshot

Clears the graph, indexes edges, creates containers, then nodes, then reparents pending children, then edges, with m_bulkLoading so routing happens once at the end (rebuildIndexAndRoutes). The load is one batch (m_batchApply): objectsChanged, and with it the link-index rebuild, validation and Find scheduling, fires once at the end instead of once per object. Per-object signals made opening a 14,000-object diagram quadratic (about 45 s, long enough for a keepalive timeout and a second full load); it now opens in about 3 s. Every version is treated as foreign because its origin is unknown.

Code: [src/canvas/VisioScene.cpp:497-540](vscode://file/D:/proj/NetTeamSessionMgr/frontend/src/canvas/VisioScene.cpp:497)

## Detail: VisioScene::onObjectUpdated

Ignores unknown ids and version <= known. Records foreign versions. Own echoes while UPDATEs are pending or the item is dragging only adopt version and confirmed properties (skipVisual). Defers reroutes for bursts.

Code: [src/canvas/VisioScene.cpp:870-903](vscode://file/D:/proj/NetTeamSessionMgr/frontend/src/canvas/VisioScene.cpp:870)

## Detail: VisioScene drag protocol (requestDragLock / commitNodeDrag)

requestDragLock sends one sorted LOCK for leader + followers; on LOCK_ACK marks local locks and starts the heartbeat, or unlocks if the mouse was already released. commitNodeDrag sends final UPDATEs (one per moved shape, not UPDATE_BATCH), collects confirmations into one movesCommitted (one undo step), reverts rejected shapes to confirmed properties, and sends UNLOCK right away, relying on in-order processing per socket.

Code: [src/canvas/VisioScene.cpp:1004-1172](vscode://file/D:/proj/NetTeamSessionMgr/frontend/src/canvas/VisioScene.cpp:1004)

## Detail: VisioScene::rerouteDirty

rerouteDirty selects connectors whose routeWindow meets a dirty area or whose current route crosses an occupied area (grown by router clearance). rerouteEdges prepares requests on the GUI thread (straight, curved and manual-waypoint styles need no search) and runs A* on min(hardware threads, n/8) std::thread workers with an atomic work index, then applies routes on the GUI thread.

Code: [src/canvas/VisioScene.cpp:1380-1640](vscode://file/D:/proj/NetTeamSessionMgr/frontend/src/canvas/VisioScene.cpp:1380)

## Detail: VisioNodeItem

QGraphicsItem for NODE and CONTAINER. pos() equals properties x,y (container-relative when parented; containers own children through Qt parenting). Holds properties, confirmedProperties (revert target), version, lock state and a LockBadgeItem child. Mouse handling: press requests a drag lock (movement allowed only after acceptDragLock), move snaps to grid and smart guides and sends live UPDATEs every 50 ms (followers live only up to 20), release commits; resize handles, port-drag connections and Ctrl+drag copy. Paints device glyphs shared with the stencil palette.

Code: [src/canvas/VisioNodeItem.h:35-153](vscode://file/D:/proj/NetTeamSessionMgr/frontend/src/canvas/VisioNodeItem.h:35)

## Detail: UndoCoordinator

Serialises all QUndoStack mutations behind server round trips; one Active job, a deque of queued Jobs, a generation counter. start(): picks the command, refuses undo/redo during an active interaction, gets the plan, refuses ids locked by another local operation, locks plan ids + adopted ids. afterLock(): ownSince check. runNext(): page ops, CREATE_BATCH or windowed CREATEs, UPDATE_BATCH (when ids are unique) or windowed UPDATEs, DELETE, page ops. succeed(): recordVersions, push/undo/redo, unlock. fail(): unlock, status message.

Code: [src/undo/UndoCoordinator.h:34-109](vscode://file/D:/proj/NetTeamSessionMgr/frontend/src/undo/UndoCoordinator.h:34)

## Detail: NetPlan

blockedReason, lockIds, ownSince (id, version produced), creates, updates (expectedVersion -1 = current known), deletes, pageOpsBefore/After.

Code: [src/undo/GraphCommands.h:24-53](vscode://file/D:/proj/NetTeamSessionMgr/frontend/src/undo/GraphCommands.h:24)

## Detail: GraphCommand

Abstract QUndoCommand with plan() and recordVersions(); keeps a QPointer to the scene.

Code: [src/undo/GraphCommands.h:55-64](vscode://file/D:/proj/NetTeamSessionMgr/frontend/src/undo/GraphCommands.h:55)

## Detail: EditLock

lockSetFor(targets): shapes plus attached connectors, connectors plus both end shapes, sorted. acquire() blocks in a nested event loop up to about 5 s; heartbeat every 10 s; takeIds() hands locks to UndoCoordinator::submit; destructor releases. The nested event loop is a reentrancy risk worth knowing.

Code: [src/undo/EditLock.h:29-58](vscode://file/D:/proj/NetTeamSessionMgr/frontend/src/undo/EditLock.h:29)

## Detail: routeOrthogonal

Builds a grid over the request bounds plus endpoints and a 3-cell margin (fallback to a local 10-cell window if over maxCells), blocks grid points strictly inside obstacles inflated by margin + g/2, forces port stubs, runs A* with Manhattan heuristic and a turn penalty over (cell, direction) states, then simplifies collinear points. Uses a thread_local Workspace with generation stamps. Returns usedAStar=false when the Z/L fallback is used.

Code: [src/core/OrthoRouter.cpp:175-344](vscode://file/D:/proj/NetTeamSessionMgr/frontend/src/core/OrthoRouter.cpp:175)

## Detail: ObjectRecord

Wire record of one graph_objects row: id, objectType (NODE|CONTAINER|EDGE), parentId, properties JSON, version, lockedBy, and EdgeEndpoints (source/target node ids and ports, default EAST/WEST). objectRecordFromJson / edgeEndpointsFromJson parse the protocol and tolerate 'id' for 'edge_id'. Geometry, style, page, layers, groups, data and link_target all live in the properties JSON.

Code: [src/model/GraphTypes.h:19-46](vscode://file/D:/proj/NetTeamSessionMgr/frontend/src/model/GraphTypes.h:19)

## Detail: validate

graphViewOf snapshots the scene into a GraphView (nodes with Shape Data, edges with Connector Data). validate evaluates each enabled rule with hash maps per rule, linear in diagram size (the header says it re-runs in milliseconds on 6000+ objects). Also builds per-property problems and rich-text tooltips.

Code: [src/model/Validator.cpp:384-393](vscode://file/D:/proj/NetTeamSessionMgr/frontend/src/model/Validator.cpp:384)

## Detail: MainWindow

Composition root and command controller (about 3400 lines in total). Creates SyncClient, VisioScene, CanvasView, QUndoStack, UndoCoordinator, libraries, PageSet, RuleSet, RuleHistory, AuthClient; wires their signals; builds the ribbon actions; implements commands. Notable members: m_validateTimer (400 ms debounce), m_pageViews (per-page zoom/centre), m_inlineLock (EditLock during inline edits). Its size makes it the main maintainability hotspot.

Code: [src/ui/MainWindow.h:41-265](vscode://file/D:/proj/NetTeamSessionMgr/frontend/src/ui/MainWindow.h:41)

## Workflow: Log in and load the shared diagram

main -> MainWindow::showLoginDialog -> LoginDialog uses AuthClient login/signUp -> token -> MainWindow::connectTo resets the coordinator and calls SyncClient::open(<base>/ws/<user>, Bearer token). Server sends INIT_GRAPH (pages first) -> PageSet::setFromJson and VisioScene::loadSnapshot -> graphReset resets undo and schedules validation; the first snapshot after login is zoomed to fit. Libraries and rules are requested on connect. Close codes 4401/4409/4000 bring the login dialog back.

**Log in and load the diagram**

```mermaid
sequenceDiagram
  actor U as User
  participant M as MainWindow
  participant L as LoginDialog
  participant Au as AuthClient
  participant C as SyncClient
  participant S as VisioScene
  participant Srv as Server
  U->>M: start visio_designer
  M->>L: showLoginDialog
  L->>Au: login(user, password)
  Au->>Srv: POST /auth/login
  Srv-->>Au: token
  M->>C: open(ws://host/ws/user, Bearer token)
  Srv-->>C: INIT_GRAPH(pages, objects, edges)
  C-->>M: pagesReceived -> PageSet
  C-->>S: initGraph -> loadSnapshot
  S-->>M: graphReset (reset undo, validate, fit view)
  C->>Srv: request library, rules
```

## Workflow: Drag shapes (live, locked, throttled)

Press on a VisioNodeItem -> VisioScene::requestDragLock(leader + followers, one sorted LOCK) -> LOCK_ACK -> acceptDragLock enables movement (otherwise the shape does not move and a 'locked by' message shows). Moves snap to grid and smart guides; live UPDATEs without expected_version every 50 ms (followers live only up to 20). Other clients see OBJECT_LOCKED then OBJECT_UPDATED stream. Release -> commitNodeDrag sends final UPDATEs, then UNLOCK; confirmations become moveCommitted/movesCommitted -> MainWindow submits a Move(s)NodeCommand to the UndoCoordinator (Do already done). Heartbeat re-LOCKs every 10 s during long drags.

**Dragging a shape**

```mermaid
sequenceDiagram
  actor A as User A
  participant N as VisioNodeItem
  participant S as VisioScene
  participant C as SyncClient
  participant Srv as Server
  participant B as Other clients
  A->>N: mouse press
  N->>S: requestDragLock(leader + followers)
  S->>C: LOCK(sorted ids)
  C->>Srv: LOCK
  Srv-->>B: OBJECT_LOCKED
  Srv-->>C: LOCK_ACK(ids)
  C-->>S: callback(success)
  S->>N: acceptDragLock(ids)
  loop every >= 50 ms while moving
    N->>S: sendLiveGeometry
    S->>C: UPDATE (no expected_version)
    Srv-->>B: OBJECT_UPDATED
  end
  A->>N: mouse release
  N->>S: commitNodeDrag
  S->>C: final UPDATE(s) then UNLOCK
  Srv-->>C: OBJECT_UPDATED (echo)
  C-->>S: callback(version)
  S-->>S: emit movesCommitted
  Note over S: MainWindow submits MoveNodesCommand (Do already done)
```

## Workflow: Undo / redo a step safely

Ctrl+Z -> UndoCoordinator::requestUndo -> queue -> start: cmd->plan(Undo) -> LOCK -> ownSince check against lastForeignVersion -> UPDATE(s) with expected_version (or CREATE/DELETE) -> on success m_stack->undo() applies locally and UNLOCK; on CONFLICT or a foreign version the step is refused with a status message and the stack is unchanged. Verified end to end by tst_undo_e2e.

**Undo of a step**

```mermaid
sequenceDiagram
  actor U as User
  participant UC as UndoCoordinator
  participant Cmd as GraphCommand
  participant S as VisioScene
  participant C as SyncClient
  participant Srv as Server
  U->>UC: requestUndo (Ctrl+Z)
  UC->>Cmd: plan(Undo)
  Cmd-->>UC: NetPlan
  UC->>C: LOCK(plan.lockIds sorted)
  C->>Srv: LOCK
  Srv-->>C: LOCK_ACK
  UC->>S: lastForeignVersion(id) vs ownSince
  alt changed by another user
    UC->>C: UNLOCK
    UC-->>U: "aborted: changed by another user"
  else safe
    UC->>C: UPDATE(expected_version) / CREATE / DELETE
    alt CONFLICT
      Srv-->>C: CONFLICT
      UC->>C: UNLOCK
      UC-->>U: status message, stack unchanged
    else accepted
      Srv-->>C: OBJECT_UPDATED
      UC->>Cmd: recordVersions
      UC->>UC: QUndoStack::undo() (local apply)
      UC->>C: UNLOCK
    end
  end
```

## Workflow: Add a device from the Shapes pane

StencilTree drag (application/x-visio-stencil) -> CanvasView::stencilDropped -> MainWindow::onStencilDropped builds an ObjectRecord -> UndoCoordinator::submit(CreateObjectsCommand) -> CREATE -> OBJECT_CREATED to everyone (scene ensureObject) -> push on the stack.

**Adding a device from the Shapes pane**

```mermaid
sequenceDiagram
  actor U as User
  participant P as StencilPalette
  participant V as CanvasView
  participant M as MainWindow
  participant UC as UndoCoordinator
  participant C as SyncClient
  participant S as VisioScene
  U->>P: drag stencil item
  P->>V: drop (application/x-visio-stencil)
  V->>M: stencilDropped(item, pos)
  M->>M: build ObjectRecord (uuid, snapped, container parent, default data)
  M->>UC: submit(CreateObjectsCommand)
  UC->>C: CREATE
  C-->>S: objectCreated -> ensureObject
  C-->>UC: callback(version)
  UC->>UC: push command on QUndoStack
```

## Workflow: Edit Shape Data or format in a dialog

MainWindow::beginEdit -> EditLock::acquire(targets + immediate connections) -> dialog open with 10 s heartbeats -> on OK the command is submitted with adoptedLocks = takeIds() so there is no unlock gap; on cancel the EditLock destructor unlocks.

**Editing in a dialog with lock handover**

```mermaid
sequenceDiagram
  participant MW as MainWindow
  participant EL as EditLock
  participant C as SyncClient
  participant UC as UndoCoordinator
  MW->>EL: acquire(targets + connections)
  EL->>C: LOCK(sorted ids)
  C-->>EL: LOCK_ACK
  loop every 10 s while dialog open
    EL->>C: heartbeat LOCK
  end
  MW->>EL: takeIds()
  MW->>UC: submit(command, adoptedLocks)
  UC->>C: UPDATE (no unlock gap)
```

## Workflow: Import a file

File > Import -> MainWindow::importFile -> reader by suffix (Visio, CSV, or SVG/EMF/DXF via VectorDrawing + recordsFromDrawing) -> offset to the right of existing content -> CreateObjectsCommand -> UndoCoordinator sends CREATE_BATCH chunks -> OBJECTS_CREATED applied in one pass (ensureObjects routes connectors once).

**Importing a file**

```mermaid
flowchart TD
  start[File > Import] --> suffix{suffix}
  suffix -->|vssx stencil| pal[Shapes library import]
  suffix -->|vsdx, vstx| visio[readVisioDrawing]
  suffix -->|csv| csv[readCsv]
  suffix -->|svg, emf, dxf| vec[read into VectorDrawing] --> rfd[recordsFromDrawing]
  suffix -->|dwg, vsd| msg[explain how to convert]
  visio --> cap{"at most 20000 objects?"}
  csv --> cap
  rfd --> cap
  cap -->|no| warn[warning]
  cap -->|yes| place[offset right of existing content, grid aligned]
  place --> cmd[CreateObjectsCommand]
  cmd --> batch[CREATE_BATCH chunks]
  batch --> apply[OBJECTS_CREATED: ensureObjects, route once]
```

## Workflow: Continuous network validation

Scene objectChanged / objectsChanged / graphReset and RuleSet::changed restart a 400 ms single-shot timer -> runValidation -> validate() -> ProblemsPane and canvas badges. Rules are edited in RulesDialog and stored on the server (RULE_UPSERT) for the whole team.

**Continuous validation**

```mermaid
flowchart LR
  ev[objectChanged / objectsChanged / graphReset / rules changed] --> t[400 ms single-shot timer]
  t --> gv[graphViewOf scene]
  gv --> val[validate rules - linear]
  val --> pane[ProblemsPane]
  val --> marks[canvas badges and tooltips]
```

## Scenario: two users edit the same diagram

Anna and Ben are logged in. Anna presses on a router: her client sends one sorted LOCK, and only after LOCK_ACK does the shape move. Ben sees a dashed red border and a badge on that router and cannot drag it (a 'locked by' message appears). Anna releases; her client sends the final UPDATEs, then UNLOCK, and a single `MoveNodesCommand` lands on her undo stack. Ben then edits the same router's Shape Data. When Anna presses Ctrl+Z, the coordinator locks the shape, sees via `ownSince` versus `lastForeignVersion` that Ben wrote later, and refuses the undo with a status message; her stack is unchanged. This is verified by `tst_undo_e2e`.

## UX: dragging a shape

The user presses on a device. Movement starts only once the server grants the lock, so there is a very short pause on a contended shape and a status message if another user holds it. While moving, the shape snaps to the grid and smart guides, connectors reroute live, and other users see a stream of updates (throttled to 50 ms; followers are live for up to 20 shapes). Release produces one undo step.

## UX: adding a device from the Shapes pane

The user drags a stencil entry onto the canvas. `CanvasView` emits a drop, `MainWindow::onStencilDropped` builds a record and submits a `CreateObjectsCommand`. The device appears for everyone when the server broadcasts OBJECT_CREATED, and Ctrl+Z removes it through the same two-phase path.

## UX: Problems pane and canvas badges

Any change restarts a 400 ms timer; after it fires, `validate()` evaluates the team-wide rules and updates the Problems pane and the markers on the canvas. Rules are edited in the Rules dialog and shared with the whole team.

## UX: importing a Visio or CSV file

File > Import reads the file, places the content to the right of the existing diagram (capped at 20,000 objects) and creates it as one undoable step. Other users see it arrive in chunks, with connectors routed once per batch.

## UX: editing Shape Data in a dialog

Opening a dialog locks the shape and its connections (waiting up to about 5 s in a nested event loop). OK hands the locks directly to the undo coordinator; Cancel releases them.

## Performance: incremental, parallel routing

Only connectors whose route window meets a dirty area, or whose route crosses an area that a shape moved into, are rerouted. A 512 px obstacle grid replaces `QGraphicsScene::items()` lookups, bursts are debounced (60 ms), and large batches run on `min(cores, n/8)` worker threads with a `thread_local` A* workspace (generation stamps avoid clearing). The router has a 250,000-cell guard with local-window and Z/L fallbacks. Validation is linear and re-runs in milliseconds on 6000+ objects; line jumps use a uniform grid to stay near-linear. Drag traffic is throttled to 50 ms, lock heartbeats are 10 s against a 30 s TTL, and undo writes are pipelined in windows of 200. `tst_perf` (3000 nodes) and `tst_findperf` exercise these paths; `tst_perf::mainWindowStartup` times a real window from connect until it responds again (about 3 s for 6,800 shapes and 7,300 connectors).

**Incremental, parallel connector routing**

```mermaid
flowchart TD
  move[shape moved / added / removed] --> note["noteNodeArea: update 512px obstacle grid"]
  note --> areas["record dirty area (left) and occupied area (arrived)"]
  areas --> timer[60 ms debounce]
  timer --> pick{for each connector}
  pick -->|route window meets dirty area| due[due]
  pick -->|current route crosses occupied area| due
  pick -->|otherwise| skip[keep route]
  due --> prep["prepareRoute on GUI thread: straight / curved / waypoints need no search"]
  prep --> pool["A* on min(cores, n/8) std::thread workers, thread_local workspace"]
  pool --> apply[setRoute on GUI thread]
  apply --> jumps[scheduleLineJumps]
```

Code: [src/canvas/VisioScene.cpp:1380-1640](vscode://file/D:/proj/NetTeamSessionMgr/frontend/src/canvas/VisioScene.cpp:1380)

## Known issues and edge cases

- `MainWindow.cpp` (3134 lines) and `VisioScene.cpp` (2144 lines) concentrate many responsibilities and are the main maintainability hotspots.
- `EditLock::acquire` (up to about 5 s) and `AuthClient::loginBlocking` use a nested event loop, which is a reentrancy risk.
- Multi-object LOCKs must always use sorted unique ids to avoid deadlocks.
- Locks held by one local operation are never shared with another, because one UNLOCK would release both.
- Deletes have no `expected_version`, so they depend on the client-side `ownSince` check.
- Re-created pages restart at version 1, so pages use `PageSet::seq` instead of versions.
- Connecting to `QGraphicsScene::changed` caused lock-badge trails; it is deliberately avoided.
- Bulk loads must run inside `m_batchApply`: a listener of `objectsChanged` that scans the scene (such as the link index) becomes O(n^2) when the signal fires once per object.
- Undo has no global rollback: on CONFLICT, ERROR or timeout the step is unlocked and the stack is left untouched.

Code: [src/ui/MainWindow.h:41-265](vscode://file/D:/proj/NetTeamSessionMgr/frontend/src/ui/MainWindow.h:41)

## Summary

The server owns the truth. A replica canvas mirrors it idempotently and by version. Edits go through pessimistic locks and, for undo, version-checked two-phase commands. A Qt-free core provides the geometry that makes the canvas fast and testable. The model, I/O and UI layers wrap this in a Visio-like editor, so many users can edit one diagram safely and see each other's changes live.
