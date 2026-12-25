@echo off
cd /d "%~dp0"
wsl.exe -e bash ./local.sh
if errorlevel 1 pause
