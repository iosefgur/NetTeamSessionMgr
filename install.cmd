@echo off
rem Installs / updates the Net Team Session Manager from GitHub (see install.ps1 for options).
rem Example: install.cmd -InstallDir D:\NetTeam -Component Client
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0install.ps1" %*
