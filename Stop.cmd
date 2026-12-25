@echo off
powershell.exe -NoProfile -ExecutionPolicy RemoteSigned -File "%~dp0stop-both.ps1"
if errorlevel 1 pause
