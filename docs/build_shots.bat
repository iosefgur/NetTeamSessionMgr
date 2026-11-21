@echo off
rem Regenerate the screenshots in docs\images used by docs\USER_MANUAL.md.
rem   docs\build_shots.bat            (needs Docker DB running, Qt, VS Build Tools, Python deps)
rem Builds frontend\tools\manual_shots, starts a throw-away server on port 8798 against a
rem fresh scratch database (zz_manual_shots), runs the tool, then stops the server and drops
rem the scratch database. The team's real databases are never touched.
setlocal
if "%QT_DIR%"=="" set "QT_DIR=C:\Qt\6.8.3\msvc2022_64"
set "ROOT=%~dp0.."
set "PORT=8798"
set "SCRATCHDB=zz_manual_shots"

rem ---- 1. build manual_shots (x64 MSVC + Qt) --------------------------------------------
set "PATH=C:\Program Files (x86)\Microsoft Visual Studio\Installer;%SystemRoot%\system32;%SystemRoot%;%PATH%"
for /f "usebackq delims=" %%i in (`vswhere -latest -products * -property installationPath`) do set "VSDIR=%%i"
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
set "PATH=%QT_DIR%\bin;%PATH%"
cd /d "%ROOT%"
cmake -G Ninja -B frontend/build -S frontend -DCMAKE_BUILD_TYPE=Release -DVISIO_BUILD_TESTS=ON -DCMAKE_PREFIX_PATH=%QT_DIR% || exit /b 1
cmake --build frontend/build --target manual_shots || exit /b 1

rem ---- 2. empty scratch database ----------------------------------------------------------
python backend\db_tool.py drop %SCRATCHDB% --yes >nul 2>&1
python backend\db_tool.py create %SCRATCHDB% || exit /b 1

rem ---- 3. throw-away server -------------------------------------------------------------
netstat -ano | findstr /r /c:":%PORT% .*LISTENING" >nul && (echo Port %PORT% is busy & exit /b 1)
set "DATABASE_URL=postgresql://visio_user:visio_password@localhost:5432/%SCRATCHDB%"
pushd backend
start "manual_shots server" /b python -m uvicorn server:app --port %PORT% --log-level warning
popd
powershell -NoProfile -Command "for($i=0;$i -lt 60;$i++){try{(New-Object Net.Sockets.TcpClient('127.0.0.1',%PORT%)).Close();exit 0}catch{Start-Sleep 1}};exit 1" || (echo Server did not start & goto :stop)

rem ---- 4. screenshots ----------------------------------------------------------------------
set "QT_QPA_PLATFORM=offscreen"
set "QT_QPA_FONTDIR=%SystemRoot%\Fonts"
frontend\build\manual_shots.exe ws://127.0.0.1:%PORT% docs\images
set "RC=%ERRORLEVEL%"

:stop
for /f "tokens=5" %%p in ('netstat -ano ^| findstr /r /c:":%PORT% .*LISTENING"') do taskkill /PID %%p /F >nul 2>&1
python backend\db_tool.py drop %SCRATCHDB% --yes >nul 2>&1
if not defined RC set "RC=1"
exit /b %RC%
