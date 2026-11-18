@echo off
rem Starts a backend on the saved 3000-node test network (database visio_graph_perf)
rem on port 8001, next to the normal server on port 8000.
rem Usage: perf_server_start.bat [reset]
rem   reset  restores the diagram from backend\perf_data\visio_graph_perf_3000.dump
rem          (undoes all manual changes). Also done automatically the first time.
rem Clients: client_start.bat "" ws://localhost:8001
setlocal
set "ROOT=%~dp0"
set "DB=visio_graph_perf"
set "DUMP=%ROOT%backend\perf_data\visio_graph_perf_3000.dump"
set "MSYS_NO_PATHCONV=1"

docker info >nul 2>&1
if errorlevel 1 (
    echo ERROR: Docker Desktop is not running. Start it ^(or run dbserver_start.bat^) first.
    exit /b 1
)
docker compose -f "%ROOT%docker-compose.yml" up -d db || exit /b 1
echo Waiting for the database...
for /l %%i in (1,1,60) do (
    for /f %%s in ('docker inspect -f "{{.State.Health.Status}}" visio_graph_db 2^>nul') do (
        if "%%s"=="healthy" goto db_ready
    )
    timeout /t 2 /nobreak >nul
)
echo ERROR: the database did not become healthy. See: docker compose logs db
exit /b 1
:db_ready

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
echo Server for the test network: ws://localhost:8001  (Ctrl+C to stop)
cd /d "%ROOT%backend"
set "DATABASE_URL=postgresql://visio_user:visio_password@localhost:5432/%DB%"
python -m uvicorn server:app --port 8001
