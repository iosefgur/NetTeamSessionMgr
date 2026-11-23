@echo off
rem Shared environment for the start / build scripts. Use:  call "<root>\scripts\netteam_env.cmd"
rem Sets (unless already set):
rem   NETTEAM_ROOT    project folder, with a trailing backslash
rem   NETTEAM_PYTHON  python.exe that has the backend packages (backend\.venv preferred)
rem   DOCKER_DESKTOP  "Docker Desktop.exe"
rem   QT_DIR          Qt 6 for MSVC 2022 64-bit (with Qt WebSockets), for building the client
rem   VSDIR           Visual Studio / Build Tools folder with the C++ x64 tools
rem install.ps1 writes the folders it found or installed into netteam.config.cmd
rem (not in git); those win over the automatic search below.

for %%i in ("%~dp0..") do set "NETTEAM_ROOT=%%~fi\"
if exist "%NETTEAM_ROOT%netteam.config.cmd" call "%NETTEAM_ROOT%netteam.config.cmd"

rem ---- Python 3.11+ ----------------------------------------------------------
if defined NETTEAM_PYTHON if not exist "%NETTEAM_PYTHON%" set "NETTEAM_PYTHON="
if not defined NETTEAM_PYTHON if exist "%NETTEAM_ROOT%backend\.venv\Scripts\python.exe" (
    set "NETTEAM_PYTHON=%NETTEAM_ROOT%backend\.venv\Scripts\python.exe"
)
rem "python" may be the Microsoft Store stub, so ask the interpreter for its real path.
if not defined NETTEAM_PYTHON (
    for /f "delims=" %%p in ('python -c "import sys; print(sys.executable) if sys.version_info >= (3, 11) else None" 2^>nul') do set "NETTEAM_PYTHON=%%p"
)
if not defined NETTEAM_PYTHON (
    for /f "delims=" %%p in ('py -3 -c "import sys; print(sys.executable) if sys.version_info >= (3, 11) else None" 2^>nul') do set "NETTEAM_PYTHON=%%p"
)

rem ---- Docker Desktop ----------------------------------------------------------
if defined DOCKER_DESKTOP if not exist "%DOCKER_DESKTOP%" set "DOCKER_DESKTOP="
rem docker.exe lives in the resources\bin folder below "Docker Desktop.exe".
if not defined DOCKER_DESKTOP (
    for /f "delims=" %%d in ('where docker 2^>nul') do (
        if not defined DOCKER_DESKTOP if exist "%%~dpd..\..\Docker Desktop.exe" (
            for %%f in ("%%~dpd..\..\Docker Desktop.exe") do set "DOCKER_DESKTOP=%%~ff"
        )
    )
)
if not defined DOCKER_DESKTOP if exist "%ProgramFiles%\Docker\Docker\Docker Desktop.exe" (
    set "DOCKER_DESKTOP=%ProgramFiles%\Docker\Docker\Docker Desktop.exe"
)

rem ---- Qt (client build only) ---------------------------------------------------
if defined QT_DIR if not exist "%QT_DIR%\bin\Qt6WebSockets.dll" set "QT_DIR="
if not defined QT_DIR (
    for /d %%v in ("C:\Qt\6.*") do (
        if exist "%%~v\msvc2022_64\bin\Qt6WebSockets.dll" set "QT_DIR=%%~v\msvc2022_64"
    )
)

rem ---- Visual Studio C++ tools (client build only) ---------------------------
if defined VSDIR if not exist "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" set "VSDIR="
if not defined VSDIR if exist "%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" (
    for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
)
exit /b 0
