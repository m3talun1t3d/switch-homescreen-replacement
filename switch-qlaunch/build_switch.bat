@echo off
title m3talun1t3d — Switch qlaunch & NRO Builder
cd /d "%~dp0"

set MSYS_BASH=D:\devkitPro\msys2\usr\bin\bash.exe
if not exist "%MSYS_BASH%" set MSYS_BASH=C:\devkitPro\msys2\usr\bin\bash.exe
if not exist "%MSYS_BASH%" (
  echo [!] devkitPro MSYS2 was not found at C:\devkitPro\msys2 or D:\devkitPro\msys2
  echo.
  echo Please install devkitPro and select:
  echo   [x] Nintendo Switch Development ^(switch-dev + switch-portlibs^)
  echo.
  pause
  exit /b 1
)

echo Checking required Switch portlibs...
"%MSYS_BASH%" -lc "pacman -S --needed --noconfirm switch-dev switch-sdl2 switch-sdl2_image switch-sdl2_ttf switch-curl switch-mbedtls switch-freetype switch-harfbuzz switch-libpng switch-libjpeg-turbo switch-libwebp"

echo.
echo Building m3talun1t3d Switch Launcher ^(NRO + qlaunch exefs.nsp + hbmenu trampoline + SD package^)...
"%MSYS_BASH%" -lc "cd \"$(cygpath -u '%~dp0')\" && make clean && make sdpack"

echo.
echo Build finished! Check "%~dp0out\sdcard\"
pause
