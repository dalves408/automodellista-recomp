# Auto Modellista Recomp for Linux and Steam Deck

A native Linux x86-64 build: Vulkan rendering (Vulkan 1.3, or 1.1 on older GPUs) and SDL3 for the window, pads,
wheels, keyboard and sound. It has the same features and settings as the Windows build.

You need your own copy of the game disc (Auto Modellista, USA), as an Xbox disc image (`.iso` / `.xiso`) or the
disc's files in a folder.

## Requirements

- A 64-bit x86 PC or a Steam Deck, with a Vulkan driver (Mesa RADV, ANV or NVIDIA).
- glibc 2.39 or newer (SteamOS 3.6+, Ubuntu 24.04+, Fedora 40+, Arch, Nobara, Bazzite...).
- For setup: `curl` and `7z` or `bsdtar` (texture pack), `kdialog` or `zenity` (the disc picker; both optional).

## Install

1. Unpack the archive anywhere you can write to, for example `~/Games/`:
   `tar xf automodellista-recomp-<version>-linux-x86_64.tar.gz`
2. In the new folder run `./setup.sh` (or `./setup.sh /path/to/disc.iso`). It copies the game's files from your
   disc into `game/` (every file is checked), adds **Auto Modellista** and **Auto Modellista Config** to the
   application menu, and offers the hi-res texture pack.
3. Start **Auto Modellista** from the application menu, or `./automodellista_recomp` in the folder.

### Steam Deck

1. Switch to **Desktop Mode**, unpack the archive (for example into `~/Games/`), open the folder in Dolphin and run
   `setup.sh` (right-click, Run in Konsole). Put the disc image on the Deck or a microSD card first.
2. In the application menu, right-click **Auto Modellista** and choose **Add to Steam**.
3. Back in Gaming Mode the game is in your library under Non-Steam. The Deck's controls work as an Xbox pad; the
   default Steam Input "Gamepad" layout is right. Press **View + Menu** (BACK + START) for the settings menu.
4. The game, Config and Setup Insignia also work in Desktop Mode. There Steam's desktop layout turns controller
   presses into keys as well (A Enter, B Escape, the D-pad the arrow keys); on a Deck those copies are dropped, so
   menus do not skip and B does not ask to quit. A keyboard or mouse still works. `AM_DECK_KEYS=1` turns this off.

## Settings

- **F1** (or BACK + START on a pad) in the game: the settings menu (video, controls, music). **Esc**: quit.
- **Auto Modellista Config** (`./automodellista_config`): the same menu before starting the game, with a play
  button.
- Everything is stored in `automodellista.ini` next to the game, exactly as on Windows; the two builds read the
  same file.
- Fullscreen is the default; Alt+Enter switches between fullscreen and a window.

## Hi-res texture pack

`./install-textures.sh` downloads the pack (about 770 MB; 4054 textures, 2.1 GB unpacked), checks it and puts it
in `textures/`. Run it again after an interruption: the download resumes. When the previous revision is installed
it fetches only the small update. `--repair` reinstalls. Hi-res textures can be turned off in Config.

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
  (`./setup_insignia`), as on Windows. An identity already set up on Windows can be copied instead: the
  `SaveData/Identity` folder and `SaveData/DiskConfig.bin`.

## Files

| Path | What |
|---|---|
| `game/` | the game's files, from your disc |
| `SaveData/` | saves, `Identity/`, `DiskConfig.bin`, `logs/`, `Downloads/` (texture pack parts) |
| `textures/` | the hi-res texture pack |
| `music/` | your songs |
| `automodellista.ini` | settings |

If the folder is not writable the saves go to `~/.local/share/automodellista-recomp`. Saves are the same format on
Windows and Linux and can be copied between them.

## Problems

- The newest logs are in `SaveData/logs/`; attach the latest one to a bug report.
- "No Vulkan device": install your distribution's Vulkan driver (`mesa-vulkan-drivers` / `vulkan-radeon` /
  `vulkan-intel`). On a laptop with two GPUs the dedicated one is used; `AM_VK_DEVICE=<n>` picks another.
- No sound: the game uses SDL3's default output (PipeWire or PulseAudio).
