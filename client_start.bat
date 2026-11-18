@echo off
rem Starts the desktop client. Works from any folder.
rem Usage: client_start.bat [user_id] [server_url]
rem   Opens the login dialog (log in or create an account). user_id and
rem   server_url only pre-fill it; without them the user name is blank and
rem   the last used server is shown.
setlocal
set "EXE=%~dp0frontend\build\app\visio_designer.exe"
set "ARGS="
if not "%~1"=="" set "ARGS=--user %~1"
if not "%~2"=="" set "ARGS=%ARGS% --server %~2"

if not exist "%EXE%" (
    echo ERROR: %EXE% not found. Build it first: frontend\build.bat
    exit /b 1
)
if not exist "%~dp0frontend\build\app\platforms\qwindows*.dll" (
    echo ERROR: Qt runtime missing next to the exe. Rebuild with frontend\build.bat
    echo        ^(it runs windeployqt after linking^).
    exit /b 1
)
start "" "%EXE%" %ARGS%
