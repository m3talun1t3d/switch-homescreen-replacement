@echo off
title Switch Homescreen Replacement — Home Network Game Server
cd /d "%~dp0"
echo Starting Switch Homescreen Replacement Home Network Game Server...
echo Edit config.json to point "folder" at your Switch games folder!
echo.
where node >nul 2>nul
if %errorlevel%==0 (
  node monolith_server.js
) else (
  python monolith_server.py
)
pause
