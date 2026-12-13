@echo off
rem Civ 5 multiplayer diagnostics: run BEFORE starting the game, play, then exit the game.
rem Optional: add IPs of other players for ping, e.g.  run-diagnostics.bat -Peers 10.0.0.2,10.0.0.3
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0civ5-mpdiag.ps1" start %*
pause
