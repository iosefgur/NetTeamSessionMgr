# Network Designer client: a design tour

_Level: tour · Analysis 2 of `D:/proj/NetTeamSessionMgr/frontend` · Generated 2026-11-22T13:01:08+00:00_

## The goal: one live network diagram for the whole team

**Network Designer** (`visio_designer`) is the Qt 6 / C++17 desktop client of
NetTeamSessionMgr: a Visio-like editor in which a whole team draws and maintains
**one shared network diagram at the same time**.

The problem it solves is collaborative editing without losing work:

- Everyone sees every change immediately.
- A shape someone is editing is reserved for them, and the others see who holds it.
- Each person's Undo only undoes their own steps, and it never overwrites a newer
  change made by a colleague.
- Devices and cables carry real network data (vendor, IP, ports, speeds, VLANs)
  that team-wide rules check continuously.
- Drawings can be exchanged with Visio, spreadsheets (CSV) and vector/CAD tools
  (SVG, EMF, DXF).

The design answer is a **thin, reactive client**. The diagram lives on a FastAPI +
PostgreSQL server; the client keeps no local document (there is no Save). It
renders the graph, turns user gestures into messages of a JSON-over-WebSocket
protocol and applies the server's broadcasts. Conflicts between users are handled
with **pessimistic object locks** plus **per-object versions** checked by the server.

## Overview: seven layers around a server-authoritative replica

The client (about 27,400 lines in `src/`) is split into seven layers plus tests.
Dependencies point downwards: the UI drives the canvas and the undo layer; both
talk to the server only through the network layer; the canvas uses the Qt-free
algorithm core for geometry.

| Layer | Role in the solution |
|---|---|
| **Application UI** | `MainWindow` builds and wires every service and turns ribbon actions, menus and dialogs into commands. |
| **Canvas** | `VisioScene` mirrors the server graph, owns the shape and connector items and runs drag and connect interactions. |
| **Collaborative undo** | Every undoable action is a command that is executed against the server first and applied locally only after it was accepted. |
| **Network clients** | `SyncClient` (WebSocket protocol) and `AuthClient` (HTTP login) are the only gateway to the server. |
| **Domain model** | Object records, pages and layers, validation rules, Shapes libraries, clipboard, data graphics, reports. |
| **Import / export** | Visio and CSV map directly to records; SVG, EMF and DXF share one intermediate vector model. |
| **Algorithm core** | Pure C++ routing, snapping, arranging, layout and line jumps, with no Qt dependency. |

The build mirrors this split: `visio_core` (Qt-free static library), `visio_app`
(everything except `main()`, so GUI tests can link it) and the `visio_designer`
executable.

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

## Canvas: the live replica of the server graph

`VisioScene` (a `QGraphicsScene`) is the hub of the client. It sits between user
gestures, the network and the undo layer:

- **Mirror.** It builds the whole scene from the server's initial snapshot and then
  applies each remote or echoed event. Applying an event is idempotent and
  version-gated: an update whose version is not newer than the known one is
  ignored, so duplicates and late echoes are harmless.
- **Items.** `VisioNodeItem` is a device or container (ports, resize handles,
  snapping, lock-on-press); `VisioEdgeItem` is a connector (orthogonal, straight
  or curved, waypoints, arrows, label, line jumps). Items paint themselves and
  handle the mouse, but every change that must persist goes through the scene to
  `SyncClient` or to the `UndoCoordinator`.
- **Collaboration state.** It tracks which objects are locked and by whom, and
  the last version written by *another* user for every object. The undo layer
  uses that to decide whether an undo is still safe.
- **Routing.** It decides which connectors need rerouting after a change and calls
  the core router, incrementally and in parallel (see *Performance*).
- **Bridge to the core.** `CoreAdapters.h` converts between Qt geometry and the
  core's plain structs.

The class is large (`VisioScene.cpp` is 2144 lines) and carries many
responsibilities.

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

## Collaborative undo: commands that ask the server first

Qt's `QUndoCommand::undo()/redo()` are synchronous, but in this application every
change must first be accepted by the server. The undo layer resolves that mismatch
by splitting each command in two:

1. **`plan(direction)`** returns a declarative `NetPlan`: which ids to lock, which
   objects to create, update (with expected versions) or delete, page operations,
   and the preconditions (`ownSince`) that must still hold. A plan can also carry
   a `blockedReason`.
2. **`undo()` / `redo()`** only apply the change to the local scene, and are called
   only after the server confirmed the plan.

`UndoCoordinator` is the invoker. It runs one job at a time (later requests
queue), executes the plan against `SyncClient`, and touches the `QUndoStack` only
on success. On a conflict, error or timeout it unlocks, shows a status message and
leaves the stack unchanged.

Concrete commands: `MoveNodesCommand` (drags), `PropertyCommand` (property edits),
`CreateObjectsCommand` (stencil drops, new connectors, pastes, imports),
`ReplaceObjectsCommand` (connector re-attachment), `DeleteObjectsCommand` and
`PageCommand` (page operations).

`EditLock` complements the coordinator: it holds locks for the whole duration of
a dialog or inline text edit and then hands them over to the command, so there is
no gap in which another user could step in.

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

## Network clients: the single gateway to the server

- **`AuthClient`** obtains a session token over HTTP (login, sign up, logout). The
  password is never stored.
- **`SyncClient`** keeps the WebSocket open and is fully asynchronous on the GUI
  thread. It sends requests with callbacks (lock, create, create batch, update with
  an expected version, update batch, delete, unlock, plus library, rule and page
  operations) and turns server events into Qt signals that the scene and the model
  mirrors subscribe to. A single dispatcher, `onTextMessage`, handles every
  incoming server message.

Every callback is delivered exactly once: success, failure, conflict, timeout or
disconnect. After a network failure the client reconnects by itself with
exponential backoff, unless the server refused the session, in which case the
login dialog comes back.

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

## Domain model: the shared vocabulary

Plain data and rules that the rest of the client works with. Most of these are
mirrors of server state that emit `changed()` when a new snapshot arrives.

- **`ObjectRecord`**: one diagram object as it travels over the wire. It is the unit
  of data exchanged between `SyncClient`, `VisioScene`, the undo commands and the
  importers.
- **`PageSet`**: pages and layers shared by the team (visibility, lock, print and
  colour settings). The Layers dialog previews layer changes on the user's own
  screen while it is open: OK shares them as one undo step, Cancel restores them.
- **`RuleSet`** and **`validate()`**: team-wide network rules (unconnected,
  required, pattern, port capacity, unique, ...) and their pure, local evaluation,
  which feeds the Problems pane and the canvas badges.
- **`StencilLibrary`** and **`LibraryHistory`**: personal and shared Shapes
  libraries, with an undo history separate from the drawing's.
- **`DataGraphics`**, **`Clipboard`**, **`runReport()`**, **`searchObject()`**:
  data-driven decorations and legend, copy/paste and grouping, shape reports, and
  the Find pane's matching.

Rule and library edits use the same two-phase idea as the drawing's undo, but
their local apply is empty: the server's reply snapshot replaces the model.

## Algorithm core: pure geometry without Qt

The static library `visio_core` is plain C++17 with no Qt dependency, so it can be
unit-tested in isolation and called from worker threads.

- **`routeOrthogonal`**: A* search for right-angled connector paths around shapes;
  safe to call from several threads.
- **`computeGuideSnap`**: smart-guide and grid snapping while dragging.
- **`alignDeltas`**: the ribbon's align and distribute commands.
- **`layoutGraph`**: automatic layout of a page or selection (hierarchical, radial,
  circular, grid).
- **`computeLineJumps`**: Visio-style hops where connectors cross.

All of them work on the shared plain structs in `Geometry.h` (`Point`, `Rect`,
`PortSide`) and on request structs such as `RouteRequest`.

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

## Import and export: two pipelines

Converters between the shared diagram and files.

- **Structured formats** map directly to `ObjectRecord`s: `VisioFormat` reads and
  writes Visio Open XML packages (through `ZipReader`), `CsvFormat` exchanges a
  table with spreadsheets. `ImportCommon` holds the helpers both share.
- **Vector formats** (SVG, EMF, DXF) share one intermediate model,
  `VectorDrawing`. For export, `captureScene` paints the canvas into a
  `VectorDrawing` and each writer serialises it; for import, each reader produces a
  `VectorDrawing` that is turned into ordinary shapes.

An import is never written into the scene directly: it becomes **one undoable
creation step** on the shared diagram, executed through the `UndoCoordinator`.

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

## Application UI: the composition root

`main()` creates `MainWindow` and shows the login dialog. `MainWindow` is both the
**composition root** and the **command controller**:

- It creates and owns every service (`SyncClient`, `AuthClient`, `VisioScene`,
  `CanvasView`, `UndoCoordinator`, `PageSet`, `RuleSet`, the Shapes libraries) and
  connects their signals.
- It turns ribbon actions, menus and dialogs into undo commands, and calls the core
  and model functions for layout, alignment, validation and reports.

Around it: `CanvasView` (the view onto the scene, which also receives stencil
drops), `Ribbon` (Visio-style tabbed toolbar), `StencilPalette` (Shapes pane),
`ProblemsPane`, `FindPane`, `LoginDialog`, `HelpWindow` (built-in searchable
manual) and `InlineTextEditor`.

`MainWindow.cpp` is 3134 lines and is the main maintainability hotspot of the
client.

**What MainWindow composes and drives**

```mermaid
classDiagram
  class MainWindow
  MainWindow *-- SyncClient
  MainWindow *-- AuthClient
  MainWindow *-- VisioScene
  MainWindow *-- CanvasView
  MainWindow *-- UndoCoordinator
  MainWindow *-- PageSet
  MainWindow *-- RuleSet
  MainWindow *-- StencilLibrary
  MainWindow *-- Ribbon
  MainWindow *-- StencilPalette
  MainWindow *-- ProblemsPane
  MainWindow *-- FindPane
  MainWindow ..> EditLock : dialogs
  MainWindow ..> GraphCommand : creates commands
  CanvasView ..> VisioScene : shows
  CanvasView ..> MainWindow : stencilDropped
```

Code: [src/ui/MainWindow.h:41-265](vscode://file/D:/proj/NetTeamSessionMgr/frontend/src/ui/MainWindow.h:41)

## Tests

22 QtTest executables registered with ctest. Pure tests link `visio_core`
(router, guide snapping, arrange); the others link `visio_app`. Two tests run
against a live backend when an environment variable is set: an end-to-end undo
test in which user A undoes and redoes every command type while user B verifies
and finally makes a foreign edit that must block A's undo, and a 3000-node
performance test. A screenshot generator produces the user manual's images.

## Pattern: server-authoritative replica (Observer via Qt signals)

The server is the single source of truth; local state is never the authority.

1. The server broadcasts a change.
2. `SyncClient` converts it into a Qt signal.
3. The mirrors (`VisioScene`, `PageSet`, `RuleSet`, `StencilLibrary`) update
   themselves.
4. They emit their own change signals, which the panels (Find, Problems, page
   tabs, legend) observe, mostly through debounce timers.

Because applying an event is idempotent and version-gated, the client can apply
its own echoes and other users' changes through the same path.

**Server push to the screen**

```mermaid
flowchart LR
  Srv[(Server)] -->|broadcast| C[SyncClient]
  C -->|signals| S[VisioScene]
  C -->|pagesReceived| P[PageSet]
  C -->|rulesReceived| R[RuleSet]
  C -->|libraryReceived| L[StencilLibrary]
  S -->|objectChanged| UI[MainWindow and panes]
  P -->|changed| UI
  R -->|changed| UI
  L -->|changed| UI
```

## Pattern: two-phase command

The Command pattern adapted to an asynchronous, multi-user backend. Each command
first describes what it needs from the server (`NetPlan`) and changes the screen
only after the server accepted it. `UndoCoordinator` is the invoker; `GraphCommand`
and its subclasses are the commands. The same idea is reused for rule edits and
Shapes library edits, which have their own histories.

Moves and resizes are a special case: the drag protocol has already written the
change, so the move command is recorded with its *Do* already done and only its
undo and redo go through the coordinator.

## Patterns: pessimistic locks plus version checks

Two mechanisms work together so that nobody silently overwrites someone else:

- **Pessimistic locks.** An object is locked before it changes: on mouse press for
  drags (the shape moves only after the server granted the lock), for the whole
  life of a dialog or inline edit (`EditLock`), and for every id in an undo plan.
  Multi-object locks always use sorted ids to prevent deadlocks, and locks are
  refreshed periodically while in use. Other users' locks are drawn as a dashed red
  outline with a badge naming the holder.
- **Version checks.** Every object carries a server version. Undo and redo updates
  send the expected version, and the server answers with a conflict if it is
  stale. Before writing, the coordinator also compares the command's own version
  with the last version another user wrote; if a colleague changed the object since,
  the step is refused. Deletes, which carry no expected version, rely on that
  client-side check.

## Pattern: asynchronous request correlation

Promise-like callbacks on top of one WebSocket. `SyncClient` gives each request a
correlation id, keeps pending locks and operations in maps, and uses FIFOs for
operations that the server acknowledges with an echo rather than an id. Timeouts
and disconnects fail every pending operation, so each caller hears back exactly
once. Nothing blocks the GUI thread, with two exceptions noted under *Known
risks*.

## Patterns: functional core and intermediate model

- **Functional core.** Pure, testable computation is separated from Qt and I/O
  and connected through small adapter functions (`CoreAdapters.h`). Routing,
  layout, snapping, validation and search are pure functions of plain data. This is
  why routing can run on worker threads and why most tests need no server.
- **Intermediate model.** SVG, EMF and DXF all go through `VectorDrawing`. Adding
  a vector format means writing one reader and one writer; the format is chosen by
  file suffix.

## Workflow: logging in and loading the diagram

The user logs in through `LoginDialog`, which uses `AuthClient` to get a token over
HTTP. `MainWindow` then opens the WebSocket with that token. The server sends the
full snapshot: pages first (into `PageSet`), then objects and connectors
(`VisioScene::loadSnapshot`). The scene's reset resets the undo history, schedules
validation and fits the view. Shapes libraries and rules are requested once the
connection is open. The snapshot is applied as one batch, so listeners such as the
link index, validation and Find run once instead of once per object: a
14,000-object diagram opens in about 3 seconds.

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

## Workflow: dragging a shape

Dragging shows the lock protocol at work:

1. **Press**: the node asks the scene for one lock covering itself and the shapes
   that move with it. Only after the server's acknowledgement does the shape move;
   otherwise a "locked by" message appears.
2. **Move**: snapping and smart guides apply, and throttled live updates (at most
   every 50 ms) let the other users watch the shape glide.
3. **Release**: the final updates are sent, then the lock is released.
4. When the server confirms, the scene reports the committed move and `MainWindow`
   records a `MoveNodesCommand` so the move can be undone.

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

## Workflow: undo without overwriting a colleague

Ctrl+Z goes to `UndoCoordinator`, which asks the command for its plan, locks the
affected ids, checks that no other user wrote them since this step, sends the
writes with expected versions and only then applies the change locally and
releases the locks. If another user did change the objects, or the server reports
a conflict, the user gets a status message and the undo stack stays as it was:
the system refuses rather than overwrites. This behaviour is verified end to end
by the two-user undo test.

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

## Workflow: adding a device from the Shapes pane

The user drags a stencil from the Shapes pane onto the canvas. `CanvasView`
signals the drop, `MainWindow` builds an `ObjectRecord` (new id, snapped
position, container parent, default Shape Data) and submits a
`CreateObjectsCommand`. The server broadcasts the creation to everyone; the scene
adds the item, and the coordinator pushes the step on the undo stack.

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

## Workflow: editing in a dialog

Opening a Shape Data or formatting dialog acquires an `EditLock` on the targets
and their immediate connections, so nobody can change them while the dialog is
open. On OK, the lock is handed over to the undo command, so there is no moment
between closing the dialog and writing the change in which the objects are
unlocked. On Cancel, the lock is simply released.

**Edit dialog with a handed-over lock**

```mermaid
sequenceDiagram
  actor U as User
  participant M as MainWindow
  participant E as EditLock
  participant C as SyncClient
  participant UC as UndoCoordinator
  U->>M: open dialog on a shape
  M->>E: acquire(targets + connections)
  E->>C: LOCK(sorted ids)
  C-->>E: LOCK_ACK
  loop while the dialog is open
    E->>C: lock heartbeat
  end
  alt OK
    M->>UC: submit(command, takeIds())
    UC->>C: writes, then UNLOCK
  else Cancel
    E->>C: UNLOCK
  end
```

## Workflow: importing a file

`MainWindow::importFile` picks a reader by file suffix: Visio drawings, CSV, or
SVG/EMF/DXF through `VectorDrawing`. Stencil files go into the Shapes library
instead, and formats that cannot be read directly get an explanation of how to
convert them. The resulting records are capped at 20,000 objects, placed to the
right of the existing content and created as one `CreateObjectsCommand`, which
the coordinator sends in batches. The scene applies the whole batch in one pass
and routes the connectors once.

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

## Workflow: continuous validation

Any change to the scene, a full reset or a change of the team rules restarts a
short debounce timer. When it fires, `MainWindow::runValidation` takes a snapshot
of the graph, evaluates the rules with the pure `validate()` function and updates
the Problems pane and the badges on the canvas.

**Continuous validation**

```mermaid
flowchart LR
  ev[objectChanged / objectsChanged / graphReset / rules changed] --> t[400 ms single-shot timer]
  t --> gv[graphViewOf scene]
  gv --> val[validate rules - linear]
  val --> pane[ProblemsPane]
  val --> marks[canvas badges and tooltips]
```

## What the user sees and does

Concrete interactions, taken from the workflows above:

- **Starting up.** The user enters the server address and their name, logs in, and
  the whole team drawing appears, zoomed to fit.
- **Adding a router.** Drag it from the Shapes pane onto the page; it snaps into
  place and appears on every colleague's screen at once. Ctrl+Z removes it again.
- **Moving a device that a colleague is editing.** The device shows a dashed red
  outline and a "Locked: name" badge; pressing on it does not move it, and a
  "locked by" message explains why.
- **Watching a colleague work.** While they drag a switch, it glides across your
  screen in real time, and its connectors reroute around the other devices.
- **Undo after a colleague's change.** You moved a firewall, then a colleague
  renamed it. Your Ctrl+Z is refused with a message that it was changed by another
  user; their rename is kept.
- **Filling in device data.** While the Shape Data dialog is open, the device is
  locked for others; OK writes the data as one undoable step.
- **Problems as you work.** Team rules such as unconnected devices, duplicate
  values or overloaded ports are listed in the Problems pane and marked on the
  canvas a moment after each change.
- **Bringing in an old drawing.** File > Import a Visio, CSV, SVG, EMF or DXF file;
  it is added to the right of the current content as one step that can be undone.
- **Help.** F1 opens the built-in, searchable user manual.

## Performance: incremental, parallel routing and debounced work

- **Connector routing** is incremental. When shapes move, are added or removed,
  the scene records the area they left and the area they arrived in, using a
  512 px obstacle grid instead of scene-wide item queries. After a 60 ms debounce
  only the connectors whose route touches those areas are rerouted. Simple styles
  (straight, curved, manual waypoints) need no search; A* runs on several
  `std::thread` workers, each with its own reusable workspace, and the routes are
  applied back on the GUI thread, followed by line-jump computation.
- **Network traffic.** Drag updates are throttled to one every 50 ms; imports and
  bulk edits are sent in batches or pipelined.
- **UI work** that reacts to changes (validation, panels) is debounced; validation
  runs linearly over a snapshot.
- **Measured.** Performance tests build 3000 devices and 3000 connections
  in-process, and a live-server test uses a 3000-node diagram.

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

## Known risks

The analysis points out three places worth knowing before changing the code:

- **`MainWindow.cpp` (3134 lines)** concentrates service wiring and most user
  commands.
- **`VisioScene.cpp` (2144 lines)** combines the replica, interactions, routing
  and decorations.
- **`EditLock::acquire`** waits for the lock in a nested event loop (up to about
  5 s), which is a reentrancy risk; `AuthClient`'s blocking login does the same.

Code: [src/undo/EditLock.h:29-58](vscode://file/D:/proj/NetTeamSessionMgr/frontend/src/undo/EditLock.h:29)

## Summary: how the parts achieve the goal

The goal is a diagram that a whole team edits live without losing each other's
work. The client achieves it by never being the authority:

- the **network layer** is the one gateway to the server and answers every request
  exactly once;
- the **canvas** and the **model mirrors** replay the server's state, idempotently
  and version-gated;
- **locks** reserve what a user is editing, and **version checks** guarantee that
  undo never overwrites a colleague;
- the **two-phase undo layer** turns every edit into network work first and a local
  change second;
- the **Qt-free core** keeps geometry fast, parallel and testable;
- **import/export** feeds outside drawings into the same undoable creation path;
- and **MainWindow** wires it all together behind a familiar, Visio-style UI.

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
