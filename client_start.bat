@echo off
rem Starts the desktop client. Works from any folder.
rem Usage: client_start.bat [user_id] [server_url]
rem   Opens the login dialog (log in or create an account). user_id and
rem   server_url only pre-fill it; without them the user name is blank and
rem   the last used server is shown.
rem If the client has not been built yet, offers to build it (frontend\build.bat Release app).
setlocal
call "%~dp0scripts\netteam_env.cmd"
set "APPDIR=%NETTEAM_ROOT%frontend\build\app"
set "EXE=%APPDIR%\visio_designer.exe"
set "ARGS="
if not "%~1"=="" set "ARGS=--user "%~1""
if not "%~2"=="" set "ARGS=%ARGS% --server "%~2""

if exist "%EXE%" if exist "%APPDIR%\platforms\qwindows*.dll" goto run
if exist "%EXE%" (
    echo The Qt runtime is missing next to %EXE%.
) else (
    echo The client has not been built yet: %EXE%
)
choice /c YN /m "Build it now (takes a few minutes)"
if errorlevel 2 exit /b 1
call "%NETTEAM_ROOT%frontend\build.bat" Release app || (
    echo ERROR: the build failed. Run install.cmd to install missing build tools.
    pause
    exit /b 1
)

:run
start "" "%EXE%" %ARGS%
