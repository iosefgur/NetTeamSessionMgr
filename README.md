# Net Team Session Manager

**Network Designer** is a shared, live network diagram for teams. It is a Visio-like desktop app (Qt 6 / C++) where everyone edits the same drawing at the same time. A Python server and a PostgreSQL database keep everyone in sync.

![Network Designer](docs/images/overview.png)

- **Live collaboration:** everyone sees every change immediately. A shape is locked while someone edits it, and your Undo only ever undoes *your* changes.
- **Network-aware:** devices carry Shape Data (vendor, model, IP...) and connectors carry Connector Data (interfaces, speed, VLAN). Team-wide rules catch duplicate or invalid IPs, unconnected devices and overloaded ports.
- **Visio-style editing:** Shapes libraries, containers, self-routing connectors, pages, layers, automatic layouts, Data Graphics and Reports.
- **Import and export:** Visio (`.vsdx` `.vstx` `.vssx` ...), CSV, SVG, EMF and DXF.
- **Help:** press **F1** in the app for the full manual, with search.

## Install (Windows)

```powershell
Invoke-WebRequest https://raw.githubusercontent.com/iosefgur/NetTeamSessionMgr/main/install.ps1 -OutFile install.ps1
powershell -ExecutionPolicy Bypass -File .\install.ps1
```

The installer asks where to install and which part you need (client, server or both). For every missing prerequisite (Git, Python 3.11+, Docker Desktop, the Visual Studio C++ build tools, Qt 6 with WebSockets) it offers to **install it into a folder you choose**, to **use an existing installation** in another folder, or to skip it. It then gets the latest version from GitHub (with Git, or as a ZIP download without it), sets up the server in its own Python environment (`backend\.venv`) and the database, builds the client, checks that both start, and creates desktop shortcuts. The tool folders are saved in `netteam.config.cmd`, which the start scripts read.

| Option | Use |
|---|---|
| `-Component Client` / `Server` / `All` | a team member's PC / the server host / both (asked if omitted) |
| `-InstallDir <folder>` | where to install (asked if omitted) |
| `-Unattended -InstallPrerequisites` | no questions: install whatever is missing into the default folders |
| `-NoGit` | download a ZIP snapshot even if Git is installed |
| `-QtDir <folder>` | use this Qt (e.g. `C:\Qt\6.8.3\msvc2022_64`) |

Run the script again to update an existing installation to the latest version. Step-by-step guide: [HOW_TO_INSTALL.md](HOW_TO_INSTALL.md).

## Start

1. **Server (once per team):** run **Network Designer Server** (`dbserver_start.bat`). It serves `ws://<host>:8000`.
2. **Client:** run **Network Designer**, enter the server address, then log in. Choose **Create an account** the first time.

## Everyday use

| Task | How |
|---|---|
| Add a device | Drag it from the **Shapes** pane onto the page. Drop it inside a container to make it a member. |
| Connect two devices | Drag from one shape's connection point to another, or use the Connector tool (Ctrl+3), **Connect Shapes**, or right-click > **Connect to...** |
| Edit text or data | Double-click (or F2) for the text. Right-click > **Shape Data** for the properties. |
| Move, copy, arrange | Drag, Ctrl+drag, Ctrl+C / Ctrl+V / Ctrl+D, plus Align, Group and Re-Layout on the ribbon |
| Find something | Ctrl+F searches names and properties on all pages |
| Check the network | Open **Problems** (F8) to see the results. **Rules** sets what is checked, and **Bulk Edit** fixes many objects at once. |
| Pages and layers | Use the page tabs below the drawing, and **View > Layers** |
| Import / export | **File > Import** (Ctrl+O) and **File > Export** (Ctrl+Shift+E) |
| Undo / Redo | Ctrl+Z / Ctrl+Y. These undo only your own changes, and never overwrite a colleague's newer edit. |

There is no Save button: every change is stored on the server as you make it.

## Databases (sessions)

Each database is one complete session: pages, shapes, rules, libraries and users. Manage databases from the `backend` folder:

```bat
python db_tool.py list                                  :: all sessions
python db_tool.py create project_berlin                 :: a new, empty session
python db_tool.py backup visio_graph                    :: snapshot -> backend\backups\
python db_tool.py restore <file.dump> old_state         :: restore into a new database
python db_tool.py restore <file.dump> visio_graph --replace   :: replace the live session (stop its server first)
dbserver_start.bat project_berlin 8001                  :: serve another session on another port
```

User accounts: `python manage_users.py list | add | passwd | disable | enable <name>`.

## Documentation

- **User manual:** [Markdown](docs/USER_MANUAL.md) · [HTML](docs/USER_MANUAL.html) · [PDF](docs/USER_MANUAL.pdf). It covers installation, every operation, user scenarios, databases and troubleshooting. The same manual opens in the app with F1.
- **Rebuilding the docs:**
  - `python docs/build_manual.py` rebuilds the HTML and PDF.
  - `docs\build_shots.bat` regenerates the screenshots.
  - In Claude Code, the `user-manual` agent keeps the documentation up to date.

## Development

| | |
|---|---|
| Stack | Qt 6 Widgets + WebSockets (C++17, CMake) · FastAPI + asyncpg (Python 3.11+) · PostgreSQL 16 (Docker) |
| Build the client | `frontend\build.bat Release` |
| Client tests | `ctest --test-dir frontend/build --output-on-failure` |
| Server tests | `cd backend && pytest -v` |
| Engineering rules | [CLAUDE.md](CLAUDE.md); the protocol is in [.claude/skills/sync-protocol/SKILL.md](.claude/skills/sync-protocol/SKILL.md) |
