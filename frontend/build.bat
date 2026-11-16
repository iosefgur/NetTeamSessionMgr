@echo off
rem Configure, build and test the Qt6 frontend with the x64 MSVC toolchain.
rem Usage: frontend\build.bat [Debug|Release]   (override Qt with: set QT_DIR=C:\Qt\<ver>\msvc2022_64)
setlocal
if "%QT_DIR%"=="" set "QT_DIR=C:\Qt\6.8.3\msvc2022_64"
set "CONFIG=%~1"
if "%CONFIG%"=="" set "CONFIG=Debug"

rem Start from a clean PATH so a 32-bit (Hostx86\x86) cl.exe can't shadow the x64 one.
set "PATH=C:\Program Files (x86)\Microsoft Visual Studio\Installer;%SystemRoot%\system32;%SystemRoot%"
for /f "usebackq delims=" %%i in (`vswhere -latest -products * -property installationPath`) do set "VSDIR=%%i"
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
set "PATH=%QT_DIR%\bin;%PATH%"

cd /d "%~dp0.."
cmake -G Ninja -B frontend/build -S frontend -DCMAKE_BUILD_TYPE=%CONFIG% -DCMAKE_PREFIX_PATH=%QT_DIR% || exit /b 1
cmake --build frontend/build || exit /b 1
ctest --test-dir frontend/build --output-on-failure
