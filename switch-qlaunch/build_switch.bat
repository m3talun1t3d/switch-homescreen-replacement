@echo off
title Monolith NX — Switch qlaunch & NRO Builder
cd /d "%~dp0"

set MSYS_BASH=D:\devkitPro\msys2\usr\bin\bash.exe
if not exist "%MSYS_BASH%" set MSYS_BASH=C:\devkitPro\msys2\usr\bin\bash.exe
if not exist "%MSYS_BASH%" (
  echo [!] devkitPro MSYS2 was not found at C:\devkitPro\msys2\usr\bin\bash.exe
  echo.
  echo Please run devkitProUpdater-3.0.3.exe from your Downloads folder and select:
  echo   [x] Nintendo Switch Development ^(switch-dev + switch-portlibs^)
  echo.
  echo Once installed, re-run this script to build BOTH:
  echo   1. out\sdcard\atmosphere\contents\0100000000001000\exefs.nsp  ^(Full qlaunch Replacement^)
  echo   2. out\sdcard\switch\MonolithNX\MonolithNX.nro               ^(Safe Standalone Test Build^)
  pause
  exit /b 1
)

echo Installing required Switch portlibs if missing...
"%MSYS_BASH%" -lc "pacman -S --needed --noconfirm switch-dev switch-sdl2 switch-sdl2_image switch-sdl2_ttf switch-curl switch-mbedtls switch-libzstd switch-freetype switch-harfbuzz switch-libpng switch-libjpeg-turbo switch-libwebp"

echo.
echo Building Monolith NX (NRO + Full qlaunch exefs.nsp + SD Card Package)...
"%MSYS_BASH%" -lc "cd /e/switchfrontend/switch-qlaunch && make clean && make sdpack"

echo.
echo Build finished! Check E:\switchfrontend\switch-qlaunch\out\sdcard\
pause
