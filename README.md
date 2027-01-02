<p align="center">
  <img src="docs/images/banner.jpg" alt="Auto Modellista Recomp" width="100%">
</p>

<h1 align="center">Auto Modellista Recomp</h1>

<p align="center">
  Capcom's cel-shaded racer from 2003, statically recompiled to run natively on Windows, Linux, the Steam Deck and Android:<br>
  widescreen, up to 5x resolution, System Link on your network, Xbox Live through Insignia, seven languages,<br>
  your own music in place of the game's, and racing wheels.
</p>

<p align="center">
  <a href="https://github.com/dalves408/automodellista-recomp/releases/latest"><img alt="Latest release" src="https://img.shields.io/github/v/release/dalves408/automodellista-recomp?label=release&color=2a5aa8"></a>
  <a href="https://github.com/dalves408/automodellista-recomp/releases"><img alt="Downloads" src="https://img.shields.io/github/downloads/dalves408/automodellista-recomp/total?color=f2b01e"></a>
  <img alt="Windows 10/11 x64" src="https://img.shields.io/badge/Windows-10%20%7C%2011%20x64-5a3ea0">
  <img alt="Linux x86-64 and Steam Deck" src="https://img.shields.io/badge/Linux-x86--64%20%7C%20Steam%20Deck-5a3ea0">
  <img alt="Android 10+ arm64" src="https://img.shields.io/badge/Android-10%2B%20arm64-5a3ea0">
  <a href="LICENSE"><img alt="License: GPL v3" src="https://img.shields.io/badge/license-GPL%20v3-2e8b57"></a>
  <a href="https://discord.gg/3PEbG27wYU"><img alt="Join the Discord" src="https://img.shields.io/badge/Discord-Join%20the%20community-5865F2?logo=discord&logoColor=white"></a>
</p>

<p align="center">
  <a href="https://recomplauncher.com/game/automodellista-recomp"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>
  <a href="https://decompbuddy.com/games/auto-modellista-xbox"><img alt="Install With Decomp Buddy" src="https://decompbuddy.com/install-button.svg" height="48"></a>
</p>

<p align="center">
  <img src="docs/images/race-speed.jpg" alt="Suzuka at 16:9, render scale 3 and SMAA" width="100%">
</p>

## How to play

You need your own copy of the Xbox disc: **Auto Modellista (USA)**, the retail "(USA, Japan)" disc (Redump CRC
`d5b510ed`), as a disc image (a full Redump `.iso` or a plain XISO) or a folder with its files. No game files come
with the recomp. Setup checks every file against the retail disc. A clean dump works, and so does an image made by
extract-xiso (its one-byte "media patch" is expected). A copy with any other change to `default.xbe`, such as a
title update, is refused (Setup shows its size and SHA-1); dump the disc again.

1. Download `AutoModellista-Recomp-Setup-<version>.exe` from the
   [releases](https://github.com/dalves408/automodellista-recomp/releases), run it, pick a folder you can write to
   (the default is `C:\Games\Auto Modellista Recomp`) and your disc image or folder. Setup copies the game files
   from it and checks every one against the retail disc. Tick the hi-res texture pack if you want it (a 700 MB
   download).
2. Start **Auto Modellista Recomp** from the Start menu. F1 in the game, or the **Settings** shortcut, has the video,
   language and control settings. Its **textures** page downloads and installs the hi-res texture pack too, if you
   skipped it in Setup; you can play on meanwhile.
3. For Xbox Live through [Insignia](https://insignia.live), run **Auto Modellista Recomp Insignia Setup** first.

**Linux and Steam Deck:** download `AutoModellista-Recomp-<version>-x86_64.AppImage`, make it executable and open
it. Its Setup window asks for a folder (the default is `~/Games/Auto Modellista Recomp`) and your disc image or folder,
copies the game files, and can add the hi-res texture pack (or add it later from the settings' textures page), menu
entries and a Steam shortcut; the AppImage in that
folder then starts the game. It needs a 64-bit Linux from 2022 or newer with Vulkan, nothing else installed. More in
[docs/linux-player.md](docs/linux-player.md).

**Android:** download `AutoModellista-Recomp-<version>-Android.apk` on the device and open it (Android asks you to allow
installs from your browser or file app). It needs a 64-bit device with Android 10 or newer and Vulkan 1.1, and about
3.5 GB free with the texture pack. At the first start it asks for your disc image (`.iso`), copies the game files and
checks them; the image can go afterwards. Play with the on-screen buttons, which you can move, resize and hide, or
with a controller. The gear at the top opens the settings (with a controller, touch the screen first to show it), whose **textures** page downloads the hi-res texture pack made for
Android. Updates install over the old version and keep your saves; uninstalling the app deletes them.

Or install the PC version from [RecompLauncher](https://recomplauncher.com/game/automodellista-recomp): drop in your disc image and press Play. Or from
[Decomp Buddy](https://decompbuddy.com/games/auto-modellista-xbox), or by unpacking the portable
`AutoModellista-Recomp-v<version>-Windows-x64.zip` yourself: the program is `automodellista_recomp.exe`, and the first
time it starts it asks for your disc image or folder and copies the game files into a `game` folder beside it, each
checked against the retail disc. However it was installed, the settings (F1 in the game, or `Config.exe`) have a
**textures** page that downloads, checks and installs the hi-res texture pack (it can be stopped and goes on where it stopped); the pack
also comes as its own installer (`AutoModellista-Recomp-HiRes-Textures-<n>-Setup.exe`).

Problems: the game writes a log of every run to `SaveData\logs` in its folder (the newest five are kept); attach the
newest one to a bug report. On Android, open the settings' **report** page and press **make a report**: it puts the logs,
crash details, your settings and the device's details into one ZIP in Downloads, to share or attach on GitHub. If the
game does not start, hold your finger on the app's icon and choose **Report a problem**. Saves and the Xbox Live identity
are left out, and nothing is sent by itself.

## Features

<table>
  <tr>
    <td width="50%"><img src="docs/images/race-straight.jpg" alt="A race at 16:9"></td>
    <td width="50%"><img src="docs/images/race-start.jpg" alt="The countdown on the grid"></td>
  </tr>
  <tr>
    <td><img src="docs/images/menu-main.jpg" alt="The main menu"></td>
    <td><img src="docs/images/quick-match.jpg" alt="System Link quick match"></td>
  </tr>
</table>

- **Widescreen** at any shape (Hor+: more track at the sides, original proportions), or a full-screen 4:3.
- **Render scale** matched to your display (or set from 1x to 5x), SMAA, anisotropic filtering, vsync, borderless fullscreen: every video setting
  changes live from the F1 menu.
- **Languages**: English, Spanish, French, German, Italian and Japanese from the game itself, and Portuguese
  (Brazil) as a custom add-on.
- **System Link**: races on your network, a mode the game never had.
- **Xbox Live** through [Insignia](https://insignia.live).
- **Linux and Steam Deck**: a native build with its own Vulkan renderer, no Wine or Proton. One AppImage installs
  and plays the game; on a Steam Deck it also adds it to Game Mode ([guide](docs/linux-player.md)).
- **Android**: phones, tablets and handhelds, with touch controls you can lay out yourself.
- **System Link between all of them**: PCs, Steam Decks and Android devices on one network race each other.
- **Racing wheels**: steering, pedals, paddles or an H shifter, the wheel's buttons and force feedback. Logitech
  wheels from the Driving Force to the G923 are set up out of the box; others, and separate USB pedals or
  shifters, step by step in the F1 menu
  ([guide](docs/wheels.md)).
- **Custom music**: drop `BGM 01 - Song Name.mp3` in the `music` folder and it plays instead of race song BGM 01,
  with its name on the select BGM screen and as loud as the game's song. Menu and garage music too
  ([how](#custom-music)).
- **Screen shapes and borders**: 4:3, 3:2, 16:10, 16:9, 18:9, 20:9, 21:9 or 32:9 on any screen, with a picture in
  the black spaces beside the game and its movies: one of six that come with it, or your own
  ([how](tools/borders/README.txt)).
- **Unlock everything** (optional): every course, car and tuning level open, without touching your save.
- Optional **4x hi-res texture pack**; keyboard play and any controller SDL knows.

## About

A native Windows x64 and Linux x86-64 build of Capcom's *Auto Modellista* (Xbox, 2003, title
0x4343000E), recompiled from the original `default.xbe` with the
[xboxrecomp](https://github.com/sp00nznet/xboxrecomp) toolkit.

`docs/NOTES.md` covers what was learned and why each setting exists; `docs/linux.md` covers the Linux build and its
Vulkan renderer.
No game data is in this repo: you supply your own disc.

## Requirements

These build the Windows version. The Linux version builds in an Ubuntu 22.04 chroot (WSL works):
`scripts/linux/appimage/jammy_build.sh`, then `build_appimage.sh`; [docs/linux.md](docs/linux.md) has the details.

- Windows 10/11 x64, Visual Studio 2022 (Build Tools is enough) with the C++ workload
- CMake 3.20+, Git
- Python 3.10+ (the pipeline installs `capstone` into a local `.venv`)
- [extract-xiso](https://github.com/XboxDev/extract-xiso)
- Your own Auto Modellista disc image: the retail NTSC-U/J release, "Auto Modellista (USA, Japan)", Redump CRC
  d5b510ed (its `default.xbe`: 4,235,264 bytes, SHA-1 4094e271290350248b06af87826896ffa84f2554; after
  extract-xiso's media patch, c462d414e535dd4643eba9c0fc71795e2b6b3fb0). The game was recompiled from the patched
  one; Setup sets that byte in a clean dump's three XBEs as it copies them (`tools/installer/am_import.c`).

## Build

```powershell
git submodule update --init
.\scripts\apply-patches.ps1
py -3 -m venv .venv; .\.venv\Scripts\pip install capstone
.\scripts\extract-iso.ps1 "D:\path\Auto Modellista.iso"
.\scripts\regen.ps1
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

What the steps do:

1. `git submodule update --init` fetches the toolkit, pinned at 3eb5746.
2. `apply-patches.ps1` applies this game's toolkit patches (`patches\`). It's safe to re-run.
3. The `.venv` line sets up the Python environment for the pipeline.
4. `extract-iso.ps1` extracts the disc into `game_files\`.
5. `regen.ps1` runs the pipeline (xbe_parser, disasm, func_id, abi, recomp) and writes `src\recomp\gen\`.
6. The two `cmake` commands configure and build the exe.

After editing `src\am_overrides.c`, only the last pipeline step is needed:
`.\scripts\regen.ps1 -RecompOnly`.

## Run

```powershell
.\scripts\run.ps1
```

### Logs

Every run writes `SaveData\logs\automodellista-<date>-<time>.log` (the newest five are kept), whether it is started
from a shortcut, a script or RecompLauncher; anything that redirects the game's output still gets every line too.
The log starts with a `[BUILD]` line (version, Windows, CPU, GPU, memory) and a `[SETTINGS]` line, ends with
`[CRASH]` lines if the game crashes, and has the Windows user name, profile folder and computer name replaced by
`%USERNAME%`, `%USERPROFILE%` and `%COMPUTERNAME%`, so a player can attach it as it is. Past 20 MB only crash lines
are kept. `RECOMP_LOG_UNBUFFERED=1` writes it straight to the file (debugging).

Logs go to `work\run_out.log` and `work\run_err.log`. Useful flags:

- `-Cpu`: software renderer
- `-Watchdog 120`: kill after 120 s and dump the guest stack
- `-Profile`: hot-function report every 10 s

### Menus: Esc, F1 and Config.exe

- **Esc** asks "Quit Auto Modellista?" (no / yes).
- **F1** (or **BACK + START** on a controller) opens the settings over the
  game, in two pages:
  - **video**: render scale, screen shape, race display, anti-aliasing,
    texture filtering, hi-res textures, picture scaling, window or
    fullscreen, vsync, and the language.
  - **controls**: keyboard play on or off, and two keys for each of the
    game's controls (accelerator, brake, emergency brake, steering, shifts,
    rear view, change view, hazard lights, horn, start/pause, menu
    directions). Click a key slot or press Enter on it, then press the new
    key. Right-click or Delete clears a slot.
- Keyboard, mouse (point, click, right-click to step back, wheel) and
  controller (d-pad, A, B) all work in the menus.
- Changes are saved at once to `automodellista.ini` (`[settings]` and
  `[keyboard]`), and every video setting changes at once, with no restart:
  the render scale and screen shape remake the picture's render targets (a
  short hitch), the race display and filtering apply from the next frame. The
  language applies at the next start: leaving the menu after changing it asks
  whether to restart now. Mipmaps stay on;
  `AM_MIPMAPS=0` in the ini still turns them off.
- The game is paused while a menu is open: its display clock is held and the
  sound muted. Not on Xbox Live or in a system link game (traffic with Xbox
  Live or another console in the last few seconds): there a paused console
  would drop out, so the game keeps running under the menu. `AM_MENU_PAUSE=0`
  under `[settings]` turns the pause off everywhere.
- **Config.exe**, next to the game, is the same two pages in a window of its
  own, for setting things up before you play. Its "play" button starts the
  game.
- The menus, the Esc box and Config.exe are in the language picked in them
  (see Languages).

<table>
  <tr>
    <td width="50%"><img src="docs/images/f1-video.jpg" alt="F1 menu: video"><p align="center"><b>video</b></p></td>
    <td width="50%"><img src="docs/images/f1-controls.jpg" alt="F1 menu: controls"><p align="center"><b>controls</b></p></td>
  </tr>
</table>

The look follows the game's own options screens (purple frame, capsule rows,
the gold hose couplings on the selected row, the navy info box), with the
manual's checkered flag and the strategy guide's headings.

Keyboard play is on by default. The defaults:

| Control | Keys | Control | Keys |
|---|---|---|---|
| accelerator (A) | W, Z | rear view (black) | R |
| brake (X) | S, C | change view (white) | F |
| emergency brake (B) | Space, X | hazard lights (Y) | H, V |
| steer (left stick) | A, D | horn (BACK) | G, Backspace |
| up shift (R) | E, 3 | start / pause | Enter, P |
| down shift (L) | Q, 1 | menu directions (d-pad, also steers) | arrow keys |

The bindings drive pad 1. A controller works alongside them.

When the game asks for a name (your garage, a car and its plate, a save), type it: Enter is done, Esc cancels,
Backspace and the arrow keys edit. The letters of the on-screen keyboard still work with the controller.

### Saving

The game saves only when you tell it to. **Quit** warns when something changed since the last save, and **auto-save**
(F1 menu or Config, `AM_AUTOSAVE=1`; off by default) writes the save you last loaded or saved again whenever you are
in a menu and something changed. A new game needs one save of your own first. It never saves during a race, a replay
or online.

### Widescreen

The game matches **your desktop's shape by default** (`auto`: the primary
monitor's resolution, so 16:9, 16:10, 21:9 or 4:3 without setting anything). To pick one:

```powershell
.\scripts\run.ps1 -Aspect 4:3
```

or put `AM_ASPECT=4:3` (or `3:2`, `16:10`, `16:9`, `18:9`, `20:9`, `21:9`, `32:9`, any ratio; `auto` again for the desktop's) under `[settings]` in
`automodellista.ini` next to the exe. `4:3` is the original Xbox picture. This is Hor+: the game keeps its height
of view and shows more track at the sides instead of stretching. Menus,
movies and other 2D stay 4:3 in the middle, and the race HUD (position,
times, lap count, course map, tachometer and speed) moves out to the screen
edges. On Android the tachometer stays beside the middle while the on-screen
buttons show: they are in that corner. `AM_HUD=0` keeps the HUD in the middle,
and `AM_HUD_MARGIN=<px>` pulls it in from the edges.

A shape other than the screen's leaves black spaces beside the picture. **Borders** (the F1 menu's video page,
`AM_BORDER`) put a picture there: any PNG or JPG in the `borders` folder, by its file name. `borders\README.txt`
(`tools/borders/README.txt`) says how to make one. On Android, share a picture from the gallery to *Auto Modellista
border*. `src/am_border.c` scales it once, on its own thread, and keeps only the two strips that are seen.
The 3D keeps the original proportions at every shape: the game builds its
scene at the screen's shape, so the sides are drawn and nothing pops in there
(`AM_WIDE_CULL=0` goes back to its 4:3 view). At 4:3 the picture is zoomed to
fill the screen with no black frame (`AM_FILL`). Ported from
[apexJCL/automodellista-recomp](https://github.com/apexJCL/automodellista-recomp).

### Picture options

Under `[settings]` in `automodellista.ini` (or as environment variables):

| Setting | Values | What it does |
|---|---|---|
| `AM_RENDER_SCALE` | match (default), 1, 2, 3, 4, 4.5, 5 | Draws at that multiple of the Xbox's 640x480: 2 = 1280x960, 3 = 1920x1440, 4.5 = 2880x2160, which is exactly 4K's height (all wider at 16:9). Sharper 3D, HUD and menus; GPU cost only. `match` picks the smallest of them at least as sharp as the screen it is on: 1080p and 1440p 3x, a Steam Deck 2x, 4K 4.5x (the log's `[D3D11] render scale: match display` line says which). If the GPU can't keep it at 60 fps (under 55 for three seconds) it steps down, and the step is saved for that GPU (`AM_RENDER_SCALE_LIMIT`); a scale you pick yourself is never changed. |
| `AM_ANISO` | 0 (default), 2, 4, 8, 16 | Anisotropic filtering: sharper road and walls at a slant. |
| `AM_MIPMAPS` | 1 (default), 0 | Full mip chains for the textures the game mip-mapped: less shimmer in the distance. |
| `AM_PRESENT_FILTER` | linear (default), nearest | How the picture is scaled to the screen: smooth, or sharp square pixels. |
| `AM_FULLSCREEN` | 1 (default), 0 | Start in borderless fullscreen (0: a window). **Alt+Enter** or **F11** toggles. |
| `AM_VSYNC` | 1 (default), 0 | Present on the monitor's refresh, no tearing; 0 presents at once, tearing allowed. On a screen slower than 60 Hz the game keeps its speed either way and leaves out frames. |
| `AM_LANGUAGE` | en (default), es, fr, de, it, ja, pt | The game's language: English, Spanish, French, German, Italian or Japanese (the European and Japanese releases' text, which this disc holds), or Portuguese (Brazil), our own translation: the game runs in Spanish with its text pointed at ours (`tools/lang/pt-BR.json`, `src/am_lang_game.c`); not yet reviewed by a native speaker. Messages, help and the Xbox Live screens change; the menus' picture labels stay English, as in the European release. Applies at the next start: the F1 menu offers to restart. The F1 menu, the Esc box and Config.exe change to it at once (their text: `tools/lang/make_lang_table.py`). |
| `AM_UNLOCK_ALL` | 0 (default), 1 | **unlock everything** in F1 or Config.exe: every course and car, the secret ones too (Tamiya; DOME, MITSUOKA, SHELBY), and every tuning level, the way the game itself opens them in network mode. It answers the game's lock check (guest 0x0002B270, `src/am_overrides.c`) and writes nothing, so the save keeps what you earned and turning it off locks them again. A car bought or tuned in garage life while it is on stays in that garage. Garage items and stickers are still earned. Changes at once. |
| `AM_AUTOSAVE` | 0 (default), 1 | **auto-save**: the save last loaded or saved is written again by itself, in the menus, whenever something changed. |
| `AM_WIDE_CULL` | 1 (default), 0 | Widescreen: the game culls for the whole wide view (0: its 4:3 view, so objects pop in and out at the sides). |
| `AM_FILL` | 1 (default), 0 | Every screen shape: menus, the title and races fill the screen's height (the game's 448-line picture, zoomed; the race HUD stays on screen). At 4:3 this trims about 3% from each side, as a TV's overscan did. Movies always fill. 0: the black bands at the top and bottom stay. |
| `AM_SIGNUP` | 0 (default), 1 | The sign-in list (Xbox Live and System Link) has no "Sign up" row: accounts are made or recovered with Setup Insignia. 1 keeps the game's row. |
| `AM_TEXT_SHARP` | 1 (default), 0 | Menu, help and pause text drawn crisp (the game's 16-pixel letters sharpened); 0: as the game draws them. |
| `AM_HELP_CENTER` | 1 (default), 0 | Widescreen: the menus' help box and its text centred on the background's TV picture (the game puts them right of centre); 0: where the game puts them. |
| `AM_GPU` | high-performance (default), default | Laptops with two GPUs: run on the dedicated one (`default`: let Windows choose). |
| `AM_ASPECT` | auto (default: the desktop's shape), 4:3, 3:2, 16:10, 16:9, 18:9, 20:9, 21:9, 32:9, any ratio | Hor+ widescreen (see above). |
| `AM_BORDER` | off (default: black), a name in the `borders` folder | The picture beside the game's when the shapes differ (see above). |
| `AM_AA` | off (default), smaa, smaa_high | Anti-aliasing: [SMAA](https://github.com/iryoku/smaa) 1x on each finished frame, before it is scaled to the window. `smaa` is the Ultra preset; `smaa_high` is cheaper. HUD and text stay sharp. |

The game itself has no anti-aliasing (the Xbox drew it at one sample per
pixel). With `AM_AA=smaa` jagged edges (car outlines, road lines, poles) are
smoothed. On a Radeon 680M (Ryzen 7 6800H) a race holds 60 fps with
`AM_RENDER_SCALE=3` and `AM_AA=smaa` together; scale 4 with SMAA is at the
edge (an occasional repeated frame).

The log names the GPU the game got (`[D3D11] adapter: ...`). If it says
"Microsoft Basic Render Driver", Windows is drawing in software, usually
because the graphics card is disabled or has no driver: everything above
render scale 1 will be slow until it is enabled in Device Manager.

For example, for a sharp 1440p picture:

```ini
[settings]
AM_RENDER_SCALE=3
AM_ANISO=16
```

The window title shows the frame rate. Races hold 60 fps; see
`docs/PERFORMANCE.md` for what changed and where the time goes. Switches for
comparing against the older paths, all on by default:

| Setting | What `0` does |
|---|---|
| `AM_GPU_VSH` | Runs the game's vertex programs on the CPU again instead of the GPU. |
| `AM_TEXQ` | Ignores projected texture coordinates again (the leaf shade on cars comes out as a fixed pattern). |
| `AM_POSTER_BIAS` | Draws Akagi's roadside posters as the game does, flashing grey before the countdown as on the Xbox. |
| `RECOMP_PB_SEG_ACK` | The GPU model stops answering D3D's KickOff partway through a pushbuffer segment, so the game waits for every whole segment (races drop to 30-59 fps). |
| `RECOMP_PB_SW_INTR` | D3D's "wait for the GPU" interrupt (software method 5) is no longer delivered. Without it, a game that gets far ahead of the GPU model can freeze. |

To measure how fast the game could run without the 60 Hz pace, set all of these
(a test setting: the game steps once per vblank, so the race runs about 4x real
speed):

| Setting | Effect |
|---|---|
| `AM_UNCAPPED=1` | Presents with tearing, so the monitor's refresh no longer paces the window. |
| `RECOMP_VBLANK_HZ=1000` | Raises the emulated vblank rate (30-1000; the default is 60). |
| `RECOMP_VBLANK_HZ_AFTER=115` | Keeps 60 Hz until this many seconds after boot. The CRI logo movie never ends at a raised rate. |
| `AM_FPS_LOG=1` | Logs the frame rate every second (`[FPS]` lines). |

For checking smoothness at 60 fps (`docs/PERFORMANCE.md`, "Frame pacing"):

| Setting | Effect |
|---|---|
| `AM_PACE_LOG=1` | Each second: display refreshes, frames shown, repeats and drops (`[PACE]` lines), and every slow frame (`[PACE] hitch`). |
| `AM_HITCH_PROFILE=1` | With `AM_PACE_LOG`, where the game, GPU model and vblank clock threads were during each frame of 60 ms or more (`[HITCH]` lines). |
| `AM_ASYNC_SHADERS=0` | Compiles new shaders on the GPU model's thread again (a 100-200 ms hitch each). |
| `AM_FRAMESKIP=0` / `auto` / `1` | Leaves drawing out when the device can't draw every frame, so the game keeps its speed: never (default on a PC), when needed (default on Android), every second frame (test). |
| `AM_LOG_ASYNC=0` | Writes the log file from the thread that logs again (a slow disk write stalls that thread). |

For reporting a picture glitch:

| Setting | Effect |
|---|---|
| `AM_CAPTURE=1` | Delete (with the game's window in front) or RB on the first controller saves `captures\cap_NNN.bmp` (the frame shown) and `cap_NNN.txt` (every draw of the last 120 frames with its widescreen treatment) next to the exe. |
| `AM_CAPTURE_REQ=<file>` | With `AM_CAPTURE=1`, a capture also happens when that file appears (it is deleted), for a test run on another PC. |
| `AM_SHOT_DIR=<folder>` `AM_SHOT_EVERY=<n>` `AM_SHOT_KEEP=1` | Every nth frame (default 30) written to `latest.bmp` in that folder; `AM_SHOT_KEEP=1` also keeps each as `shot_NNNNNN.bmp`, and `AM_SHOT_KEEP=<file>` keeps them only while that file exists, so a test can record just the seconds it wants. |

### Languages

<p align="center"><img src="docs/images/menu-japanese.jpg" alt="The main menu in Japanese" width="70%"></p>

**language** in F1 or Config.exe (`AM_LANGUAGE`): English, Español, Français, Deutsch, Italiano, 日本語 or
Português.

- The first six are the game's own text: the European and Japanese releases' translations are on the US disc
  too. The game reads the console's language setting when it starts, so a change applies at the next start:
  leaving the F1 menu after changing it asks whether to restart now.
- What changes: messages, the menus' help, car and part descriptions, garage life, save and load, and the Xbox
  Live screens. The menus' picture labels ("garage life", "options"...) stay English, as in the European
  release.
- The F1 menu, the Esc box and Config.exe switch at once (their text: `tools/lang/make_lang_table.py`), and so do
  System Link's "New name" and the network menu's help.

**Português (Brasil) is a custom language add-on.** The game never shipped in Portuguese: it runs in Spanish and,
before it starts, every pointer to the Spanish text is moved to our translation (`src/am_lang_game.c`, about
1,400 strings and the Xbox Live screens' messages, each Spanish string checked by CRC-32 first). The translation
is `tools/lang/pt-BR.json`: addresses, CRCs and the Portuguese, no game text. It has not been reviewed by a native
speaker yet; corrections are welcome on the
[issues page](https://github.com/dalves408/automodellista-recomp/issues). To work on it, `tools/lang/extract_text.py`
and `spanish_strings.py` dump the game's text from your own disc into `work/lang` (git-ignored), `pt_check.py`
checks codes, spacing and line lengths, and `make_pt.py` packs the translation and makes `src/am_lang_pt.h`.

### Custom music

1. Put a song (.mp3, .ogg, .wav or .adx, any length) in the `music` folder of the install.
2. Name it after the song it replaces and the name to show: `BGM 04 - My Song.mp3` replaces race song BGM 04
   (numbered as on the select BGM screen) and shows "My Song" there and in the F1 menu.
3. Start the game. The first start after adding a song takes a few seconds longer while it is converted.

`main_menu.mp3`, `garage.mp3` and the rest replace the other music; `music\README.md`, installed with the game
(`tools/installer/music/README.md`), lists every name. A race song loops for as long as the race runs and also
replaces the remix room's full version of it, which plays once. Each song is made as loud as the song it
replaces (BS.1770 loudness, gated), with a look-ahead limiter against clipping. `music.ini` in the folder sets a
song's volume and loop point; .ogg LOOPSTART tags are read. Remove the file and the game's song is back.

The select BGM screen's names are a picture; `src/am_music_title.c` redraws it with the player's names (about
13 characters at full size, up to about 30 drawn narrower) when the game loads it.

How it works (`src/am_music.c`): at start each song is decoded (dr_wav, dr_mp3, stb_vorbis), resampled to 48 kHz
stereo and encoded to CRI ADX like the game's own, and kept in `SaveData\music_cache`. The game is shown an
`afs00.afs` put together from the original file and those songs as it reads it (`xbox_FileRemap`,
`patches/xboxrecomp-zzzzzzzz-file-remap.patch`), so the game's files are not changed. The game's CRI library
finds an entry by adding up the sizes of the entries before it, so every entry after a new song moves and the
archive's table is rewritten to match. Which entry plays where: the race BGM picker `sub_00013760`, the remix
room's table at 0x3A2348, and the BGM channel's entry at 0x32A480 (set by `sub_000136D0`).

### Dumping the textures (for a hi-res texture pack)

`AM_TEX_DUMP=1` saves every texture the game shows, once, as a PNG in
`textures_dump\` next to the exe; `AM_TEX_DUMP=D:\some\folder` picks the
folder. Play (or run `work/ws/tex_tour.sh`, which drives every car, style
and course) and the folder fills up. Each file is named

    <hash16>_<W>x<H>_f<NV2A format>.png

and `index.csv` lists them with their size, format, mip levels and the frame
they first appeared on. The hash is a 64-bit FNV-1a of the texture's bytes in
the game's memory as uploaded (and its palette), so a texture pack can be
matched to the game's textures by name: a replacement keeps the hash and may
be any multiple of the original size. Textures the game rewrites as it goes
(text drawn into a glyph sheet, movie frames) are not saved.

**Every texture on the disc**, without playing: 

```powershell
py -3 tools\textures\extract_textures.py
py -3 tools\textures\merge_dump.py
```

The first writes all of them (about 2,000, 39 MB) to `work\textures_extracted`
with the same names the dump uses; the second adds what only the dump has and
puts both in `work\textures_all`. Needs Pillow and numpy. How it works:

- The textures are Sony TIM2 images in `src\afs\afs01_xu/_xj/_xp.afs` (one per
  language; `afs.py` reads the CRI archives), mostly compressed with the
  game's own LZ (`amlz.py`, a port of the game's `sub_000E59D0`: 16-bit
  words, a flag word per 16 items, 5-bit length and 11-bit distance).
- The game uploads each as an 8-bit palettised texture: the indices
  Morton-swizzled, the palette put back in index order (PS2 CSM1) as BGRA;
  16-bit palettes widened with `(c - 1) * 255 // 31` (31 becomes 255). The
  extractor reproduces those bytes, so its hash is the game's: of the 134
  textures the dump had caught, 118 have the identical name.
- The rest are textures the game changes after loading: a car's paint colour
  (the same picture with another palette), car sheets with details drawn in,
  menu text. Only the runtime dump has those; `merge_dump.py` adds them.
- Nine 4-bit images get `nohash_...` names (no upload of theirs seen yet).

### Hi-res texture packs

Put the pack's images in a `textures` folder next to the exe (subfolders are
fine; `AM_TEX_PACK_DIR` picks another folder). Each image replaces the
texture its name names, as the extractor and the dump name them:

| Name | Replaces |
|---|---|
| `<hash16>_<W>x<H>[_anything].png` or `.dds` | that texture exactly |
| `<hash16>_<W>x<H>_i[_anything].png` or `.dds` | that image in any palette (hash = `image_hash` in the index) |

- **Size:** any whole multiple of the original, the same both ways
  (256x256 can be 512x512, 1024x1024...). Nothing else is needed.
- **Formats:** PNG (8-bit indexed or RGBA; a mip chain is made for it) and
  DDS (BC1-BC7 or 32-bit, with its own mips; sRGB loads as plain). A DDS wins
  over a PNG of the same name. For a big pack, BC7 DDS loads fastest and
  uses a quarter of the memory.
- **Car paint:** the game recolours a car's body sheet for the paint colour
  you pick, so its exact hash changes with the colour. Make a palette-following
  file instead: upscale the extracted (indexed) PNG, then

  ```powershell
  py -3 tools\textures\make_indexed.py upscaled.png work\textures_extracted\<file>.png
  ```

  It snaps the upscaled image to the original palette and writes
  `<image_hash>_<W>x<H>_i.png` into `build\Release\textures`; the game draws
  it with whatever palette the car has, so every paint colour works. An
  exact file still wins for its one colour.
- **Loading:** two background threads read and decode each replacement the
  first time its texture appears; the GPU texture is then made a few at a
  time (at most ~3 ms of each frame), and the original is drawn until it is
  ready, so a race never waits for the pack. With a 4,000-file test pack the
  Suzuka race kept its usual pacing (3 repeated frames in 36 s). `[TEXPACK]` lines report progress
  (`AM_TEX_PACK_LOG=1` names every file as it loads).
- **Switch:** "hi-res textures" in F1 or Config.exe (`AM_TEX_PACK=0`),
  live: the originals come back at once.
- **Installing it from the game:** the settings' **textures** page (F1 or Config.exe; `src/am_texjob.c`). The download
  runs beside the game, goes on where it stopped, and a first install is used at once; an update over an older pack
  counts from the next start.
- **Edges:** for cut-out textures (fences, trees, HUD) keep the alpha
  channel's edges hard when upscaling, or they gain a halo; the mip chain
  made for a PNG weights colour by alpha so they do not darken far away.

Textures the game alters after loading (car sheets with details drawn in,
menu text) have their own hashes: take those from the runtime dump.

### Xbox Live (Insignia) and system link

The game's own Xbox Live code runs against an emulated network card, so it
can sign in to [Insignia](https://insignia.live), the Xbox Live revival.
Insignia lists Auto Modellista (CC-014). The port adds **System Link** on top
of it: races between PCs on your network, with no account (below).

The main menu's **network** (the game's "Xbox Live") opens a choice:
**Xbox Live** or **system link**.

**Setting up Xbox Live.** Insignia knows a console by its own identity, so you
bring your own console's. Nothing is built in or invented. Open Insignia
setup from the settings menu (F1, or the gear on a touch screen), page
**xbox live**: it closes the game first. Or start it by itself:
- Windows: `Setup Insignia.exe`, next to the game (also in the Start menu)
- Linux: **Auto Modellista Insignia Setup** in the application menu, or the
  AppImage with `--insignia`
- Android: only from the settings menu (see below)

On Windows and Linux it works like this:
- **Import from another install...** takes a profile another recompiled port
  already set up, such as Halo 2's or Counter-Strike's `SaveData` folder with
  `Identity\` and `DiskConfig.bin`. Or do it by hand:
  1. your console's `eeprom.bin`
  2. your console's BIOS and MCPX boot ROM, which prove the EEPROM is a real
     console's (they're read, not kept)
  3. its hard-drive key, typed in or from `hddinfo.txt`
  4. your account: "recover from insignia" with your gamertag and the 16-digit
     number on your insignia.live Web Dashboard (the game starts in its window,
     signs this console in, fetches the account, saves it and closes, in about
     a minute), or from a dump of your console's drive, a raw drive image or an
     xemu drive (`.qcow2`)

**On Android**, copy your files to the device first. **Choose files** takes the
EEPROM, the BIOS, the MCPX boot ROM and, if you have them, `hddinfo.txt`,
`DiskConfig.bin` or a drive dump, together and in any order. **Choose a folder**
takes the `SaveData` folder of a Windows or Linux install where Insignia is set
up already. **Recover account from Insignia** is step 4.

On every system:
- Nothing is saved, and the game sends nothing to Insignia, until the
  identity is verified. The game then reads it from `SaveData\Identity\` and
  the account from `SaveData\DiskConfig.bin`.
- One console identity may be online in one place at a time, so don't sign
  in here and on another port or xemu with the same identity at once.
- **If the sign-in is refused** ("cannot connect", `KDC_ERR_POLICY` in the log),
  the account record is stale: recover it from Insignia (step 4). A recovered
  record is signed with your console's hard-drive key, so one recovered in
  another port's Insignia Setup and imported here works too.
- Saves made before you set this up still load, and get your console's
  signature the next time the game saves. The other way round they don't: a save
  made with a console identity needs that identity ("Unable to load" without it).

<table>
  <tr>
    <td width="50%"><img src="docs/images/menu-network.jpg" alt="The network menu: Xbox Live or system link"></td>
    <td width="50%"><img src="docs/images/quick-match.jpg" alt="Quick match searching, X to create a game"></td>
  </tr>
</table>

**System Link.** The game had none (its multiplayer is split screen and Xbox
Live); this port runs its Xbox Live races over your network instead, between
copies of this port, with no setup and nothing sent to the internet:
1. main menu, **network**, **system link**
2. pick your name, or **New name** for the keyboard. System Link names are
   their own (`SaveData\syslink_names.txt`, up to seven a PC), so each
   player on a PC has one.
3. quick match starts and keeps searching for a game on the network. **X**
   (create game) hosts one: "Will you create a game session?", A, then A on
   *finish* opens the race lobby, and the other PCs' quick match finds it.
4. **B** while searching, or a game over, signs out to the name list.

How it works is in [docs/system-link.md](docs/system-link.md).

Other options go under `[network]` in `automodellista.ini`:
- `peers=host1,host2` for partners the LAN broadcast doesn't reach (another
  subnet, Tailscale; Tailscale peers are found by themselves)
- `real_xbox=1` to play with xemu and real Xboxes. This needs
  `Identity\lankey.bin`, which Setup Insignia makes from your BIOS.
- `xemu=host:port` for xemu's "udp" network backend

The first time the game opens the network, Windows Firewall asks whether to
allow it. Allow it on private networks for system link and Xbox Live.

### Controllers

Pads are read through **SDL3**, so Xbox, PlayStation 3/4/5, Switch Pro,
Joy-Con pairs, 8BitDo and other pads SDL knows all work, hot-pluggable, up
to 4 (ports 1-4 in the order they connect). Buttons are by position in the
Xbox layout: bottom face = A, right = B, left = X, top = Y. Sticks,
triggers (analog) and rumble are supported. The log shows
`[PAD] host pad 0 connected: <name>` when one is picked up. `SDL3.dll`
must sit next to the exe; the build copies it there. To go back to XInput,
configure with `-DAM_INPUT_SDL3=OFF`.

**Analog gas and brake.** The game drives with A and X, on or off, and shifts with the triggers. With **triggers**
set to *gas and brake* (F1 menu or Config, *controls* page; `AM_TRIGGERS=drive`) the right trigger is the accelerator
and the left one the brake, both analog, and A and X shift up and down. It works for every controller and with both
car handlings, changes at once and leaves the menus, the keyboard and a racing wheel as they are. The default, *shift
gears* (`shift`), is the game's own.

**Gyro steering.** Tilt the controller, phone, tablet or handheld like a steering wheel to steer. **gyro steering** (F1
menu or Config, *controls* page; `AM_GYRO=off|on|reversed`) turns it on, **gyro sensitivity**
(`AM_GYRO_SENS=1`..`10`, default 5) sets how much tilt gives full lock, from 70 degrees at 1 to 15 at 10, and **gyro dead
zone** (`AM_GYRO_DEADZONE=0`..`5` degrees, default 1) what is ignored in the middle. In the game's F1 menu a live test
beside these settings shows your tilt, the steering it gives and how each change moves the limits. Level is straight
ahead, so nothing needs centring; it steers only in a race, and the stick still works. It needs motion sensors:
PlayStation 4 and 5, Switch Pro and Joy-Con controllers have them, Xbox controllers do not. On Android the device's own
sensors are used when the controller has none.

**Button symbols.** The buttons the game's screens show (and the F1 menu) follow the device used last: Xbox, PlayStation
(✕ ○ △ □, with the PS3, PS4 or PS5 names for the rest) and Nintendo controllers get their own, the keyboard gets your
keys, a racing wheel the button numbers its *wheel buttons* page shows (and your keys for what it has no button for), and
Android's on-screen controls the game's originals. **button symbols** (F1 menu or Config,
*controls* page; `AM_PROMPTS=auto|xbox|playstation|nintendo|keyboard|original`) fixes one set. A button keeps its
place, so the game's A is Nintendo's B, the bottom one. On a Retroid handheld they follow its **controller style**: Xbox
shows the Xbox symbols, Retro the Nintendo ones, with A where the handheld has it, on the right. A Mangmi
handheld's **button layout** (Xbox or Switch) does the same. Help text that names a button in words is not changed.

**Swapped buttons.** **swap buttons** on the same page (`AM_SWAP_BUTTONS=off|ab|xy|both`) trades a controller's A with
B, X with Y, or both, in the game and the F1 menu, and the symbols follow. The keyboard, a racing wheel and Android's
on-screen controls are not changed.

A racing wheel drives the first controller, alongside any pad or the keyboard: [docs/wheels.md](docs/wheels.md)
has the supported wheels, the `AM_WHEEL_*` settings and how to log what a wheel sends.

The exe also runs on a double-click. It finds the game through
`automodellista.ini` next to it (`[game] dir=...`), else a `game\` folder next
to it, else this checkout's `game_files\`. It applies the defaults from
`docs/NOTES.md`.

**Portable install.** Nothing is written outside the install folder: no
`%LOCALAPPDATA%`, no registry. Saves go to `SaveData\` next to the exe
(`[game] saves=` in `automodellista.ini` picks another folder). Copy the
folder to carry the game, its settings and its saves with it. The Xbox hard
disk is emulated inside the exe, so no partition images are written. `SaveData`
holds only real files the game stores: `UDATA\4343000e` (saves), `TDATA`, the title cache,
and `DiskConfig.bin`, the console's 8 KB config sectors (written only when
the game changes them).

## Releases

```powershell
py -3 tools\installer\build_release.py --version 1.1.4
```

builds the programs and writes, to `tools\installer\Output` (each with a `.sha256`):

- `AutoModellista-Recomp-Setup-<version>.exe`: the game's installer, in the menus' look. Portable (no uninstaller,
  nothing in the registry); it asks for the player's disc and runs `am_import.exe`, which copies the 514 game files
  and checks each against `tools/installer/manifest.h` (paths, sizes and SHA-256s only). Pointed at a folder that
  already has the game, it updates or repairs the program files without asking for the disc.
- `AutoModellista-Recomp-v<version>-Windows-x64.zip`: the portable release, with `recomplauncher.json` on top
  (RecompLauncher's Easy Setup from the disc, `am_import --prepare` as the setup step, the settings, saves and logs).
  Launchers without a setup step (Decomp Buddy) start `automodellista_recomp.exe`, or `am_import.exe` with no
  arguments, which starts it: finding no game files, the game runs `am_import --first-run`, which asks for the disc
  and prepares the `game` folder as `--prepare` does.
- `AutoModellista-Recomp-HiRes-Textures-<n>-Setup.exe`: the texture add-on.

The Linux release comes from `scripts/linux/appimage/build_appimage.sh` (after `jammy_build.sh`), with the version from
`src/am_version.h`: `AutoModellista-Recomp-<version>-x86_64.AppImage` with its `.zsync` (the AppImage's update
information points at it, so release both), and `AutoModellista-Recomp-v<version>-Linux-x64.tar.gz`, the same folder
for RecompLauncher.

The Android release comes from `android/build_apk.sh` with the release key (`KEYSTORE`, `KEYSTORE_PASS`, `KEY_ALIAS`; the
key is never in this repo): `AutoModellista-Recomp-<version>-Android.apk`. Without one it makes a debug-signed app, which a
release cannot update.

The texture pack's download parts come from `py -3 tools\installer\build_texture_pack.py --revision <n>` (7z parts
under 2 GB, in `out\texture-release`); they go on the `textures-<n>` release, and both installers also use parts
placed beside them. Android has a pack of its own (ASTC, about 510 MB): `tools/textures/make_android_pack.py` converts
the PC pack and `py -3 tools\installer\build_android_pack.py <folder> --revision <n>` makes `texture-android-01.bin` for
the same release and `android/app/assets/texture_pack.txt`, the pins the app checks it with. `tools\media\make_icon.py` draws the icon (`assets\icon.ico`) and
`tools\media\make_store_assets.py` the release's image pack (logo, covers, backdrop, screenshots). The version is in
`src\am_version.h`. The game never updates itself; RecompLauncher or the next Setup does.

After publishing a release, tell Decomp Buddy so it picks the new version up at once instead of at its daily check
(it sends only the project's link):

```powershell
curl.exe -fsS -X POST https://tanookistudios.com/api/decomp-ping -d "repo=https://github.com/dalves408/automodellista-recomp"
```

`.decompbuddy.json` holds the Decomp Buddy listing's own words (title, description, picture, install notes).

## License

Auto Modellista Recomp is free software: you can redistribute it and/or modify it under the terms of the
[GNU General Public License v3](LICENSE) as published by the Free Software Foundation. It is distributed in the hope
that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
FOR A PARTICULAR PURPOSE.

Copyright (C) 2026 dalves408 and contributors.

The license covers this project's own work: its source, patches, tools, translations and images. *Auto Modellista*
itself, its code and its data, belong to Capcom; none of it is in this repository, and you supply them from your own
disc. The project builds on MIT- and zlib-licensed work (the xboxrecomp toolkit, apexJCL's widescreen work, SDL3,
SMAA), whose notices are in [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md).

## Layout

```
src/main.c               host entry: config, env defaults, crash handler, boot
src/recomp_manual.c      runtime glue (cli/sti as IRQL, unimplemented-op trap)
src/am_overrides.c       native replacements for generated functions
src/d3d11_backend.c      GPU renderer (toolkit back-end slot)
src/am_profiler.c        sampling profiler (and AM_HITCH_PROFILE)
src/am_smaa.c            AM_AA=smaa: SMAA on the presented frame
src/am_texpack.c         hi-res texture packs (textures\ next to the exe)
src/am_border.c          borders: pictures in the black spaces beside the game (borders\ next to the exe)
tools/borders/           the borders that come with the game, what draws them, and the how-to
src/am_texjob.c          the settings' TEXTURES page: downloads and installs the pack
src/am_texdump.c         AM_TEX_DUMP: every texture the game shows, as PNGs
src/am_music.c           custom music: the music folder's songs in the game's music archive
src/am_music_title.c     custom music: the player's song names on the select BGM screen
tools/textures/          extract every texture from the disc, make pack files
src/am_overlay.c         Esc and F1 menus over the game, pause, keyboard play
src/am_menu.c            the settings pages (shared by the F1 menu and Config.exe)
src/am_ui.c              drawing in the game's menu style (shared)
src/am_account.c         Insignia account recovery through the game's own XOnline (AM_ACCT)
src/am_version.h         the release version (version resources, the log's [BUILD] line)
tools/installer/         am_import, the texture downloader, the Inno Setup scripts, build_release.py
tools/media/             the icon and the release image pack
src/am_config.c          settings and key bindings in automodellista.ini (shared)
src/am_lang.c            the menus' text in the picked language (shared)
src/am_lang_game.c       the game's text in Portuguese (tools/lang/pt-BR.json)
src/am_typing.c          typing names into the game with a keyboard
src/am_autosave.c        unsaved progress, auto-save
src/am_lan.c             System Link: sign-in, names, sessions on the LAN (docs/system-link.md)
src/am_netmenu.c         the main menu's network level and its help
tools/lang/              the menus' translations, the Portuguese text and its tools
src/config_main.c        Config.exe
src/recomp/gen/          GENERATED by regen.ps1 - never edit
config/seed_functions.json  indirect-call targets the analysis misses
patches/                 changes to the toolkit
external/xboxrecomp      toolkit submodule
external/SDL3            SDL3 3.4.20 SDK (headers, x64 import lib, DLL; zlib license)
external/smaa            SMAA shader and lookup textures (iryoku/smaa; MIT license, LICENSE.txt)
external/dr_libs, stb    audio decoders for custom music (public domain or MIT-0)
docs/NOTES.md            engineering notes
docs/ROADMAP.md          what's next
docs/reference/          widescreen/HUD research notes
game_files/ work/        your disc / analysis output (gitignored)
```
