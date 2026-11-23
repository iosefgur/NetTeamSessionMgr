@echo off
rem Makes sure Docker Desktop and the PostgreSQL container "visio_graph_db" are
rem running and healthy. Call it after netteam_env.cmd; exit code 1 on failure.
rem An existing container is reused even if it was created from another folder
rem (docker compose would refuse: the container name is fixed).
setlocal
docker --version >nul 2>&1
if errorlevel 1 (
    echo ERROR: Docker is not installed ^(or not on PATH^). Run install.cmd to install it.
    exit /b 1
)

docker info >nul 2>&1
if not errorlevel 1 goto docker_ready
if not defined DOCKER_DESKTOP (
    echo ERROR: Docker is not running and Docker Desktop.exe was not found. Start Docker Desktop.
    exit /b 1
)
echo Starting Docker Desktop...
start "" "%DOCKER_DESKTOP%"
for /l %%i in (1,1,90) do (
    docker info >nul 2>&1 && goto docker_ready
    rem "timeout" fails when input is redirected; ping is a portable 2s sleep.
    ping -n 3 127.0.0.1 >nul
)
echo ERROR: Docker Desktop did not start within 3 minutes. Start it manually and try again.
exit /b 1
:docker_ready

docker container inspect visio_graph_db >nul 2>&1
if errorlevel 1 goto create_container
docker start visio_graph_db >nul
if errorlevel 1 (
    echo ERROR: could not start the container visio_graph_db. See: docker logs visio_graph_db
    exit /b 1
)
goto wait_healthy

:create_container
echo Creating the PostgreSQL container ^(first start^)...
docker compose version >nul 2>&1
if errorlevel 1 (
    docker-compose -f "%NETTEAM_ROOT%docker-compose.yml" up -d db
) else (
    docker compose -f "%NETTEAM_ROOT%docker-compose.yml" up -d db
)
if errorlevel 1 (
    echo ERROR: docker compose could not create the database container.
    exit /b 1
)

:wait_healthy
echo Waiting for the database...
for /l %%i in (1,1,60) do (
    for /f %%s in ('docker inspect -f "{{.State.Health.Status}}" visio_graph_db 2^>nul') do (
        if "%%s"=="healthy" goto db_ready
    )
    ping -n 3 127.0.0.1 >nul
)
echo ERROR: the database did not become healthy. See: docker logs visio_graph_db
exit /b 1

:db_ready
echo Database is ready ^(container visio_graph_db, port 5432^).
exit /b 0
