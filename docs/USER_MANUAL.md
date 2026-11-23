# Net Team Session Manager: User Manual

*Network Designer: a shared, live network diagram for teams*

---

## Contents

1. [What it is for](#1-what-it-is-for)
2. [Installation from GitHub](#2-installation-from-github)
3. [Starting, logging in and user accounts](#3-starting-logging-in-and-user-accounts)
4. [A tour of the window](#4-a-tour-of-the-window)
5. [Creating a network diagram](#5-creating-a-network-diagram)
6. [Editing](#6-editing)
7. [Pages, layers, layout and data](#7-pages-layers-layout-and-data)
8. [Validating the network](#8-validating-the-network)
9. [The Shapes library](#9-the-shapes-library)
10. [Importing and exporting](#10-importing-and-exporting)
11. [Working together](#11-working-together)
12. [User scenarios](#12-user-scenarios)
13. [Databases: sessions, backups and restores](#13-databases-sessions-backups-and-restores)
14. [Keyboard and mouse reference](#14-keyboard-and-mouse-reference)
15. [Troubleshooting](#15-troubleshooting)

---

## 1. What it is for

Net Team Session Manager (the application window is called **Network Designer**) lets a team draw and maintain **one network diagram together, at the same time**. It works much like Microsoft Visio, with a ribbon, a Shapes pane, connectors that route themselves around shapes, containers, pages and layers. Every change is shared live:

- **Everyone sees the same drawing.** When a colleague moves a router, adds a link or fixes an IP address, it appears in your window immediately.
- **Nobody overwrites anyone.** A shape you are working on is locked for you until you finish; others see that it is busy.
- **Your Undo is yours.** Ctrl+Z undoes *your* last change, never a colleague's. If someone has changed that object since, Undo refuses instead of silently overwriting their work.
- **The diagram is network-aware.** Shapes carry *Shape Data* (vendor, model, IP address, ports, speed...) and connectors carry *Connector Data* (interfaces, speed, VLAN). Team-wide **validation rules** find duplicate IPs, invalid addresses, unconnected devices, overloaded switches and more.
- **It works with your other tools.** Visio drawings, templates and stencils, CSV spreadsheets, SVG, EMF and AutoCAD DXF can be imported and exported.

### How it fits together

```
 Network Designer (desktop app)  --+
 Network Designer (colleague)    --+--  WebSocket  -->  Server (Python)  -->  PostgreSQL database
 Network Designer (colleague)    --+                    port 8000              (one "session")
```

- The **client** is the desktop application each team member runs.
- The **server** keeps everyone in sync, grants locks and stores every change. A team usually runs one server, for example on a shared machine.
- The **database** holds the whole session: all pages, shapes, connectors, layers, data graphics, validation rules, the team Shapes library and user accounts. Sessions can be backed up, restored and switched (section 13).

There is no "Save" button: every change is saved on the server as soon as you make it.

![A shared network diagram with the Problems pane](images/overview.png)

---

## 2. Installation from GitHub

### 2.1 What you need

| Part | Needed for | Notes |
|---|---|---|
| Windows 10/11, 64-bit | everything | The install script is for Windows. On Linux, see 2.5. |
| Git | everything | `winget install Git.Git` |
| Python 3.11 or newer | the server | `winget install Python.Python.3.12` |
| Docker Desktop | the server's database | `winget install Docker.DockerDesktop` |
| Visual Studio 2022 C++ build tools | building the client | the free *Build Tools* are enough |
| Qt 6 (MSVC 2022 64-bit) with **Qt WebSockets** | building the client | Qt 6.8.3 is tested |

A team member who only *uses* the diagram needs just the client part. Only the machine that hosts the server needs Python and Docker.

### 2.2 The install script (recommended)

The repository contains **`install.ps1`** (and `install.cmd`, which runs it without changing PowerShell's execution policy). It:

1. asks for the install folder and the part you need (client, server or both);
2. checks every prerequisite. For each missing one it asks you to **[I]nstall** it (and into which folder), **[L]ocate** an existing installation in another folder, or **[S]kip** it;
3. gets the latest version from GitHub: clones the repository or updates an existing clone (without Git it downloads a ZIP snapshot);
4. **server part:** creates a Python environment `backend\.venv` with the backend packages, starts PostgreSQL in Docker and creates or updates the database;
5. **client part:** builds the application (Release) with the Qt runtime next to it;
6. checks that the server answers and the client starts, saves the tool folders in `netteam.config.cmd` (read by the start scripts), offers a Windows Firewall rule for port 8000 so other PCs can connect, and creates the desktop shortcuts **Network Designer** (blue icon: a small network diagram) and **Network Designer Server** (teal icon: a database).

**First installation.** Open PowerShell and run:

```powershell
Invoke-WebRequest https://raw.githubusercontent.com/iosefgur/NetTeamSessionMgr/main/install.ps1 -OutFile install.ps1
powershell -ExecutionPolicy Bypass -File .\install.ps1
```

**If you have already cloned the repository**, run `install.cmd` from it; it offers that folder as the install folder.

**Options:**

| Option | Meaning |
|---|---|
| `-InstallDir D:\Tools\NetTeam` | where to install (asked if omitted; default `%USERPROFILE%\NetTeamSessionMgr`) |
| `-Branch main` | which branch to install |
| `-Component Client` / `Server` / `All` | client only (team members), server only (the host), or both (asked if omitted) |
| `-InstallPrerequisites` | install what is missing without asking, into the default folders: Git, Python, Docker Desktop and the VS Build Tools with winget, and Qt (with Qt WebSockets) with `aqtinstall` into `C:\Qt` |
| `-Unattended` | ask nothing (defaults everywhere); missing prerequisites are an error unless `-InstallPrerequisites` is given |
| `-NoGit` | download a ZIP snapshot from GitHub even if Git is installed |
| `-NoUpdate` | keep the files as they are (only set up and build) |
| `-QtDir C:\Qt\6.8.3\msvc2022_64` | use this Qt (otherwise the newest `C:\Qt\6.x\msvc2022_64` is found) |
| `-NoShortcuts` / `-NoSelfTest` | do not create desktop shortcuts / skip the start-up checks |

**Examples:**

```powershell
.\install.cmd -Component Client                      # a team member's PC
.\install.cmd -Component Server -InstallDir D:\NetTeam  # the server machine
.\install.cmd -Unattended -InstallPrerequisites      # a fresh PC: install everything, no questions
```

> After Docker Desktop is installed for the first time, sign out and back in (or reboot), start Docker Desktop once, then run the script again.

### 2.3 Updating

Run the script again with the same `-InstallDir`. It pulls the latest version, updates the Python packages, applies new database migrations (your data is kept) and rebuilds the client. If the clone has local changes, it asks whether to stash them and update, keep the current files, or stop.

### 2.4 Manual installation (what the script does)

```powershell
git clone https://github.com/iosefgur/NetTeamSessionMgr.git
cd NetTeamSessionMgr
python -m pip install --user -r backend\requirements.txt   # server
docker compose up -d db                                     # server: PostgreSQL
python backend\db_tool.py migrate visio_graph               # server: schema up to date
set QT_DIR=C:\Qt\6.8.3\msvc2022_64
frontend\build.bat Release                                  # client (also runs the tests)
```

### 2.5 Linux and macOS

The install script is Windows-only, but the parts are portable:

```bash
git clone https://github.com/iosefgur/NetTeamSessionMgr.git && cd NetTeamSessionMgr
python3 -m pip install -r backend/requirements.txt
docker compose up -d db && python3 backend/db_tool.py migrate visio_graph
cd backend && uvicorn server:app --port 8000          # the server
cmake -B frontend/build -S frontend -DCMAKE_BUILD_TYPE=Release -DVISIO_BUILD_TESTS=OFF
cmake --build frontend/build -j$(nproc)               # needs Qt 6 with Qt WebSockets
frontend/build/app/visio_designer --server ws://localhost:8000
```

### 2.6 Uninstalling

1. Delete the installation folder and the two desktop shortcuts.
2. To remove the database server too, run `docker compose down` in the folder before deleting it.
3. To delete all stored diagrams, also run `docker volume rm netteamsessionmgr_pgdata`. **This cannot be undone**, so make a backup first (section 13).

---

## 3. Starting, logging in and user accounts

### 3.1 Start the server (once per team)

On the server machine, double-click **Network Designer Server** (or run `dbserver_start.bat`). It starts Docker Desktop if needed, waits for the database and serves it on `ws://localhost:8000`. Keep its window open; Ctrl+C stops it.

```bat
dbserver_start.bat                          :: the default database visio_graph on port 8000
dbserver_start.bat project_berlin 8001      :: another database (session) on port 8001
```

Team members connect to `ws://<server-name>:8000`. Allow that port through the server's firewall. If the server is reachable from outside your own machine, put it behind TLS (`wss://`), so passwords are not sent in clear.

### 3.2 Start the client

Double-click **Network Designer** (or run `client_start.bat`). The login dialog always opens first.

![Log in dialog](images/login.png)

- **Server:** the server address, for example `ws://localhost:8000` or `ws://netsrv01:8000`. The last one used is remembered.
- **User name / Password:** your account.
- **New user? Create an account** switches the dialog to sign-up. The password must be at least 8 characters.

![Create an account](images/login_signup.png)

You can pre-fill the dialog from the command line:

```bat
client_start.bat alice ws://netsrv01:8000
visio_designer.exe --user alice --server ws://netsrv01:8000
```

After logging in, the title bar shows the server and your name, and the status bar says **Connected as \<name\>**.

The whole diagram is loaded when you connect and the view fits it to the window. A large diagram opens in a few seconds: about 3 seconds for 7,000 shapes and 7,000 connectors.

**Rules to know:**

- **One window per user.** A user can be connected from one client at a time. Logging in elsewhere is refused with "already logged in on another client".
- **Logins expire after 7 days**, and the login dialog then reopens. After five wrong passwords, a user name is blocked for five minutes.
- **File > Log In / Switch User...** changes the user; **File > Log Out** ends the session.
- **If the network drops**, the client reconnects by itself and keeps your locks.

### 3.3 Managing accounts (administrators)

From the `backend` folder of the server, with the database running:

| Command | Effect |
|---|---|
| `python manage_users.py list` | all accounts |
| `python manage_users.py add carol` | new account (asks for the password) |
| `python manage_users.py passwd carol` | new password; logs carol out everywhere |
| `python manage_users.py disable carol` | blocks login and ends carol's sessions |
| `python manage_users.py enable carol` | allows login again |

To allow only accounts created by an administrator, start the server with `set VISIO_ALLOW_SIGNUP=0` before `dbserver_start.bat`.

---

## 4. A tour of the window

![The main window](images/main_window.png)

| Area | What it is |
|---|---|
| **Quick Access** (top left) | Undo and Redo arrows (your changes only). |
| **Ribbon** | Tabs **File**, **Home**, **Design**, **View** and **Help** with the commands; see below. The **?** at the right end of the tab row opens this manual (F1). |
| **Shapes pane** (left) | Your personal library (**My Shapes**) and the team's (**Team Shapes**). Drag a shape onto the drawing. |
| **Drawing** (centre) | The page with its grid. Shapes and connectors show problem markers (red: error, orange: warning). |
| **Page tabs** (below the drawing) | One tab per page; **+** adds a page; right-click for Insert, Rename, Delete and Move. |
| **Problems pane** (bottom) | Validation results (F8). |
| **Status bar** | Page, connection state, zoom slider and **Fit page to window**. |

### The ribbon

**Home:** Clipboard, Editing (Find, Delete, Select All), Font, Shape Styles (Fill, Line, Weight, Dashes), Tools (Pointer, Move, Connector, Connect Shapes), Links (Link / Change Link, Go to Target, Remove Link), Validate (Problems, Rules, Bulk Edit), Connector (Routing, Begin and End arrows, Properties) and Arrange (Align, Position, Bring to Front, Send to Back, Group, Ungroup).

![Home tab](images/ribbon_home.png)

**Design:** Layout (Re-Layout with spacing, Line Jumps) and Data (Data Graphics, Reports).

![Design tab](images/ribbon_design.png)

**View:** Zoom (Fit to Window, Zoom to Area, Zoom to Selection, In, Out, 100%), Navigate (Previous View, Next View), Pages, Layers and Visual Aids (Grid, Snap, Dynamic Grid).

![View tab](images/ribbon_view.png)

**Help:** Help (this manual, F1), Search Help, and direct links to the Tour of the Window, Keyboard Shortcuts and Troubleshooting; About shows the version. See [Help inside the application](#help-inside-the-application).

![Help tab](images/ribbon_help.png)

**File:** log in and out, Import, Export, Visio stencils, Exit.

![File menu](images/file_menu.png)

Commands that don't apply to the current selection are greyed out. Hover over a button to see its tooltip and shortcut.

### Help inside the application

Press **F1**, click the **?** at the right end of the ribbon's tab row, or use the **Help** tab. The Help window shows this manual next to the main window, so you can read and work at the same time. It is the version that matches your installation and works without a network connection.

![The Help window searching for "backup"](images/help_window.png)

- **Contents** (left): click a chapter or a subsection to go there. Links inside the text work too.
- **Search** (top): type a word or phrase (Ctrl+F puts the cursor there).
  - Every match is highlighted in yellow. The current match is selected, so Ctrl+C copies it.
  - The contents tree shrinks to the sections that contain a match, with the number of matches. Sections with a direct match are bold. Click one to go to its first match.
  - **Enter** or **F3**: next match. **Shift+Enter** or **Shift+F3**: previous match. The arrow buttons do the same.
  - Upper and lower case are ignored. If nothing matches, the box turns red and shows **No matches**.
  - **Esc** or the **x** in the box clears the search and shows all sections again.
- **Open in Browser** (top right): opens the manual as a web page, to print it or save it as PDF. It appears when the client runs from an installation that includes `docs\USER_MANUAL.html`.

---

## 5. Creating a network diagram

### 5.1 Adding shapes

1. In the **Shapes** pane, find the shape, or type in **Search shapes**.
2. Drag it onto the drawing. It snaps to the grid, and alignment guides appear next to nearby shapes.

![Shapes pane](images/shapes_pane.png)

A new device shape comes with default **Shape Data** (vendor, type, ports, port_count, speed, sfp) plus the item's own properties. It is placed on the page you are viewing and on its active layer.

**Containers** (*Containers > Container*) group a site, rack or zone:

- Drag a shape from the Shapes pane *into* a container to make it a member. Moving the container moves its members.
- Drag a shape that is already on the page into a container to make it a member, or drag a member out onto the page to take it out. This works for several selected shapes and for containers inside containers too. The shape stays where you drop it. Its connectors stay attached, and one **Undo** puts it back where it was. A container cannot be dropped inside itself or inside its own contents.
- Right-click a container and choose **Collapse** or **Expand** to hide or show its contents.

### 5.2 Connecting shapes

There are four ways to connect two shapes:

| Method | How |
|---|---|
| **Drag from a port** | Hover over a shape until its four connection points (ports) appear, then drag from one onto a port of another shape. |
| **Connector tool** | Home > Tools > **Connector** (Ctrl+3), then drag from shape to shape. Ctrl+1 returns to the Pointer. |
| **Connect Shapes** | Select exactly two shapes and click Home > Tools > **Connect Shapes**. No dragging needed, which is handy when the shapes are far apart. |
| **Connect to...** | Right-click a shape, choose **Connect to...**, then pick the target by name or by any property (vendor, IP...). |

![Connect to...](images/connect_to.png)

Connectors route themselves at right angles around other shapes and re-route when shapes move. A new connector carries **Connector Data**: `source_interface`, `target_interface`, `speed` and `vlan`.

### 5.3 Text and data

- **Text:** double-click a shape or connector, press **F2**, or just start typing on a selected shape. See 6.5.
- **Shape Data:** right-click a shape and open **Shape Data**. The submenu shows the values; click one to change it, or choose **Edit All...** for the table.

![Shape Data submenu](images/context_shape_data.png)

![Shape Data dialog](images/shape_data.png)

In the table you can:

- edit names, types (Text, Number, Yes/No) and values;
- add a property, or remove one.

Properties that break a validation rule are marked with the rule's icon; hover over the mark for details. The dialog above shows the invalid `ip_address` of BR-RTR.

- **Connector Data:** right-click a connector and choose **Connector Data...**.

### 5.4 Links to other shapes and pages

Any shape (a router, a switch, a server, a container) can have a **link** to another shape on the same page or on any other page, like a hyperlink in Visio. **Links work both ways:** when you link A to B, B is linked back to A, and both get a badge. A linked shape stays an ordinary shape. It keeps its connection points, connectors, Shape Data and validation, and it gets a small **chain badge** in its bottom-right corner. **Click the badge and the window jumps to the other shape.** If it is on another page, that page opens, and the shape is selected and centred. Its own badge takes you back.

![SW-Access-2 is linked with BR-RTR: its chain badge](images/link_shape.png)

Hover over the badge to see where the link goes: the other shape's name and **on this page** or **on *page name***. If the other shape is deleted, the badge turns red. Undoing the delete brings it back, and the link works again.

**Adding a link:** select one shape and use **Home > Links > Link**, or right-click it and choose **Link to...**. Pick the other shape in the list (every shape on every page, with its page name; type to filter). The **Page** box limits the list to one page; it starts on **All pages**, or, when you change a link, on the page of the present partner. A shape has one link at a time: if either shape was already linked to something else, that old link is removed on both of its sides.

![Choosing a link's target](images/link_picker.png)

**Using a link:**

| Action | How |
|---|---|
| Go to the target | Click the chain badge. Or right-click the shape and choose **Go to "*target*"**, or select it and use **Home > Links > Go to Target**. |
| Come back | **Previous View** (Alt+Left, or the mouse's back button). **Next View** (Alt+Right) goes to the target again. |
| Select, move or connect the shape | As usual: clicking the shape outside its badge never follows the link. |
| Point it at another shape | Right-click > **Change Link...**, or **Home > Links > Change Link**. The old partner loses its link, the new one links back. |
| Remove the link | Right-click > **Remove Link**, or **Home > Links > Remove Link**, on either of the two shapes. Both lose the link; the shapes stay. |

![The right-click menu of a linked shape](images/context_link.png)

Adding, changing and removing a link are normal drawing changes, shared with everyone and undone with Ctrl+Z (one step, covering both sides). Following a link only changes *your* view, so it is in the view history (Previous / Next View), not in Undo.

When you copy both shapes of a link together, the two copies are linked to each other. When you copy only one of them, the copy has no link: the other shape stays linked with the original.

---

## 6. Editing

### 6.1 Selecting

| Action | How |
|---|---|
| Select one object | Click it |
| Add or remove from the selection | Ctrl+click |
| Select an area | Drag a rectangle on empty space |
| Select everything on the page | Ctrl+A |
| Select a group | Click any member: the whole group is selected |

### 6.2 Moving, resizing and copying

| Action | How |
|---|---|
| Move | Drag the selection; containers bring their contents. Dropping a shape on a container puts it inside; dropping it on the empty page takes it out. |
| Move one grid step / one pixel | Arrow keys / Shift + arrow keys |
| Resize | Drag one of the four corner handles of a single selected shape. **Shift** keeps the proportions; the size snaps to the grid. |
| Copy by dragging | **Ctrl+drag**: dashed outlines show where the copies will land |
| Copy, cut, paste | Ctrl+C, Ctrl+X, Ctrl+V. Paste centres on the mouse. Copies work between pages, windows and users. |
| Duplicate | Ctrl+D (a copy just below and right of the original) |
| Delete | Del. Deleting a shape also deletes its connectors; deleting a container deletes its contents. |

![Resize handles](images/shape_handles.png)

Connectors are copied only if both of their ends are copied too. Copying a large network (thousands of shapes) is one quick operation and one Undo step.

### 6.3 Arranging

- **Align** (2+ shapes): left, center, right, top, middle, bottom.
- **Position, Distribute** (3+ shapes): even horizontal or vertical spacing.
- **Bring to Front** (Ctrl+Shift+F) and **Send to Back** (Ctrl+Shift+B).
- **Group** (Ctrl+G) and **Ungroup** (Ctrl+Shift+U). A group is selected and moved as one unit; groups can be nested.

### 6.4 Styling

- **Font group:** family, size, Bold (Ctrl+B), Italic (Ctrl+I), Underline (Ctrl+U), colour, and **Font...** for all settings at once.
- **Shape Styles:** Fill colour, Line colour, line Weight and Dashes.

![Font dialog](images/font_dialog.png)

### 6.5 Editing text in place

Double-click a shape or connector, press **F2**, or start typing on a selected shape (typing replaces the text). A text box opens right on the drawing:

![Editing text in place](images/inline_edit.png)

| Key | Effect |
|---|---|
| Enter | save |
| Shift+Enter | new line |
| Esc | cancel |
| click elsewhere | save |

While the box is open, arrows, Delete, Ctrl+C/V/Z and Ctrl+A act on the text, not on the drawing.

### 6.6 Connectors

Select one connector to see its handles:

![Connector handles](images/connector_handles.png)

- **Re-attach an end:** drag a green end square onto a port of another shape. The connector keeps its Connector Data.
- **Reshape:** drag a white dot in the middle of an inner segment sideways. Both ends stay attached.
- **Routing** (Home > Connector): Right-Angle (default), Straight or Curved.
- **Arrows:** Begin and End.
- **Properties...** sets label, routing, colour, weight, dashes and arrows in one dialog.
- **Right-click a connector** for these options:
  - **Edit Text...**
  - **Font...**
  - **Connector Properties...**
  - **Connector Data...**
  - **Reset Routing** (forget manual bends)
  - **Freeze Route as Waypoints** (keep the current path)

![Connector Properties](images/connector_properties.png)

![Connector right-click menu](images/context_connector.png)

### 6.7 Undo and Redo

**Ctrl+Z** and **Ctrl+Y** (or Ctrl+Shift+Z), or the arrows at the top left.

- **Your changes only.** Undo never reverts a colleague's work.
- **One step per action.** A paste of 2000 shapes, an import, a Re-Layout or a Bulk Edit is a single Undo step.
- **Undo is safe.** If someone else has changed the object since your step, Undo refuses with a message (for example "SW-1 was changed by another user") instead of overwriting their newer work.
- **A busy object waits.** If the object is locked by someone at that moment, Undo reports it; try again when they are done.
- **Most actions are undoable:** moves, edits, pages, layers, data graphics, imports, validation rule changes, and more. Zoom is not part of Undo; use **Previous View** / **Next View** (Alt+Left / Alt+Right) instead.

### 6.8 Finding things

**Find** (Ctrl+F) searches names and property values of shapes and connectors as you type:

- The result tree shows each matching object and which properties matched.
- Click a result to select it and scroll to it, even on another page.
- **Select All** selects every match, for example to Bulk Edit them.

![Find pane](images/find_pane.png)

### 6.9 Zoom and navigation

| Action | How |
|---|---|
| Zoom | Ctrl + mouse wheel, Ctrl + plus / Ctrl + minus, or the zoom slider |
| Fit to Window | Ctrl+Shift+W, or the button at the right of the status bar |
| Zoom to Area | Ctrl+Shift+A, then drag a rectangle |
| Zoom to Selection | Ctrl+Shift+S |
| Pan | Ctrl + right-drag, the scroll bars, or the **Move** tool (Ctrl+2) |
| Previous / Next View | Alt+Left / Alt+Right (or the mouse's back / forward buttons): step back and forward through your zooms, scrolls, page changes and followed links, like a browser. A view on another page shows that page again. |

**View > Visual Aids:**

- **Grid** shows the page grid.
- **Snap** snaps shapes to the grid.
- **Dynamic Grid** shows alignment guides while you drag.

---

## 7. Pages, layers, layout and data

### 7.1 Pages

A session can have many pages, for example *Overview*, *Head Office*, *Branch* and *DMZ*. Use the page tabs or **View > Pages**:

- **New Page:** adds a page after the current one.
- **Rename Page:** changes its name.
- **Delete Page:** deletes the page with everything on it. This can be undone.
- **Right-click a tab** to Move Left or Move Right.

Pages are shared: a page one person adds appears for everyone.

### 7.2 Layers

**View > Layers** opens the current page's layers:

- **Visible:** show or hide the layer.
- **Print:** include the layer when printing.
- **Lock:** its shapes can't be selected or changed.
- **Color:** draws the layer's shapes in that colour.
- **Active:** new shapes go onto this layer.
- **Objects:** how many shapes and connectors are on the layer.

Changes show on the drawing **as soon as you make them**: untick **Visible** and the layer's shapes and connectors disappear at once, while the dialog is still open (the same for Lock and Color). Only you see this preview. **OK** keeps the changes and shares them with everyone, as one step you can undo. **Cancel** puts the drawing back as it was.

**Seeing what is on a layer.** Click the arrow in front of a layer to expand it: it lists the layer's shapes (by name) and then its connectors (by their text, or "*from* - *to*").

- Select a **layer row** and all of its objects are highlighted (selected) on the drawing.
- Select **some of its members** and only those are highlighted. Ctrl+click and Shift+click pick several, also from different layers.
- The drawing follows while the dialog is open, and the highlight stays when you close it. You can then move, style, delete or re-assign exactly those objects.

![Layer Properties: the Devices layer expanded, two devices picked](images/layers.png)

![The two picked devices highlighted on the drawing](images/layers_highlight.png)

**View > Assign to Layer** puts the selected shapes and connectors on one or more layers. A tick adds them to the layer, an empty box takes them off it, and a partly filled box (only some of them are on it) leaves them as they are.

**New Layer...** in this dialog creates a layer on the current page and ticks it, so you can make a layer and fill it in one go. Click **OK** to create it. **Cancel** creates nothing. Undo takes the objects off the layer first; a second Undo removes the new layer.

![Assign to Layer](images/assign_layer.png)

A shape on several layers is hidden only when *all* of its layers are hidden, and locked when *any* of them is locked.

### 7.3 Re-Layout and line jumps

**Design > Re-Layout** arranges the selected shapes, or the whole page when fewer than two are selected:

- **Hierarchy, Top to Bottom / Left to Right:** a tree with the network core at the top or left.
- **Radial:** the core in the middle, with each further level on a larger ring.
- **Circular:** all shapes on one circle.
- **Compact Grid.**
- **Spacing:** Compact, Normal or Wide.

Container contents move with their container. A Re-Layout is one Undo step, even for thousands of shapes.

**Design > Line Jumps** draws a small hop where two connectors cross, so crossings are not mistaken for connections. It is a personal view setting and is not stored in the diagram.

### 7.4 Data Graphics

**Design > Data Graphics** shows Shape Data directly on every shape of the current page. It is shared, so everyone sees it.

| Item | What it shows |
|---|---|
| **Text** | a value below, above, to the right of, or inside the shape |
| **Color by value** | fills each shape by a value; with an empty table, colours are picked automatically |
| **Icon set** | an icon per value, for example status |
| **Data bar** | a number between a minimum and a maximum |

**Show a legend** adds a key for the colours and icons.

![Data Graphics dialog](images/data_graphics.png)

The result here colours by vendor, shows the IP address below each device, and includes a legend:

![Data Graphics on the drawing](images/data_graphics_window.png)

### 7.5 Reports

**Design > Reports** builds tables from the diagram:

- **Presets:** Network Device Inventory, Connections, Devices per Vendor, IP Address List, Devices per Page.
- **Objects in:** this page, all pages, or the selection.
- **Report on:** shapes or connectors.
- **Choose columns**, then group, count and sort the rows.
- **Output:** **Copy** to the clipboard, **Export CSV...** for Excel, or **Export HTML...**.

![Reports](images/reports.png)

---

## 8. Validating the network

### 8.1 The Problems pane

Press **F8**, or click Home > Validate > **Problems**. The diagram is checked continuously against the team's rules:

![Problems pane](images/problems_pane.png)

- **Filter** by severity with the Errors, Warnings and Info boxes.
- **Click a problem** to select its objects (on any page); click a rule's row to select all objects it reports.
- **Markers on the drawing:** red for an error, orange for a warning. Hover over a shape to read its problems in a tooltip.
- **Buttons:** **Re-check** runs the check again, **Bulk Edit...** sets or clears a value on all selected objects (8.3), and **Rules...** opens the rule editor.

The right-click **Shape Data** submenu, the Shape Data table and Bulk Edit all mark the exact property that needs fixing.

![Shape right-click menu with a problem](images/context_shape.png)

### 8.2 Rules

**Home > Validate > Rules** shows the team's rules. They are shared, so a change applies to everyone, and every change can be undone in the dialog.

![Validation rules](images/rules.png)

| Kind | Checks |
|---|---|
| Shape is not connected | devices without any connector |
| Property must not be empty | for example vendor or type |
| Property must match a format | IPv4, IPv4/CIDR, hostname, MAC, interface name, or your own pattern |
| Not more connections than ports | connectors compared with `port_count` |
| Property must be unique | duplicate IP addresses or hostnames |
| Interface used only once | the same interface on two connectors |
| Connector value matches the shapes | for example link speed against device speed |
| Both ends must have the same value | for example the SFP type at both ends |
| Both ends in the same subnet | IP addresses of connected devices |
| Connector property required | for example VLAN on every link |

Each rule has a **severity** (Error, Warning or Info), can be switched **on or off**, and can apply to certain shape kinds only. Use **New...**, **Edit...**, **Duplicate** and **Delete** to manage them.

### 8.3 Bulk Edit

Select objects (for example every result of a Find, or every row of a problem), then click Home > Validate > **Bulk Edit**. You can set a property to one value on all of them, or remove it. The dialog shows which of the selected objects have problems with that property, and what the change will fix. It is one Undo step.

![Bulk Edit](images/bulk_edit.png)

---

## 9. The Shapes library

The **Shapes** pane has two libraries:

- **My Shapes:** your personal library.
- **Team Shapes:** a shared library that every user sees and can edit.

| Action | How |
|---|---|
| New category / New item | the toolbar buttons (Insert = new item) |
| Edit an item | double-click it, or press F2: name, category, shape, default size, colours, and properties copied into each new shape's Shape Data |
| Delete | Del (asks first) |
| Copy, paste | Ctrl+C / Ctrl+V while the pane has the focus |
| Publish to the team | **Copy to Team Shapes** (or **Copy to My Shapes** the other way) |
| Undo a library change | the pane's own Undo and Redo buttons, or Ctrl+Z / Ctrl+Y while the pane has the focus; this history is separate from the drawing's |
| Visio stencils | **File > Import Visio Stencil...** turns a `.vssx` stencil into a category; **File > Export Shapes Category as Stencil...** writes one |

---

## 10. Importing and exporting

### 10.1 Import (File > Import..., Ctrl+O)

An import is added to the **shared** diagram, to the right of the existing content, as **one Undo step**. Before anything is added, you see what will be imported, with any notes about skipped content:

![Import confirmation](images/import_confirm.png)

| Format | What you get |
|---|---|
| Visio drawing / template (`.vsdx` `.vsdm` `.vstx` `.vstm`) | Shapes with their text, colours and Shape Data. Network stencil shapes become devices (router, switch...). Glued connectors become connections. Every page is imported. Images, OLE objects and macros are skipped; macros never run. |
| Visio stencil (`.vssx` `.vssm`) | A category in the Shapes library |
| CSV table (`.csv`) | One row per object (see 10.3) |
| SVG, EMF, DXF | Drawing elements become ordinary shapes you can move, style and share. DWG is not supported: save it as DXF in your CAD tool. |

At most 20 000 objects can be imported at once. Old binary Visio files (`.vsd`) must first be saved as `.vsdx` in Visio.

### 10.2 Export (File > Export..., Ctrl+Shift+E)

If something is selected, you choose between the **selection** and the **whole diagram**:

![Export: selection or whole diagram](images/export_choice.png)

| Format | Use it for |
|---|---|
| Visio drawing / template (`.vsdx` `.vsdm` `.vstx` `.vstm`) | Opening and editing in Visio. Connectors stay glued and Shape Data becomes Visio Shape Data. Re-importing the file restores the exact look. |
| CSV table | Excel, inventories, scripts. Re-importable. |
| SVG | Web pages, documentation |
| EMF | Word, PowerPoint |
| DXF (R12) | AutoCAD and other CAD tools (layers SHAPES, CONNECTORS and TEXT) |

### 10.3 The CSV format

**Exported** CSV has one row per object with these columns:

- `id`, `kind` (NODE, CONTAINER or EDGE), `label`, `shape`;
- `x`, `y`, `width`, `height`;
- `parent_id`, `source_id`, `target_id`, `source_port`, `target_port`;
- style columns;
- one column per Shape Data key.

**Import** is forgiving, so a hand-made table is enough:

```csv
label,type,vendor,ip_address,source_id,target_id
DC-Core,switch,Arista,10.9.0.1,,
DC-Leaf-1,switch,Arista,10.9.0.11,,
DC-Leaf-2,switch,Arista,10.9.0.12,,
,,,,DC-Core,DC-Leaf-1
,,,,DC-Core,DC-Leaf-2
```

- **Separators:** comma, semicolon or tab.
- **Header names** are case-insensitive. Aliases work: `name`, `from`/`source`, `to`/`target`, `parent`.
- **Connections:** rows with a source and a target become connections, which may refer to shapes by label.
- **Position:** rows without x/y are laid out in a grid.
- **Shape kind:** a missing shape is guessed from the label or `type`.

---

## 11. Working together

- **Locks:** when someone drags or edits an object, it is locked for them. You see a **"Locked: \<name\>"** badge, and the status bar says *"X" is locked by \<name\>* if you try to change it. Locks are released when they finish. If their client crashes, the server releases the lock after about 30 seconds.
- **Live updates:** moves are streamed while someone drags (about 20 updates per second), so you see shapes glide.
- **Conflicts:** two people can't change the same object at the same moment, and an Undo never overwrites a newer change by someone else (6.7).
- **Shared versus personal:** some things belong to the whole team, others only to you.

| Shared with everyone | Personal |
|---|---|
| shapes, connectors and their data | Undo history |
| pages and layers | zoom, scroll and view history |
| Data Graphics | Line Jumps, Grid, Snap and Dynamic Grid |
| validation rules | My Shapes |
| Team Shapes | the window layout |

---

## 12. User scenarios

### Scenario A: First day in a new team

1. Run `install.cmd -Component Client` (section 2).
2. Start **Network Designer**, enter the server address your team uses, and click **New user? Create an account**.
3. Press **Ctrl+Shift+W** to see the whole diagram, then **F8** to see open problems.
4. Use **Find** (Ctrl+F) to locate your site's devices.

### Scenario B: Drawing a new branch office

1. Click **View > New Page** and rename it *Branch Leipzig*.
2. Drop a **Container** and type its name. Drag a router, a switch and an access point into it.
3. Connect router → switch → access point by dragging from port to port.
4. Fill in the Shape Data. Type the names directly on the shapes (select a shape and start typing).
5. Click **Design > Re-Layout > Hierarchy - Top to Bottom** to tidy up.
6. Check the **Problems** pane: it should be empty for the new devices.

### Scenario C: Cleaning up an audit finding

The Problems pane reports *Duplicate IP address* on two switches.

1. Click the rule's row: both switches are selected.
2. Right-click one, open **Shape Data**, and fix `ip_address` (the bad property is marked).
3. If many devices are affected (for example a missing vendor), select the rule row and click **Bulk Edit...**, then set the value once.
4. The markers disappear as soon as the rules pass.

### Scenario D: Migrating an existing Visio drawing

1. Click **File > Import...** and choose the `.vsdx`. Check the summary and click **Yes**.
2. The imported shapes appear selected to the right of the existing content. Drag them to their place, or put them on their own page.
3. If the import is not what you wanted, a single **Ctrl+Z** removes it completely.
4. Later, **File > Export... > Visio drawing** hands the result back to colleagues who use Visio.

### Scenario E: Bulk change from a spreadsheet

1. Click **File > Export... > CSV table**, then edit the file in Excel (add rows, fill in data).
2. Import the CSV as new objects. Remove the old ones with a selection and Del, or keep both on separate pages.

### Scenario F: Reviewing a design together

1. Both people are logged in.
2. One person moves devices while the other watches them glide into place.
3. An object someone is editing shows their name in the "Locked" badge.
4. Each person undoes only their own steps.
5. Use **Design > Reports > Network Device Inventory > Export HTML...** to attach an inventory to the review notes.

### Scenario G: Before a risky change, keep a snapshot

1. The administrator runs `python backend\db_tool.py backup visio_graph` (section 13).
2. Make the change, for example a large Re-Layout or an import.
3. If it goes wrong beyond what Undo can fix, restore the snapshot into a new database and look at it, or replace the live one (section 13.5).

---

## 13. Databases: sessions, backups and restores

### 13.1 Concepts

- **One database is one session:**
  - every page, shape, connector, layer and data graphic;
  - validation rules and the Team Shapes library;
  - users' personal libraries;
  - user accounts and logins.
- **One server serves one database.** To work on several sessions at once, run one server per database on different ports.
- **PostgreSQL runs in Docker:**
  - the container is `visio_graph_db`, on port 5432;
  - its data lives in the Docker volume `netteamsessionmgr_pgdata`, which survives restarts and updates;
  - the default database is `visio_graph`.
- **Schema updates** (migrations in `backend/migrations`) are applied by the install script, by `db_tool.py`, and by the server at start-up.

### 13.2 The database tool

`backend\db_tool.py` does every database task. Run it from the `backend` folder while PostgreSQL is running:

| Command | What it does |
|---|---|
| `python db_tool.py list` | all databases with size, shapes, connectors, pages, users and the last change |
| `python db_tool.py create <name> [--sample]` | a new, empty session with all tables (`--sample` adds two demo shapes) |
| `python db_tool.py migrate <name>` | brings an older database up to date (safe to repeat) |
| `python db_tool.py backup <name> [file]` | saves a snapshot file; the default is `backend\backups\<name>-<date-time>.dump` |
| `python db_tool.py restore <file> <name> [--replace]` | loads a snapshot into a new database, or over an existing one with `--replace` |
| `python db_tool.py copy <source> <target>` | instant duplicate inside the server (the source's server must be stopped) |
| `python db_tool.py drop <name>` | deletes a database (asks you to type its name) |

Example output of `list`:

```
database                          size   shapes  connectors  pages  users  last change
visio_graph                      8.7MB       49          37      2      3  2026-11-20 13:19
project_berlin                   8.5MB       11           7      1      1  2026-11-21 16:10
```

Backups use `pg_dump` inside the Docker container, so no PostgreSQL tools are needed on Windows. With `--local`, it uses `pg_dump` / `pg_restore` from your PATH instead, for a PostgreSQL that is not in Docker. The connection comes from `DATABASE_URL` (default `postgresql://visio_user:visio_password@localhost:5432/visio_graph`).

### 13.3 Creating a new session

```bat
cd backend
python db_tool.py create project_berlin
cd ..
dbserver_start.bat project_berlin 8001
```

Team members log in to `ws://<server>:8001`. The new session has its own accounts, so everyone signs up again (or an administrator adds them with `manage_users.py`, after setting `DATABASE_URL` to the new database).

### 13.4 Backing up

```bat
python db_tool.py backup visio_graph
```

It prints where the file went, for example `backed up visio_graph to ...\backend\backups\visio_graph-20261121-180500.dump (0.4 MB)`.

Backups can run while people work: the snapshot is consistent. For daily backups, add a Windows Task Scheduler task that runs `python D:\NetTeam\backend\db_tool.py backup visio_graph` in the folder `D:\NetTeam\backend`. Copy the `.dump` files to another disk or a network share.

### 13.5 Restoring a previously stored session

**To look at an old state without disturbing anyone** (recommended), restore it under a new name and serve it on another port:

```bat
python db_tool.py restore backups\visio_graph-20261121-180500.dump visio_graph_monday
dbserver_start.bat visio_graph_monday 8002
```

Log in to `ws://<server>:8002`. Copy what you need, then paste it into the live session (copies work across servers), or export it.

**To put the old state back as the live session:**

1. Ask everyone to log out, and stop the server (Ctrl+C in its window).
2. Make a backup of the current state first, just in case:
   `python db_tool.py backup visio_graph`
3. Restore over it:
   `python db_tool.py restore backups\visio_graph-20261121-180500.dump visio_graph --replace`
4. Start the server again: `dbserver_start.bat`.

A backup made by an older version is upgraded automatically during the restore.

### 13.6 Copies, archives and moving to another machine

- **Snapshot before a big change:** stop the server, run `python db_tool.py copy visio_graph visio_graph_before_migration`, and start the server again.
- **Archive a finished project:** run `backup`, then `drop` it.
- **Move to a new server machine:** run `backup` on the old machine, install the server on the new one (section 2), then run `restore <file> visio_graph --replace` there.
- **Without a server:** File > Export > Visio drawing or CSV stores the *drawing* in a file. That is handy for sharing, but a database backup is the complete session, including rules, libraries and accounts.

### 13.7 Direct access (advanced)

```bat
docker exec -it visio_graph_db psql -U visio_user -d visio_graph
```

| Table | Contents |
|---|---|
| `graph_objects` | shapes, containers and connectors (`properties` JSON: position, text, style, Shape Data, page, layers) |
| `graph_edges` | connector ends |
| `pages` | pages, layers and data graphics |
| `validation_rules` | the rules |
| `stencil_categories`, `stencil_items` | the Shapes libraries |
| `users`, `user_sessions` | accounts and logins (passwords are stored only as salted hashes) |

Do not edit these tables while a server is running on the database: connected clients would not notice the change.

---

## 14. Keyboard and mouse reference

| Keys | Action |
|---|---|
| Ctrl+Z / Ctrl+Y (Ctrl+Shift+Z) | Undo / Redo your last change |
| Ctrl+C / Ctrl+X / Ctrl+V | Copy / Cut / Paste |
| Ctrl+D | Duplicate |
| Ctrl+A | Select All |
| Del | Delete |
| F2, or typing | Edit the selected shape's or connector's text |
| Arrow keys / Shift+Arrow keys | Move the selection one grid step / one pixel |
| Ctrl+G / Ctrl+Shift+U | Group / Ungroup |
| Ctrl+Shift+F / Ctrl+Shift+B | Bring to Front / Send to Back |
| Ctrl+B / Ctrl+I / Ctrl+U | Bold / Italic / Underline |
| Ctrl+1 / Ctrl+2 / Ctrl+3 | Pointer / Move (pan) / Connector tool |
| Ctrl+F | Find |
| F8 | Problems pane |
| F1 | Help: this manual. In the Help window: Ctrl+F search, Enter or F3 next match, Shift+Enter or Shift+F3 previous, Esc clear |
| Ctrl+O / Ctrl+Shift+E | Import / Export |
| Ctrl + plus / Ctrl + minus | Zoom in / out |
| Ctrl+Shift+W / Ctrl+Shift+A / Ctrl+Shift+S | Fit to Window / Zoom to Area / Zoom to Selection |
| Alt+Left / Alt+Right | Previous View / Next View (also across pages, e.g. back from a followed link) |

| Mouse | Action |
|---|---|
| Ctrl + wheel | Zoom at the mouse |
| Ctrl + right-drag | Pan |
| Ctrl+click | Add to or remove from the selection |
| Drag on empty space | Select an area |
| Ctrl+drag a shape | Copy it |
| Shift + drag a corner handle | Resize keeping the proportions |
| Double-click | Edit text |
| Click a chain badge | Go to the shape's link target (Shift+click selects the shape instead) |
| Right-click | Context menu: Rename, Connect to..., Link to..., Shape Data, Font..., Collapse/Expand, clipboard and Delete. On a linked shape also: Go to, Change Link..., Remove Link |

---

## 15. Troubleshooting

| Symptom | What to do |
|---|---|
| *"Could not connect"* at login | Is the server window open? Is the address right (`ws://`, host, port)? Is port 8000 allowed through the server's firewall? |
| *"already logged in on another client"* | Close your other window, or wait about 40 s after a crash. |
| *"locked by \<name\>"* | Someone is editing that object; wait until they finish (crashed clients release locks after about 30 s). |
| Undo says *"was changed by another user"* | Someone edited it after your step. Their change is kept; make your change again by hand if still needed. |
| `dbserver_start.bat`: *"Docker Desktop did not start"* | Start Docker Desktop manually, wait for "Engine running", and run the script again. |
| Install script: *"Missing prerequisites"* | Install what is listed, or re-run with `-InstallPrerequisites`. |
| Install script: *"has local changes"* | Commit or stash your changes in the installation folder, or install into another `-InstallDir`. |
| `db_tool.py`: *"cannot reach PostgreSQL"* | Start the database: `dbserver_start.bat`, or `docker compose up -d db`. |
| `db_tool.py copy`: *"is in use"* | Stop the server of the source database first, or use backup and restore. |
| Import: *"DWG is a closed AutoCAD format"* | Save the drawing as DXF in your CAD tool and import that. |
| Opening a large diagram takes many seconds, or the client reconnects right after logging in | The client is out of date: update it as in [2.3 Updating](#23-updating). |
| A shape can't be selected | Its layer is locked (View > Layers). |
| Shapes are missing | Their layer is hidden, or they are on another page (use Find: it searches all pages). |
