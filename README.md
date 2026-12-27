# Switch Homescreen Replacement (Monolith NX)

Custom Nintendo Switch Home Menu (`qlaunch`) replacement built in C++17 with SDL2 for Atmosphere and Hekate.

Made by [m3talun1t3d](https://github.com/m3talun1t3d) and tested on Horizon OS 23.6.0 (EmuNAND + Hekate + Atmosphere).

## What it does

I wanted a faster, console-style home menu that handles everyday Switch stuff directly from the dashboard instead of constantly jumping between separate homebrew apps.

- **Dashboard UI (SDL2, 60 FPS):** Full-screen game backdrop artwork that rotates every 30 seconds on idle without moving your selected game, cover art preview, and full controller + touch support (including dragging shelves).
- **User picker & game launching:** Lists console user profiles with real nicknames and avatars, skips the picker on single-user consoles, pre-creates missing Account/Device/Temp/Cache/BCAT save containers before launch so games don't crash with `2002-1002`, and pops up a readable error dialog with the Switch error code if a title fails to start.
- **Suspend, resume & sleep:** Press `HOME` in-game to suspend and return to the menu, press `HOME` (or `A`) again to jump back in, or press `X` to close software. Power button sleep, auto-sleep, and low-battery/thermal sleep work normally, while active installs and FTP transfers keep the console awake.
- **Direct Wi-Fi & SD game installer:** Supports `.nsp`, `.nsz`, `.xci`, and `.xcz` files. Streams from the companion PC server straight into `NcmContentStorage` over HTTP Range requests (no temp file on SD, so 4 GB+ titles work fine on FAT32) with on-the-fly Zstd decompression and hardware AES-128-CTR re-encryption for `.nsz`/`.xcz`. Also includes a built-in web uploader on port `8080`, live MB/s readout, and `-` to cancel active installs.
- **Built-in FTP server:** Toggleable `sdmc:/` FTP server on port `5000` right from the Install tab (`+` or tap) or System -> Network & Applets. Works with FileZilla, WinSCP, and standard FTP clients.
- **Built-in SD file manager:** Located under System -> File Manager. Browse `sdmc:/`, copy/cut/paste, create folders, rename, delete (with confirmation), view text/log files and images, launch `.nro` files, or install `.nsp`/`.nsz`/`.xci`/`.xcz` directly from the SD card.
- **System settings & sysmodules:** Software & data management (archive/delete/cleanup), save data management, display/TV/audio settings (including built-in lounge BGM and UI chimes, with optional `.wav` overrides in `SD:\monolith\sfx\`), sleep/battery/clock, wireless toggles, native applets (Wi-Fi, Controllers, Album, User Profile), Atmosphere sysmodule manager (start/stop live and toggle `boot2.flag`), and power controls including direct reboot to Hekate.
- **Direct `.nro` launching:** Launch apps from the Homebrew shelf or File Manager via a small trampoline (`hbmenu_trampoline.nro`), or hold `R + A` on a game/homebrew for Full-RAM takeover mode.

## How it's split up

Horizon OS gives `qlaunch` (`0100000000001000`) a very small memory pool on Core 3, so the project is split into two binaries (same general idea as uLaunch):

- `atmosphere/contents/0100000000001000/exefs.nsp` (`MonolithSystem`): Small Core-3 backend with a 2 MB static heap and no GPU code. Handles app launching, save creation, HOME/Power buttons, sleep/reboot/Hekate payload, and IPC with the UI.
- `atmosphere/contents/010000000000100B/exefs.nsp` (`MonolithMenu`, plus backup build in `0100000000001042`): The SDL2 UI running as a LibraryApplet. Exits immediately if a game tries to call `010000000000100B` (eShop).
- `hbmenu.nro` (`hbmenu_trampoline.nro`, with original moved to `monolith/hbmenu_orig.nro`): Tiny trampoline so `MonolithSystem` can launch individual `.nro` files through Atmosphere's `hbl.nsp` and return straight to the menu on exit.
- `switch/MonolithNX/MonolithNX.nro`: Standalone `.nro` build you can run from `hbmenu` to try the UI without replacing `qlaunch`.

## Controls

| Button | What it does |
|---|---|
| D-Pad / Left Stick | Move around shelves, settings, and file lists |
| `A` | Launch game/homebrew, open folder/file, confirm |
| `B` | Back / parent folder in File Manager / cancel dialog |
| `L` / tap `R` | Switch tabs (`Home`, `Games`, `Homebrew`, `Install`, `System`) |
| Hold `R` + `A` | Full-RAM Title Takeover on a game or homebrew app |
| `X` | Close suspended game (Home/Games), edit PC IP (Install), Cut (File Manager), toggle auto-boot (Sysmodules) |
| `Y` | Refresh game art/info, refresh PC list, Copy (File Manager) |
| `+` | Toggle built-in FTP server (Install), Paste (File Manager) |
| `-` | Jump to Install tab, cancel/clear installs (on Install tab), Delete (File Manager) |
| `HOME` | Suspend active game and return to menu, or press again to resume |
| `POWER` | Sleep mode |

Touchscreen works across tabs, shelves, modals, settings, and the file manager.

## Installing

You need a Switch running Atmosphere + Hekate (EmuNAND recommended).

### Try it first (optional)
Drop `Switch-Homescreen-Replacement-v1.0.5-standalone.nro` into `/switch/` and open it from `hbmenu` to test the UI safely.

### Full qlaunch install
1. Grab `Switch-Homescreen-Replacement-v1.0.5-sdpack.zip` from [Releases](https://github.com/m3talun1t3d/switch-homescreen-replacement/releases) and extract it to the root of your microSD card. (If you already have `monolith/config.json`, don't overwrite it.)
2. Set up the `.nro` trampoline:
   - Move your existing `SD:\hbmenu.nro` to `SD:\monolith\hbmenu_orig.nro`.
   - Copy `SD:\monolith\hbmenu_trampoline.nro` to `SD:\hbmenu.nro`.
3. Reboot into Atmosphere.

### Going back to stock Home Menu
Delete or rename `SD:\atmosphere\contents\0100000000001000`, `010000000000100B`, and `0100000000001042`. Optionally copy `SD:\monolith\hbmenu_orig.nro` back to `SD:\hbmenu.nro`.

## Companion PC server (`pc-server/`)

1. Edit `pc-server/config.json` and point `"folder"` to where your `.nsp`/`.nsz`/`.xci`/`.xcz` files live:
   ```json
   {
     "folder": "C:\\SwitchGames",
     "port": 8099
   }
   ```
2. Run `pc-server/start_game_server.bat` (uses Node.js if installed, otherwise Python 3).
3. On the Switch, open the **Install** tab, press `X`, and enter the IP printed by the server (for example `http://192.168.1.100:8099`).

## Custom audio overrides

The built-in UI chimes and background music can be toggled under System -> Display & Audio. If you want your own sounds, drop any of these `.wav` files into `SD:\monolith\sfx\`:

`move.wav`, `tab.wav`, `select.wav`, `back.wav`, `launch.wav`, `favorite.wav`, `warn.wav`, `bgm.wav`

## Building from source

Install [devkitPro](https://devkitpro.org/) and the required Switch portlibs:

```bash
pacman -S --needed switch-dev switch-sdl2 switch-sdl2_image switch-sdl2_ttf \
  switch-curl switch-mbedtls switch-freetype switch-harfbuzz \
  switch-libpng switch-libjpeg-turbo switch-libwebp switch-libzstd
```

Then run `switch-qlaunch/build_switch.bat` on Windows, or from devkitPro MSYS2 / Linux / macOS:

```bash
cd switch-qlaunch
make sdpack
```

Build outputs end up in `switch-qlaunch/out/sdcard/`.

## Repo layout

```text
switch-qlaunch/
  system/          # MonolithSystem (0100000000001000) Core-3 backend
  src/             # MonolithMenu (010000000000100B/1042) & standalone .nro UI
  hbboot/          # hbmenu_trampoline.nro
  Makefile
  build_switch.bat
pc-server/         # Node.js / Python LAN game & TitleDB metadata server
samples/           # Early HTML/CSS layout prototypes
```

## Troubleshooting

Boot, launch, and exit diagnostics are logged to `SD:\monolith\boot.log`. If a game fails to start, Monolith shows the decoded `2XXX-YYYY` error code on screen; you can also inspect `SD:\monolith\boot.log` and `SD:\atmosphere\crash_reports\` directly inside System -> File Manager.

## Credits

- [m3talun1t3d](https://github.com/m3talun1t3d)
- [Atmosphere](https://github.com/Atmosphere-NX/Atmosphere) & [Hekate](https://github.com/CTCaer/hekate)
- [devkitPro](https://devkitpro.org/) & [libnx](https://github.com/switchbrew/libnx)
- [uLaunch](https://github.com/XorTroll/uLaunch) and [Sphaira](https://github.com/ITotalJustice/sphaira) for reference on split-applet qlaunch and Switch content installation

## License

MIT — see [LICENSE](LICENSE).
