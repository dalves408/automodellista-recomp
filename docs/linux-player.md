# Auto Modellista Recomp for Linux and Steam Deck

A native Linux x86-64 build: Vulkan rendering (Vulkan 1.3, or 1.1 on older GPUs) and SDL3 for the window, pads,
wheels, keyboard and sound. It has the same features and settings as the Windows build.

You need your own copy of the game disc (Auto Modellista, USA), as an Xbox disc image (`.iso` / `.xiso`) or the
disc's files in a folder.

## Requirements

- A 64-bit x86 PC or a Steam Deck, with a Vulkan driver (Mesa RADV, ANV or NVIDIA).
- A Linux from 2022 or newer (glibc 2.35+: SteamOS, Ubuntu 22.04+, Fedora, Arch, Nobara, Bazzite...). Nothing else
  needs to be installed: the AppImage brings SDL3, 7-Zip and its own Python for the Setup window.

## Install

1. Download `AutoModellista-Recomp-<version>-x86_64.AppImage` from the
   [releases](https://github.com/dalves408/automodellista-recomp/releases), make it executable (file properties, or
   `chmod +x AutoModellista-Recomp-*.AppImage`) and open it.
2. Its **Setup** window asks for a folder (the default is `~/Games/Auto Modellista Recomp`) and your disc image or
   folder (one next to the AppImage is found on its own). It copies the game's files into `game/` and checks every
   one, puts a copy of the AppImage in the folder as `AutoModellista-Recomp.AppImage`, and can add **Auto
   Modellista**, its **Config** and **Insignia Setup** to the application menu, add the game to Steam and install
   the hi-res texture pack.
3. Start **Auto Modellista** from the application menu, or the AppImage in the game folder.

Opening the AppImage in the game folder plays; opening it anywhere else, or with `--setup`, opens Setup again (to
repair the files or add the texture pack). Other options: `--config`, `--insignia`, and
`--install <folder> --iso <disc> [--textures] [--no-menu]` to install from a terminal without a window. `-h` lists
them.

Without FUSE (some containers) run it with `APPIMAGE_EXTRACT_AND_RUN=1`, or unpack the
`AutoModellista-Recomp-v<version>-Linux-x64.tar.gz` release and run its `AppRun` the same way.

### Steam Deck

1. Switch to **Desktop Mode**, put the disc image on the Deck or a microSD card (next to the AppImage is easiest),
   and open the AppImage from Dolphin.
2. Setup ticks **Add to Steam** on a Deck; Steam closes for a moment and starts again to show it.
3. Back in Gaming Mode the game is in your library under Non-Steam. The Deck's controls work as an Xbox pad; the
   default Steam Input "Gamepad" layout is right. Press **View + Menu** (BACK + START) for the settings menu.
4. The game, Config and Setup Insignia also work in Desktop Mode. There Steam's desktop layout turns controller
   presses into keys as well (A Enter, B Escape, the D-pad the arrow keys); on a Deck those copies are dropped, so
   menus do not skip and B does not ask to quit. A keyboard or mouse still works. `AM_DECK_KEYS=1` turns this off.

### RecompLauncher

[RecompLauncher](https://recomplauncher.com) installs the Linux build too: drop in your disc image and press Play.
It keeps the game, settings and saves in its own folder for the game, and updates it itself.

## Settings

- **F1** (or BACK + START on a pad; on a touchscreen, tap the screen and then the gear in the top right corner) in the game: the settings menu (video, controls, music). **Esc**: quit.
- **Auto Modellista Config** (or the AppImage with `--config`): the same menu before starting the game, with a play
  button.
- Everything is stored in `automodellista.ini` next to the game, exactly as on Windows; the two builds read the
  same file.
- Fullscreen is the default; Alt+Enter switches between fullscreen and a window.

## Hi-res texture pack

Tick it in Setup, or add it later from the settings' **textures** page (F1 in the game, or the Settings menu entry / the
AppImage with `--config`); this is also the way for a RecompLauncher install. It downloads the pack (about 700 MB; 4054
textures, 2.1 GB unpacked), checks it and puts it in `textures/`. Stop it or lose the connection and the next try
resumes the download; with the previous revision installed only the update (about 285 MB) is fetched. Texture parts placed
next to the AppImage are used instead of downloading. Hi-res textures can be turned off in Config.

## Custom music

Put songs in the `music` folder; see `music/README.md` for the names (the same as on Windows).

## System link and Xbox Live (Insignia)

- **System link** plays with other copies of this port (Windows or Linux) on the same network, and over Tailscale
  when it is installed (`tailscale` on the PATH). Add players the broadcast doesn't reach in `automodellista.ini`:
  `[network]` `peers=host1,host2`.
- Your firewall must let UDP port **30740** in. Fedora, Nobara and Bazzite (firewalld):
  `sudo firewall-cmd --permanent --add-port=30740/udp && sudo firewall-cmd --reload`.
  Ubuntu with ufw: `sudo ufw allow 30740/udp`. SteamOS has no firewall by default.
- **Xbox Live on Insignia** needs your own console's identity: run **Auto Modellista Insignia Setup**
  (or the AppImage with `--insignia`, or the settings menu's **xbox live** page), as on Windows. An identity already set up on Windows can be copied instead: the
  `SaveData/Identity` folder and `SaveData/DiskConfig.bin`.

## Files

| Path | What |
|---|---|
| `AutoModellista-Recomp.AppImage` | the program: the game, Config, Insignia Setup and Setup |
| `game/` | the game's files, from your disc |
| `SaveData/` | saves, `Identity/`, `DiskConfig.bin`, `logs/`, `Downloads/` (texture pack parts) |
| `textures/` | the hi-res texture pack |
| `music/` | your songs |
| `borders/` | pictures for the black spaces beside the game, yours too (`borders/README.txt`) |
| `automodellista.ini` | settings |

If the folder is not writable the saves go to `~/.local/share/automodellista-recomp`. Saves are the same format on
Windows and Linux and can be copied between them.

## Problems

- The newest logs are in `SaveData/logs/`; attach the latest one to a bug report.
- "No Vulkan device": install your distribution's Vulkan driver (`mesa-vulkan-drivers` / `vulkan-radeon` /
  `vulkan-intel`). On a laptop with two GPUs the dedicated one is used; `AM_VK_DEVICE=<n>` picks another.
- No sound: the game uses SDL3's default output (PipeWire or PulseAudio).
