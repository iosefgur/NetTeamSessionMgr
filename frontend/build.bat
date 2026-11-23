@echo off
rem Configure and build the Qt6 client with the x64 MSVC toolchain.
rem Usage: frontend\build.bat [Debug|Release] [app]
rem   Debug|Release  build type (default Debug)
rem   app            only the application, without the unit tests (used by the installer
rem                  and client_start.bat); otherwise the tests are built and run (ctest).
rem Qt and Visual Studio are found by scripts\netteam_env.cmd (netteam.config.cmd written
rem by install.ps1, else C:\Qt\6.*\msvc2022_64 and vswhere). Override: set QT_DIR / VSDIR.
setlocal
call "%~dp0..\scripts\netteam_env.cmd"
set "CONFIG=%~1"
if "%CONFIG%"=="" set "CONFIG=Debug"
set "APPONLY="
if /i "%~2"=="app" set "APPONLY=1"

if not defined QT_DIR (
    echo ERROR: Qt 6 for MSVC 2022 64-bit with Qt WebSockets was not found.
    echo        Run install.cmd, or set QT_DIR=C:\Qt\^<version^>\msvc2022_64
    exit /b 1
)
if not defined VSDIR (
    echo ERROR: Visual Studio / Build Tools with the C++ x64 tools were not found. Run install.cmd.
    exit /b 1
)

rem Start from a clean PATH so a 32-bit (Hostx86\x86) cl.exe can't shadow the x64 one.
set "PATH=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer;%SystemRoot%\system32;%SystemRoot%;%SystemRoot%\System32\WindowsPowerShell\v1.0"
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
set "PATH=%QT_DIR%\bin;%PATH%"
where cmake >nul 2>&1 || (
    echo ERROR: CMake was not found in "%VSDIR%". Add the "C++ CMake tools for Windows" component
    echo        in the Visual Studio Installer, or run install.cmd.
    exit /b 1
)
where ninja >nul 2>&1 || (
    echo ERROR: Ninja was not found in "%VSDIR%". Add the "C++ CMake tools for Windows" component.
    exit /b 1
)

cd /d "%NETTEAM_ROOT%"
if defined APPONLY (
    cmake -G Ninja -B frontend/build -S frontend -DCMAKE_BUILD_TYPE=%CONFIG% -DVISIO_BUILD_TESTS=OFF "-DCMAKE_PREFIX_PATH=%QT_DIR%" || exit /b 1
    cmake --build frontend/build --target visio_designer || exit /b 1
    echo Built frontend\build\app\visio_designer.exe
    exit /b 0
)
cmake -G Ninja -B frontend/build -S frontend -DCMAKE_BUILD_TYPE=%CONFIG% -DVISIO_BUILD_TESTS=ON "-DCMAKE_PREFIX_PATH=%QT_DIR%" || exit /b 1
cmake --build frontend/build || exit /b 1
ctest --test-dir frontend/build --output-on-failure
