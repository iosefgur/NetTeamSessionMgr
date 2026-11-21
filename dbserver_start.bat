@echo off
rem Starts PostgreSQL (Docker) and the FastAPI backend on port 8000.
rem Works from any folder: everything is resolved relative to this script.
rem Usage: dbserver_start.bat [database] [port]
rem   database  which drawing database to serve (default visio_graph); create or
rem             restore others with: python backend\db_tool.py create/restore ...
rem   port      default 8000; clients log in to ws://<host>:<port>
setlocal
set "ROOT=%~dp0"
set "DBNAME=%~1"
if "%DBNAME%"=="" set "DBNAME=visio_graph"
set "PORT=%~2"
if "%PORT%"=="" set "PORT=8000"

rem 1. Docker Desktop must be running (the database is a Docker container).
docker info >nul 2>&1
if errorlevel 1 (
    echo Starting Docker Desktop...
    start "" "%ProgramFiles%\Docker\Docker\Docker Desktop.exe"
    for /l %%i in (1,1,60) do (
        docker info >nul 2>&1 && goto docker_ready
        timeout /t 3 /nobreak >nul
    )
    echo ERROR: Docker Desktop did not start. Start it manually and run this script again.
    exit /b 1
)
:docker_ready

rem 2. PostgreSQL container (docker-compose service "db"), wait until healthy.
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
echo Database is ready.

rem 3. Backend (must run inside backend\ so "server" can be imported).
cd /d "%ROOT%backend"
set "DATABASE_URL=postgresql://visio_user:visio_password@localhost:5432/%DBNAME%"
echo Serving database %DBNAME% on ws://localhost:%PORT%  (Ctrl+C to stop)
python -m uvicorn server:app --reload --port %PORT%
