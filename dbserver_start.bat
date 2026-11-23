@echo off
rem Starts PostgreSQL (Docker) and the FastAPI backend. Works from any folder.
rem Usage: dbserver_start.bat [database] [port]
rem   database  drawing database to serve (default visio_graph). It is created if it
rem             does not exist and brought up to date (migrations) on every start.
rem   port      default 8000; clients log in to ws://<this PC's name or IP>:<port>
rem Options (environment variables):
rem   NETTEAM_HOST=127.0.0.1  accept only local clients (default 0.0.0.0 = the whole network)
rem   NETTEAM_RELOAD=1        restart the server when a backend .py file changes (development)
setlocal
call "%~dp0scripts\netteam_env.cmd"
set "DBNAME=%~1"
if "%DBNAME%"=="" set "DBNAME=visio_graph"
set "PORT=%~2"
if "%PORT%"=="" set "PORT=8000"
if not defined NETTEAM_HOST set "NETTEAM_HOST=0.0.0.0"

rem 1. Python with the backend packages.
if not defined NETTEAM_PYTHON (
    echo ERROR: Python 3.11 or newer was not found. Run install.cmd ^(it can install it^).
    exit /b 1
)
"%NETTEAM_PYTHON%" -c "import fastapi, uvicorn, asyncpg, websockets" >nul 2>&1
if errorlevel 1 (
    echo ERROR: the backend packages are missing for "%NETTEAM_PYTHON%".
    echo        Install them with:
    echo        "%NETTEAM_PYTHON%" -m pip install -r "%NETTEAM_ROOT%backend\requirements.txt"
    exit /b 1
)

rem 2. The port must be free (another server may still be running).
netstat -ano | findstr /r /c:":%PORT% .*LISTENING" >nul
if not errorlevel 1 (
    echo ERROR: port %PORT% is already in use. Stop the other server or pass another port:
    echo        dbserver_start.bat %DBNAME% 8002
    exit /b 1
)

rem 3. Docker Desktop + PostgreSQL container.
call "%NETTEAM_ROOT%scripts\start_db.cmd" || exit /b 1

rem 4. Database: create if missing, apply new migrations (after an update).
cd /d "%NETTEAM_ROOT%backend"
set "DATABASE_URL=postgresql://visio_user:visio_password@localhost:5432/%DBNAME%"
"%NETTEAM_PYTHON%" db_tool.py ensure %DBNAME% >nul
if errorlevel 1 (
    "%NETTEAM_PYTHON%" db_tool.py ensure %DBNAME%
    exit /b 1
)

rem 5. Backend (runs inside backend\ so "server" can be imported).
set "RELOAD="
if "%NETTEAM_RELOAD%"=="1" set "RELOAD=--reload"
echo.
echo Serving database %DBNAME% on ws://%COMPUTERNAME%:%PORT%  (this PC: ws://localhost:%PORT%)
echo Press Ctrl+C to stop.
"%NETTEAM_PYTHON%" -m uvicorn server:app --host %NETTEAM_HOST% --port %PORT% %RELOAD%
