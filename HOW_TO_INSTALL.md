# How to install Network Designer

Network Designer has two parts:

| Part | Who needs it | What it is |
|---|---|---|
| **Client** | every team member | the desktop application (`visio_designer.exe`) |
| **Server** | one PC per team | the backend (Python) and the PostgreSQL database (Docker) |

One installer, `install.ps1`, installs either part or both, on Windows 10 or 11. Run it again later to update to the latest version.

## 1. Quick start

Open **PowerShell** in the folder where you want to keep the installer, then run:

```powershell
Invoke-WebRequest https://raw.githubusercontent.com/iosefgur/NetTeamSessionMgr/main/install.ps1 -OutFile install.ps1
powershell -ExecutionPolicy Bypass -File .\install.ps1
```

If you already have a clone of the repository, run `install.cmd` from it instead. It starts `install.ps1` without changing PowerShell's execution policy, and offers the clone's folder as the install folder.

Answer the questions (see section 3). When the installer prints **Done**, start the programs as described in section 6.

## 2. What you need

The installer checks for everything below and can install whatever is missing.

| Prerequisite | Needed for | Default folder when installed by the installer |
|---|---|---|
| Git | getting and updating the code (**optional**: without it, the installer downloads a ZIP) | `C:\Program Files\Git` |
| Python 3.11 or newer | the server, and for downloading Qt | `%LOCALAPPDATA%\Programs\Python\Python312` |
| Docker Desktop (uses WSL 2) | the server's database | `C:\Program Files\Docker\Docker` |
| Visual Studio 2022+ or Build Tools, with **C++ x64 tools** and **C++ CMake tools** | building the client | `C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools` |
| Qt 6 (MSVC 2022 64-bit) with **Qt WebSockets** | building the client | `C:\Qt` (about 1.5 GB) |

- A **client-only** PC needs Visual Studio and Qt. It needs Python only if Qt has to be downloaded.
- A **server-only** PC needs Python and Docker Desktop.
- Installing prerequisites uses **winget** ("App Installer" from the Microsoft Store). Qt is downloaded with **aqtinstall**.
- Windows may ask for administrator permission.
- You also need an internet connection to reach GitHub, winget and the Python package index.

## 3. The installer step by step

### 3.1 Where and what

```
Install folder [C:\Users\you\NetTeamSessionMgr]:
Install [A]ll (client and server), [C]lient only, or [S]erver only [A]:
```

Press **Enter** to accept the value in brackets. The install folder must be empty, an earlier installation, or an existing clone.

### 3.2 Prerequisites

The installer finds the tools on its own: on `PATH`, in the usual folders, through `vswhere`, and in `C:\Qt\6.*\msvc2022_64`. For each tool it can't find, it asks:

```
    !!  Docker Desktop was not found. The database (PostgreSQL) runs in a Docker container.
        [I]nstall it, [L]ocate an existing installation, or [S]kip [I]:
```

- **I (Install):** asks for a folder (Enter keeps the default shown) and installs the tool there.
- **L (Locate):** for a tool that is already installed somewhere the installer didn't search. Enter its folder:
  - Python: the folder that contains `python.exe`.
  - Docker: the folder that contains `Docker Desktop.exe`.
  - Visual Studio: its installation folder, the one that contains `VC\Auxiliary\Build`.
  - Qt: `C:\Qt`, `C:\Qt\6.8.3` or `C:\Qt\6.8.3\msvc2022_64` all work.
- **S (Skip):** the tool is listed under **Missing prerequisites** and the installer stops before changing anything. Git is the exception: if you skip it, a ZIP is downloaded instead.

If Visual Studio has no **C++ CMake tools**, the installer offers to add them with the Visual Studio Installer.

> **Docker Desktop, first time:** after installing it, sign out and back in (or restart Windows), start Docker Desktop once, then run the installer again.

### 3.3 Getting the latest version

- **With Git:** clones the `main` branch of `https://github.com/iosefgur/NetTeamSessionMgr`, or `git pull`s an existing clone. If the clone has local changes, you choose **[S]tash** them and update, **[K]eep** the current files, or **[A]bort**.
- **Without Git (or with `-NoGit`):** downloads the ZIP of the latest commit and unpacks it over the folder. Your build output, Python environment and configuration are kept.

If the update brings a newer installer, the installer continues with that new version.

### 3.4 Server part

1. Creates a private Python environment, `backend\.venv`, and installs `backend\requirements.txt` into it.
2. Starts Docker Desktop if needed, and the PostgreSQL container **`visio_graph_db`** (port 5432). A container created from another folder is reused, together with its data.
3. Creates the database **`visio_graph`**, or applies the newest migrations to it. Existing drawings are kept.

### 3.5 Client part

Builds the application in **Release** mode with `frontend\build.bat Release app`. The result is `frontend\build\app\visio_designer.exe`, with the Qt runtime copied next to it. The first build takes a few minutes.

### 3.6 Self-test, firewall, shortcuts

- **Self-test:**
  - starts the server briefly on a free port and checks that it answers `/health`;
  - runs `visio_designer.exe --self-test`, which checks that the client and its Qt runtime load.
- **Firewall (server only):** offers a Windows Firewall rule for **TCP 8000**, so that team members on other PCs can connect. This needs administrator rights.
- **Shortcuts:** creates **Network Designer** and **Network Designer Server** on the desktop.

### 3.7 `netteam.config.cmd`

The installer writes the folders it found or installed into `netteam.config.cmd`, in the install folder:

```bat
set "NETTEAM_PYTHON=C:\NetTeam\backend\.venv\Scripts\python.exe"
set "DOCKER_DESKTOP=C:\Program Files\Docker\Docker\Docker Desktop.exe"
set "QT_DIR=C:\Qt\6.8.3\msvc2022_64"
set "VSDIR=C:\Program Files\Microsoft Visual Studio\2022\BuildTools"
```

All start and build scripts read this file through `scripts\netteam_env.cmd`. Without it, they search the usual locations. The file is specific to the PC and is not stored in git. To refresh it, run the installer again.

## 4. Options

| Option | Meaning |
|---|---|
| `-InstallDir <folder>` | install folder (asked if omitted) |
| `-Component All` / `Client` / `Server` | which part to install (asked if omitted) |
| `-Branch main` | the branch to install |
| `-RepoUrl <url>` | another repository, for example a fork |
| `-QtDir <folder>` | use this Qt |
| `-QtVersion 6.8.3` | the Qt version to download when Qt is missing |
| `-InstallPrerequisites` | install missing prerequisites without asking, into the default folders |
| `-Unattended` | ask nothing and use the defaults. Missing prerequisites are an error unless `-InstallPrerequisites` is also given |
| `-NoGit` | download a ZIP even if Git is installed |
| `-NoUpdate` | keep the files as they are: only set up and build |
| `-NoSelfTest` | skip the start-up checks |
| `-NoShortcuts` | don't create desktop shortcuts |

Examples:

```powershell
.\install.cmd -Component Client                         # a team member's PC
.\install.cmd -Component Server -InstallDir D:\NetTeam   # the server PC
.\install.cmd -Unattended -InstallPrerequisites          # a fresh PC, no questions
```

## 5. Updating

Run the installer again with the same install folder (`install.cmd` in that folder is easiest). It:

- gets the latest version;
- updates the Python packages;
- applies new database migrations (your data is kept);
- rebuilds the client.

## 6. Starting the programs

| Script (shortcut) | What it does |
|---|---|
| `dbserver_start.bat [database] [port]` (**Network Designer Server**) | Checks Python and its packages, and that the port is free. Starts Docker Desktop and the database. Creates or updates the database (default `visio_graph`). Serves `ws://<this PC>:<port>` (default 8000). Stop it with Ctrl+C. |
| `client_start.bat [user] [server]` (**Network Designer**) | Starts the client with the login dialog. If the client hasn't been built yet, it offers to build it. |
| `perf_server_start.bat [reset]` | A second server on port 8001 with the 3000-node test network |
| `frontend\build.bat [Debug\|Release] [app]` | Builds the client. Without `app`, it also builds and runs the unit tests. |

Start the server first (once per team). Then each team member starts the client and enters the server address, for example `ws://SERVER-PC:8000`. Choose **Create an account** the first time.

Environment variables for the server scripts:

- `NETTEAM_HOST=127.0.0.1`: accept only clients on this PC (the default `0.0.0.0` accepts the whole network).
- `NETTEAM_RELOAD=1`: restart the server automatically when a backend `.py` file changes. Useful for development.

## 7. Troubleshooting

| Message | What to do |
|---|---|
| *Missing prerequisites: ...* | Run the installer again and choose **I** (or **L**) for the listed items, or install them yourself. |
| *winget ... is not available* | Install **App Installer** from the Microsoft Store, or install the tool manually and choose **L**. |
| *Docker Desktop did not start* / *Docker is not running* | Start Docker Desktop and wait until it says *Engine running*. After a first install, restart Windows. |
| *the database did not become healthy* | Run `docker logs visio_graph_db`. Check that nothing else uses port 5432. |
| *port 8000 is already in use* | A server is already running. Stop it, or use another port: `dbserver_start.bat visio_graph 8002`. |
| *the backend packages are missing* | Run the command it prints, or run the installer again. |
| *CMake was not found* | Visual Studio Installer > **Modify** > add **C++ CMake tools for Windows**, or run the installer again. |
| *Qt ... was not found* | Run the installer again and let it install Qt, or point it at your Qt with **L** or `-QtDir`. |
| *... has local changes* | Commit or stash your changes, or choose **[S]tash** in the installer. |
| Other PCs can't connect | Allow TCP 8000 in Windows Firewall (the installer offers this), and use the server PC's name or IP address in the client. |

The full user manual is `docs\USER_MANUAL.md` (press **F1** in the app).
