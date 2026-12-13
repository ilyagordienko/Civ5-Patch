@echo off
rem Collect logs only (no monitoring)
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0civ5-mpdiag.ps1" collect
pause
