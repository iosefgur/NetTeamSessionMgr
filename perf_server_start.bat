@echo off
rem Starts a backend on the saved 3000-node test network (database visio_graph_perf)
rem on port 8001, next to the normal server on port 8000.
rem Usage: perf_server_start.bat [reset]
rem   reset  restores the diagram from backend\perf_data\visio_graph_perf_3000.dump
rem          (undoes all manual changes). Also done automatically the first time.
rem Clients: client_start.bat "" ws://localhost:8001
setlocal
call "%~dp0scripts\netteam_env.cmd"
set "DB=visio_graph_perf"
set "PORT=8001"
set "DUMP=%NETTEAM_ROOT%backend\perf_data\visio_graph_perf_3000.dump"
set "MSYS_NO_PATHCONV=1"
if not defined NETTEAM_HOST set "NETTEAM_HOST=0.0.0.0"

if not defined NETTEAM_PYTHON (
    echo ERROR: Python 3.11 or newer was not found. Run install.cmd.
    exit /b 1
)
"%NETTEAM_PYTHON%" -c "import fastapi, uvicorn, asyncpg" >nul 2>&1
if errorlevel 1 (
    echo ERROR: the backend packages are missing. Install them with:
    echo        "%NETTEAM_PYTHON%" -m pip install -r "%NETTEAM_ROOT%backend\requirements.txt"
    exit /b 1
)
if not exist "%DUMP%" (
    echo ERROR: %DUMP% not found.
    exit /b 1
)
netstat -ano | findstr /r /c:":%PORT% .*LISTENING" >nul
if not errorlevel 1 (
    echo ERROR: port %PORT% is already in use ^(is the test server already running?^)
    exit /b 1
)

call "%NETTEAM_ROOT%scripts\start_db.cmd" || exit /b 1

set "EXISTS="
for /f %%r in ('docker exec visio_graph_db psql -U visio_user -d postgres -tAc "SELECT 1 FROM pg_database WHERE datname='%DB%'"') do set "EXISTS=%%r"
if not "%EXISTS%"=="1" (
    echo Creating database %DB%...
    docker exec visio_graph_db createdb -U visio_user %DB% || exit /b 1
    goto restore
)
if /i "%~1"=="reset" goto restore
goto run

:restore
echo Restoring the 3000-node test network...
docker exec visio_graph_db psql -U visio_user -d %DB% -q -c "CREATE EXTENSION IF NOT EXISTS \"uuid-ossp\"; DROP TABLE IF EXISTS graph_edges, graph_objects CASCADE;" || exit /b 1
docker cp "%DUMP%" visio_graph_db:/tmp/perf.dump || exit /b 1
docker exec visio_graph_db pg_restore -U visio_user -d %DB% --no-owner /tmp/perf.dump || exit /b 1
docker exec visio_graph_db rm -f /tmp/perf.dump

:run
cd /d "%NETTEAM_ROOT%backend"
set "DATABASE_URL=postgresql://visio_user:visio_password@localhost:5432/%DB%"
"%NETTEAM_PYTHON%" db_tool.py migrate %DB% >nul || exit /b 1
echo.
echo Server for the test network: ws://%COMPUTERNAME%:%PORT%  (this PC: ws://localhost:%PORT%)
echo Press Ctrl+C to stop.
"%NETTEAM_PYTHON%" -m uvicorn server:app --host %NETTEAM_HOST% --port %PORT%
