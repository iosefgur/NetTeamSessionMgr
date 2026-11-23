# Network Designer: a shared network diagram editor for teams

_Level: presentation · Analysis 2 of `D:/proj/NetTeamSessionMgr/frontend` · Generated 2026-11-22T18:52:50+00:00_

## What Network Designer is for

Network Designer lets a whole team draw and maintain **one network diagram at the same time**, like Microsoft Visio but shared live.

- Everyone sees each change as it happens.
- A shape someone is editing is reserved for them, and colleagues can see who has it.
- Each person's Undo only undoes their own work and never wipes out a colleague's newer change.
- Devices and cables carry real network data (vendor, IP address, ports, speeds, VLANs) that team rules check automatically.
- Drawings can be exchanged with Visio, spreadsheets and CAD tools.

It serves network engineers and teams who today pass diagram files back and forth.

## The big picture

The application is a desktop program that talks to a shared team server. Inside, the work is split into seven areas: the screen you click, the page you draw on, the safe Undo, the connection to the server, the shared vocabulary of devices and rules, file exchange, and a geometry engine for tidy cable routing.

**Parts in plain terms**

```mermaid
flowchart TD
  you["You and your team"] --> screen["What you click: ribbon, panes, dialogs"]
  screen --> page["The drawing page"]
  screen --> undo["Safe team Undo"]
  screen --> files["File import and export"]
  screen --> vocab["Devices, rules, toolboxes"]
  undo --> page
  undo --> link["Connection to the server"]
  page --> link
  page --> geo["Geometry engine: cable routing, alignment"]
  page --> vocab
  files --> vocab
  link <--> server[("Team server and database")]
```

## The drawing page: a live mirror

The page you draw on shows the shared diagram exactly as the server has it. Cables route themselves around devices, and a red dashed outline with a 'Locked: name' badge shows who is editing what. The page never invents its own version of the truth; it follows the server.

## The connection to the team server

This part logs you in, keeps a live connection open, reconnects by itself after network hiccups, and passes every change between you and your colleagues. Many requests can be in flight without freezing the screen.

## Safe Undo and Redo for teams

Your Undo button, made safe for teamwork. It only undoes your own steps. If a colleague has changed the same thing since, it politely refuses with a message instead of erasing their change. While you fill in a dialog, the shape is reserved so nobody changes it underneath you.

## The shared vocabulary

What a device, a cable, a page or a layer is; which network rules the team agreed on; and which shapes are in each person's toolbox. The server keeps these the same for everyone.

## The geometry engine

The 'geometry brain': it finds tidy right-angle paths for cables around devices, snaps shapes into neat alignment, and can lay out a whole network automatically. It is plain math, independent of the screen, so it is easy to test and fast.

## Bringing files in and out

Import drawings from Visio, Excel or CSV, web graphics and CAD tools, and send the team's diagram back out to them.

## What you click

The Office-style ribbon, the Shapes pane, page tabs, Problems and Find panes, dialogs for data and formatting, and a built-in searchable manual (F1).

## Automatic checks

Automated tests keep the tool correct and fast, including tests where two simulated users edit at once and a 3000-device stress test.

## Pattern: One master drawing, many mirrors

Everyone looks at a copy of one master drawing kept on the server. When anything changes, the server tells every copy, and each screen updates itself.

## Pattern: Check out what you edit

Like checking out a library book: while you edit a device, it is reserved for you and colleagues can see who has it. A regular signal keeps the reservation alive while you work.

## Pattern: Ask the server first

Every action you take is written down as a small request that the server must approve first. Only after approval is it applied on your screen. This is what makes Undo safe when many people edit at once.

## Pattern: Change counters protect colleagues' work

Each object carries a change counter. If it moved on since your step, your Undo knows it would destroy someone else's work and stops.

## Pattern: Many questions, answers find their way back

The app sends many requests without freezing. Each answer carries a ticket number, so it finds its way back to the action that asked.

## Pattern: A calculator separate from the screen

The calculations are built like a calculator that does not care about the screen. That makes them easy to test and fast to run in parallel.

## Pattern: One common drawing language

All graphic file types are translated through one common drawing language, so supporting a new format is mostly a translation job.

## Logging in and loading the diagram

You enter the server address and your name and log in. The connection opens and the whole team drawing appears on your page.

**Login**

```mermaid
sequenceDiagram
  actor U as You
  participant App as Application
  participant Srv as Team server
  U->>App: server address and name
  App->>Srv: log in
  Srv-->>App: access granted
  App->>Srv: open live connection
  Srv-->>App: the full shared diagram
  App-->>U: drawing appears
```

## Dragging a shape

When you press on a device, it is reserved for you. While you drag, colleagues see it glide in real time (updates are sent at a measured pace, not on every pixel). When you let go, the move becomes one undoable step.

**Dragging a shape, simplified**

```mermaid
sequenceDiagram
  actor A as You
  participant App as Your app
  participant Srv as Server
  participant B as Colleagues
  A->>App: press on device
  App->>Srv: reserve it
  Srv-->>B: show it as locked
  Srv-->>App: reserved
  loop while moving
    App->>Srv: new position
    Srv-->>B: device glides
  end
  A->>App: release
  App->>Srv: final position, release reservation
  Note over App: recorded as one undoable step
```

## Undoing a step safely

Undo first checks with the server. If a colleague changed the same thing in the meantime, you get a message and nothing is lost.

**Safe Undo, simplified**

```mermaid
flowchart TD
  a["You press Ctrl+Z"] --> b["Reserve the affected shapes"]
  b --> c{"Did a colleague change them since your step?"}
  c -- yes --> d["Release and show a message, nothing changes"]
  c -- no --> e["Ask the server to apply the reverse change"]
  e --> f{"Server accepts?"}
  f -- no --> d
  f -- yes --> g["Update your screen and release"]
```

## Adding a device

Drag a router from the Shapes pane onto the page. It is created on the server first and then appears for everyone at once.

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

## Editing device data in a dialog

While you fill in a device's details, nobody else can change it underneath you. When you confirm, the change goes out as one step.

## Importing a file

Open an existing Visio, Excel or CAD drawing. It is added to the shared page as one step that you can undo.

**Import, simplified**

```mermaid
flowchart LR
  f["Visio, Excel/CSV, SVG, CAD file"] --> t["Translate to the app's own shapes"]
  t --> p["Preview and place on the page"]
  p --> s["Send to server as one step"]
  s --> all["Appears for the whole team"]
```

## Continuous network checking

The tool keeps checking the network (duplicate IP addresses, unconnected devices, overloaded ports) and lists problems as you work.

## Scenario: two engineers, one diagram

Ana and Ben open the same project. Ana drags a switch; Ben sees it outlined in red with 'Locked: Ana' and watches it move. Meanwhile Ben adds a router, which appears on Ana's screen immediately. If Ana later presses Undo on a step that touched something Ben has since edited, the app declines and says so. Nobody's work disappears.

## What you see and do

- **Drag a device:** it is reserved for you; others see a red dashed outline and a 'Locked: your name' badge.
- **Move a device next to a cable:** the cable re-routes itself in right angles around devices, and guide lines help you align.
- **Open a data dialog:** the device is reserved until you close it.
- **Press Ctrl+Z when a colleague changed the same shape:** a status message explains why the undo was refused.
- **Look at the Problems pane:** duplicate IPs and overloaded ports are listed as they appear.
- **Tick a layer's Visible box in View > Layers:** the drawing changes at once; Cancel puts it back, OK shares it with the team.
- **Press F1:** a searchable built-in manual opens.

## Staying fast with big diagrams

- **Incremental routing:** only cables affected by a change are recalculated, and the work is spread over several processor cores.
- **Measured live updates:** drag movement is sent at most about every 50 milliseconds, so colleagues see smooth motion without flooding the network.
- **Non-blocking requests:** the screen never freezes waiting for the server.
- **Stress test:** a 3000-device diagram is part of the automated checks.
- **Fast opening:** a diagram with about 7,000 devices and 7,000 cables opens in about 3 seconds.

Known limit: two central areas (the main window and the drawing page) hold many responsibilities, which makes future changes harder.

## How it all fits together

The server holds the one true diagram. The connection part carries changes; the drawing page mirrors them; reservations and change counters let people edit together; the safe Undo respects teammates; the geometry engine keeps cables tidy; the vocabulary and rules keep network data meaningful; file exchange connects to existing tools; and the interface and automated tests make it usable and trustworthy. Together they deliver a live, shared, Visio-like editor for network teams.
