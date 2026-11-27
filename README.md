# Auto Modellista: static recompilation for Windows

A native Windows x64 build of Capcom's *Auto Modellista* (Xbox, 2003, title
0x4343000E), recompiled from the original `default.xbe` with the
[xboxrecomp](https://github.com/sp00nznet/xboxrecomp) toolkit.

This combines two earlier projects:

- **Project B**, `Auto-Modellista-Recompilation-main`, is the base: upstream
  toolkit + patch, D3D11 renderer, cli/sti IRQL fix, CRT sqrt override,
  profiler, .ini config and save folder, and tuned runtime defaults.
- **Project A**, `automodellista-recomp-main`, contributes the seed
  annotations (the `observed` flags), the root-cause notes (the narrow
  mul/div lifter bug, CRI ADX scheduling, the Xbox Live exit) and the
  widescreen/HUD research. That research is in `docs/reference/`, waiting to
  be ported.

`docs/NOTES.md` covers what was learned and why each setting exists.
No game data is in this repo: you supply your own disc.

## Requirements

- Windows 10/11 x64, Visual Studio 2022 (Build Tools is enough) with the C++ workload
- CMake 3.20+, Git
- Python 3.10+ (the pipeline installs `capstone` into a local `.venv`)
- [extract-xiso](https://github.com/XboxDev/extract-xiso)
- Your own Auto Modellista disc image. The NTSC-U/J release, Redump CRC d5b510ed, is the one tested.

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
2. `apply-patches.ps1` applies this game's toolkit patch. It's safe to re-run.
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

Logs go to `work\run_out.log` and `work\run_err.log`. Useful flags:

- `-Cpu`: software renderer
- `-Watchdog 120`: kill after 120 s and dump the guest stack
- `-Profile`: hot-function report every 10 s

### Widescreen

The game runs at **16:9 by default**. For another aspect:

```powershell
.\scripts\run.ps1 -Aspect 4:3
```

or put `AM_ASPECT=4:3` (or `16:10`, `21:9`, a ratio) under `[settings]` in
`automodellista.ini` next to the exe. `4:3` is the original Xbox picture. This is Hor+: the game keeps its height
of view and shows more track at the sides instead of stretching. Menus,
movies and other 2D stay 4:3 in the middle, and the race HUD (position,
times, lap count, course map) moves out to the screen edges. `AM_HUD=0` keeps
the HUD in the middle, and `AM_HUD_MARGIN=<px>` pulls it in from the edges.
Known limits: the tachometer and speed are a 3D model and stay beside the
middle, and scenery the game culls by its own 4:3 view can appear late at
the far sides. Ported from
[apexJCL/automodellista-recomp](https://github.com/apexJCL/automodellista-recomp).

### Xbox Live (Insignia) and system link

The game's own Xbox Live code runs against an emulated network card, so it
can sign in to [Insignia](https://insignia.live), the Xbox Live revival, and
play system link over your LAN. Insignia lists Auto Modellista (CC-014).

**Setting up Xbox Live.** Insignia knows a console by its own identity, so you
bring your own console's. Nothing is built in or invented. Run
`Setup Insignia.exe`, which sits next to the game:
- **Import from another install...** takes a profile another recompiled port
  already set up, such as Halo 2's or Counter-Strike's `SaveData` folder with
  `Identity\` and `DiskConfig.bin`. Or do it by hand:
  1. your console's `eeprom.bin`
  2. your console's BIOS and MCPX boot ROM, which prove the EEPROM is a real
     console's (they're read, not kept)
  3. its hard-drive key, typed in or from `hddinfo.txt`
  4. your account, from a dump of your console's drive, a raw drive image or
     an xemu drive (`.qcow2`)
- Nothing is saved, and the game sends nothing to Insignia, until the
  identity is verified. The game then reads it from `SaveData\Identity\` and
  the account from `SaveData\DiskConfig.bin`.
- One console identity may be online in one place at a time, so don't sign
  in here and on another port or xemu with the same identity at once.
- **If the sign-in is refused** ("cannot connect", `KDC_ERR_POLICY` in the log),
  the account record is stale. Run "Recover from Insignia" in another port's
  Insignia Setup (Halo 2's works), then import that install again here. A
  recovered record is signed with your console's hard-drive key, so it carries
  over between games. Recovery inside this game isn't available yet.
- Saves made before your title keys were added won't load afterwards ("Unable
  to load"): they were signed with the default key.

**System link** works between copies of this port on your LAN with no setup.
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

## Layout

```
src/main.c               host entry: config, env defaults, crash handler, boot
src/recomp_manual.c      runtime glue (cli/sti as IRQL, unimplemented-op trap)
src/am_overrides.c       native replacements for generated functions
src/d3d11_backend.c      GPU renderer (toolkit back-end slot)
src/am_profiler.c        sampling profiler
src/recomp/gen/          GENERATED by regen.ps1 - never edit
config/seed_functions.json  indirect-call targets the analysis misses
patches/                 changes to the toolkit
external/xboxrecomp      toolkit submodule
external/SDL3            SDL3 3.4.20 SDK (headers, x64 import lib, DLL; zlib license)
docs/NOTES.md            engineering notes
docs/ROADMAP.md          what's next
docs/reference/          Project A's widescreen/HUD work, for porting
game_files/ work/        your disc / analysis output (gitignored)
```
