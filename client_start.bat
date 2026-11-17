@echo off
rem Starts the desktop client. Works from any folder.
rem Usage: client_start.bat [user_id] [server_url]
rem   defaults: user_id = User_B, server_url = ws://localhost:8000
setlocal
set "EXE=%~dp0frontend\build\app\visio_designer.exe"
set "USER_ID=%~1"
if "%USER_ID%"=="" set "USER_ID=User_B"
set "SERVER=%~2"
if "%SERVER%"=="" set "SERVER=ws://localhost:8000"

if not exist "%EXE%" (
    echo ERROR: %EXE% not found. Build it first: frontend\build.bat
    exit /b 1
)
if not exist "%~dp0frontend\build\app\platforms\qwindows*.dll" (
    echo ERROR: Qt runtime missing next to the exe. Rebuild with frontend\build.bat
    echo        ^(it runs windeployqt after linking^).
    exit /b 1
)
start "" "%EXE%" --server %SERVER% --user %USER_ID%
