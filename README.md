# Switch Homescreen Replacement (`Monolith NX`)

A modern Smart TV / cinema-style **Nintendo Switch Home Menu (`qlaunch`) replacement** for **Atmosphère + Hekate**, written in native C++17 with SDL2 hardware acceleration.

- **Repository:** [github.com/m3talun1t3d/switch-homescreen-replacement](https://github.com/m3talun1t3d/switch-homescreen-replacement)
- **Lead Developer:** [m3talun1t3d](https://github.com/m3talun1t3d)
- **Tested on:** Horizon OS **23.6.0** (EmuNAND + Hekate + Atmosphère)

---

## Features

- **Monolith Cinema UI (60 FPS SDL2):** Full-bleed crossfading game hero artwork, SDF anti-aliased frosted glass pills, glowing focus halos, box art showcase, and responsive controller + full touchscreen support (1:1 finger shelf scrolling & tap targets).
- **Stock-Style Multi-User Selection Modal:** Automatically lists all Nintendo Switch user profiles (up to 8) with their real nicknames and character/Mii JPEG avatars, remembers your last used profile, resumes cleanly when re-selecting the active game + user, and skips automatically on single-user consoles.
- **Suspended Game Management & Native Sleep:**
  - Press **`HOME`** mid-game to suspend and return cleanly to the homescreen with an emerald **`PLAYING`** indicator, **`▶ Resume Game`**, and **`✕ Close Software`** controls.
  - Press **`HOME`** again (or **`A`** on the running game) to resume immediately, or press **`X`** to open the **Close Software?** confirmation dialog (with graceful exit + 5-second force-terminate safeguard).
  - Physical **Power** button sleep, **System → Sleep Mode**, and Horizon OS auto-sleep/low-battery/thermal sleep all work reliably in-game and on the homescreen.
- **Direct Homebrew `.nro` Launching + Full-RAM Title Takeover:**
  - Launch any `.nro` directly from the Homebrew shelf via Atmosphère's official `hbl.nsp` using a tiny ~5 ms trampoline (`hbmenu_trampoline.nro`) and return straight back to the homescreen on exit.
  - Hold **`R` + `A`** on any game to open **Full-RAM `hbmenu`** (Title Takeover), or hold **`R` + `A`** on any homebrew app to run that specific `.nro` in Full-RAM mode.
  - Includes a dedicated one-click **Homebrew Menu** tile on the Homebrew shelf.
- **Home Network (LAN) Game Catalog & Metadata Sync:**
  - Companion PC server (`pc-server/`) scans your local Switch game library (`.nsp`, `.nsz`, `.xci`), groups Base + latest Update + DLC into a single entry per title, detects what is already installed vs. missing updates/DLC, and serves HD eShop banners, box art, descriptions, and genres over your local Wi-Fi.
  - Built-in web upload page served directly from your Switch on port `8080`.
- **Switch System Controls & Native Applets:**
  - Wi-Fi setup, Controllers & Grip, Album, User Profile, Screen Brightness, TV Resolution, Bluetooth toggle, Sleep, Restart, and **Reboot directly to Hekate** (`bpc:ams`).
- **Standalone `.nro` Test Build:** Try the entire UI safely from `hbmenu` before enabling the full `qlaunch` replacement.

---

## Architecture (2-Binary Split + Trampoline)

Horizon OS restricts `qlaunch` (`0100000000001000`) to the small System Applet memory pool on Core 3, so Switch Homescreen Replacement uses the proven split architecture:

| Component | SD Card Path | Role |
|---|---|---|
| **`MonolithSystem`** | `atmosphere/contents/0100000000001000/exefs.nsp` | Lightweight Core-3 `qlaunch` backend (static 2 MB heap, zero GPU). Manages game launching (`0x88`-byte `PreselectedUser` + `appletApplicationSetUsers`), HOME/Power buttons, sleep/reboot/Hekate payload, and applet lifecycle. |
| **`MonolithMenu`** | `atmosphere/contents/010000000000100B/exefs.nsp` | Full SDL2 GPU Cinema UI running as a LibraryApplet (`LibAppletShop` donor slot, with backup build for `0100000000001042`). Communicates launch commands back to `MonolithSystem` via `AppletStorage` IPC. |
| **`hbmenu_trampoline`** | `hbmenu.nro` (with original backed up to `monolith/hbmenu_orig.nro`) | Tiny ~5 ms `nx-hbloader` trampoline so `MonolithSystem` can launch any `.nro` directly through Atmosphère's official `hbl.nsp` while keeping stock `hbmenu` 100% intact. |
| **Standalone `.nro`** | `switch/MonolithNX/MonolithNX.nro` | Optional standalone build you can launch safely from `hbmenu` to test the UI. |

---

## Controls

| Input | Action |
|---|---|
| **D-Pad / Left Stick** | Navigate shelves, cards, user picker, and settings |
| **`A`** | Launch game (opens **Select a User** on multi-user consoles), launch homebrew `.nro`, or select item |
| **`B`** | Back to Home / cancel User Selection modal |
| **`L` / tap `R`** | Switch tabs (`Home`, `Games`, `Homebrew`, `Install`, `System`) |
| **Hold `R` + `A` on a Game** | Launch **Full-RAM `hbmenu`** (Atmosphère Title Takeover) |
| **Hold `R` + `A` on Homebrew** | Launch that specific `.nro` in **Full-RAM Title Takeover** mode |
| **`X`** | Open **Close Software?** confirmation when a game is suspended (Home/Games) |
| **`Y`** | Refresh HD game art & descriptions (Home/Games) or refresh PC catalog (Install) |
| **`+`** | Toggle Favorite on selected game |
| **`-`** | Jump directly to the Install tab |
| **`HOME`** | Suspend running game/homebrew and return to launcher, or press `HOME` again to resume |
| **`POWER`** | Put console into Sleep Mode (in-game or on the homescreen) |
| **Touchscreen** | Tap tabs/buttons, drag shelves 1:1, tap a focused card to launch, single-tap any user avatar in the User Picker |

---

## Installation (Pre-Built Release)

> **Requirement:** Nintendo Switch running **Atmosphère** + **Hekate** (EmuNAND recommended).

### 1. Test Safely First (Optional)
Copy `switch/MonolithNX/MonolithNX.nro` (or `Switch-Homescreen-Replacement-v1.0.1-standalone.nro`) to your microSD card and launch it from `hbmenu` to preview the UI without replacing your Home Menu.

### 2. Full Home Screen Replacement (`qlaunch`)
1. Download and extract **`Switch-Homescreen-Replacement-v1.0.1-sdpack.zip`** from the [Releases page](https://github.com/m3talun1t3d/switch-homescreen-replacement/releases) to the root of your Switch microSD card.
   - This installs `atmosphere/contents/0100000000001000/exefs.nsp`, `010000000000100B/exefs.nsp`, `0100000000001042/exefs.nsp`, `switch/MonolithNX/MonolithNX.nro`, `monolith/hbmenu_trampoline.nro`, and `monolith/config.json`.
   - *(Note: If you already have a `monolith/config.json`, keep your existing one.)*
2. **Enable Direct Homebrew `.nro` Launching (2-step safe setup):**
   - Move/rename your existing `SD:\hbmenu.nro` to **`SD:\monolith\hbmenu_orig.nro`**.
   - Copy `SD:\monolith\hbmenu_trampoline.nro` to **`SD:\hbmenu.nro`**.
3. Safely eject your SD card and reboot into Atmosphère.

### Reverting to the Stock Switch Home Menu
You can revert at any time with zero risk:
1. Delete (or rename) `SD:\atmosphere\contents\0100000000001000`, `010000000000100B`, and `0100000000001042`.
2. *(Optional)* Copy `SD:\monolith\hbmenu_orig.nro` back to `SD:\hbmenu.nro` (even without this step, the trampoline automatically forwards to `hbmenu_orig.nro` on stock Home Menu).

---

## Companion PC Home Network Server (`pc-server/`)

1. Edit `pc-server/config.json` and set `"folder"` to the directory containing your Switch `.nsp` / `.nsz` / `.xci` files:
   ```json
   {
     "folder": "C:\\SwitchGames",
     "port": 8099
   }
   ```
2. Run `pc-server/start_game_server.bat` (automatically uses **Node.js** if installed, or falls back to **Python 3**).
3. On your Switch, open the **Install** tab (or **System → Home Network PC Server**) and enter the printed LAN URL (e.g. `http://192.168.1.100:8099`).

---

## Building From Source

### Prerequisites
Install [devkitPro](https://devkitpro.org/) with Nintendo Switch development packages:
```bash
pacman -S --needed switch-dev switch-sdl2 switch-sdl2_image switch-sdl2_ttf \
  switch-curl switch-mbedtls switch-freetype switch-harfbuzz \
  switch-libpng switch-libjpeg-turbo switch-libwebp
```

### Build All Targets
On Windows, double-click `switch-qlaunch/build_switch.bat`, or run inside devkitPro MSYS2 / Linux / macOS:
```bash
cd switch-qlaunch
make sdpack
```
Outputs are generated cleanly in `switch-qlaunch/out/sdcard/`:
- `atmosphere/contents/0100000000001000/exefs.nsp`
- `atmosphere/contents/010000000000100B/exefs.nsp`
- `atmosphere/contents/0100000000001042/exefs.nsp`
- `switch/MonolithNX/MonolithNX.nro`
- `monolith/hbmenu_trampoline.nro`

---

## Repository Structure

```text
├── switch-qlaunch/       # Native C++17 Switch qlaunch backend, SDL2 UI, & trampoline
│   ├── system/           # MonolithSystem (0100000000001000) Core-3 qlaunch backend
│   ├── src/              # MonolithMenu (010000000000100B) & standalone .nro SDL2 Cinema UI
│   ├── hbboot/           # hbmenu_trampoline.nro for direct .nro launching via hbl.nsp
│   ├── Makefile          # Builds nro, system, menu, hbboot, and sdpack
│   └── build_switch.bat  # One-click Windows devkitPro builder
├── pc-server/            # Companion PC LAN game catalog & HD metadata/artwork server
│   ├── monolith_server.js
│   ├── monolith_server.py
│   ├── config.json
│   └── start_game_server.bat
└── samples/              # Interactive HTML/CSS UI prototypes (browser previewable)
```

---

## Troubleshooting

- Diagnostic boot, launch, and exit logs are written automatically to `SD:\monolith\boot.log`.
- If a game ever fails to launch, check both `SD:\monolith\boot.log` and `SD:\atmosphere\crash_reports\`.

## Credits & Acknowledgments

- **Author / Lead Developer:** [m3talun1t3d](https://github.com/m3talun1t3d)
- [Atmosphère](https://github.com/Atmosphere-NX/Atmosphere) & [Hekate](https://github.com/CTCaer/hekate)
- [devkitPro](https://devkitpro.org/) & [libnx](https://github.com/switchbrew/libnx)
- [uLaunch](https://github.com/XorTroll/uLaunch) for pioneering the split SystemApplet + LibraryApplet `qlaunch` architecture on Horizon OS

## License

MIT License — see [LICENSE](LICENSE).
