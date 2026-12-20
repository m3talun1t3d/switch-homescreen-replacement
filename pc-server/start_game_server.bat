@echo off
title m3talun1t3d — Home Network Game Server
cd /d "%~dp0"
echo Starting m3talun1t3d Home Network Game Server...
echo Edit config.json to point "folder" at your Switch games folder!
echo.
where node >nul 2>nul
if %errorlevel%==0 (
  node monolith_server.js
) else (
  python monolith_server.py
)
pause
