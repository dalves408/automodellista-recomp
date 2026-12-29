# Linux and Steam Deck build

Branch `linux-port`. Goal: a native Linux x86-64 build that runs on the Steam Deck (SteamOS) and desktop Linux,
using **SDL3** for windows, input and audio and **Vulkan** for rendering.

## Approach

The Windows build renders with Direct3D 11 (`src/d3d11_backend.c`, `src/am_smaa.c`). Linux gets a **Vulkan renderer
of our own**, targeting **Vulkan 1.3 with a fallback to 1.1**:

- `src/vk/am_vk.c` is the core: instance, device, swap chain on an SDL3 window, frames in flight, deferred frees,
  barriers and passes. On a device with Vulkan 1.3 (dynamic rendering and synchronization2) it renders with
  `vkCmdBeginRendering` and `vkCmdPipelineBarrier2`; otherwise with render passes and framebuffers (cached) and
  `vkCmdPipelineBarrier`. The rest of the renderer calls `am_vk_begin_pass` / `am_vk_barrier` and doesn't care
  which runs. `AM_VK_API=1.1` forces the 1.1 path for testing; `AM_VK_VALIDATE=1` turns on the validation layer.
- Vulkan is loaded at run time through SDL3 with **volk** (`external/volk`, headers from `external/Vulkan-Headers`).
- Shaders stay HLSL: the generators the D3D11 back end uses (register combiners, NV2A vertex programs, SMAA)
  are compiled to SPIR-V at run time by **glslang** (`external/glslang`, HLSL front end), in `src/vk/am_vk_shader.c`.
  Bindings: `b#` -> binding #, `t#` -> 16 + #, `s#` -> 32 + #, set 0; clip-space y is flipped in the vertex stage.
- `src/vk/am_d3d11vk.c` implements the subset of Direct3D 11 that `src/d3d11_backend.c` and `src/am_smaa.c` use
  (devices, buffers, textures, views, states, shaders, draws, Present) on that core, behind the shim headers in
  `src/linux/include` (`d3d11.h`, `windows.h`...). The back end itself is shared with Windows, unchanged in what it
  draws.
- The menus (`am_overlay.c`, `am_menu.c`, `am_ui.c`) draw with GDI calls; `src/linux/am_gdi.c` implements those on
  a 32-bit DIB (shapes, regions, pens, fonts through stb_truetype and fontconfig), and the overlay goes over the
  frame as a texture.

`tools/vk_smoke` checks the core on a machine: it draws with a depth buffer through an HLSL shader, presents, and
reads a pixel back. It passes on both paths on an AMD Radeon 680M (Windows, Vulkan 1.4) and on llvmpipe (WSL,
Vulkan 1.4), and runs clean under the validation layer.

The recompiled game code (`src/recomp/gen`) is plain C and builds with GCC/Clang. The xboxrecomp toolkit already
supports POSIX hosts: `src/platform/win32_compat.c` implements the Win32 calls it uses (threads, events, SRW locks,
critical sections, VirtualAlloc, files) on pthreads/mmap.

## Pieces and status

| Piece | Windows | Linux | Status |
|---|---|---|---|
| Toolkit runtime (kernel, memory, threads) | Win32 | toolkit's POSIX layer, `patches/xboxrecomp-zzzzzzzzz-linux-sdl3.patch` | works |
| Generated code `src/recomp/gen` | MSVC | GCC, unchanged | works |
| Renderer `d3d11_backend.c`, SMAA | D3D11 | D3D11 subset on Vulkan (`src/vk`), 1.3 and 1.1 paths | works, 60 fps (AMD, Intel) |
| Window, keys, pads, wheel, sound | SDL3 / Win32 | SDL3 | works |
| F1/Esc menus, keyboard play | GDI in a layered window | `am_gdi.c`, drawn over the frame | works |
| Custom music `am_music.c` | Win32 files | `src/linux/am_wide.c` (wide file calls), toolkit file remap on POSIX | works |
| Texture packs and `AM_TEX_DUMP` | WIC | stb_image / stb_image_write (`src/linux/am_stb.c`) | works |
| NIC, system link, Insignia NAT | Winsock | BSD sockets (`net_compat.h`), NIC trap through the POSIX fault handler | works (link frames both ways) |
| Config | `config_main.c` (Win32) | `src/linux/config_linux.c` (SDL3) | works |
| Importer | `am_import.c` | `tools/installer/am_import_posix.c` (command line; `setup.sh` asks for the disc) | works |
| Texture download | `texture_download.c` + Inno Setup | `scripts/linux/install-textures.sh` | works |
| Insignia setup | `insignia_setup.c` (Win32) | `tools/insignia_setup/insignia_setup_linux.c` (SDL3) | identity and accounts work with made-up console data; no real sign-in tried |
| Crash names (dbghelp), profiler, hitch log | Windows | left out | - |

A fix in the toolkit found here helps every POSIX host: a waiter could miss a `SetEvent`/`PulseEvent` that came
between its check and its wait (the event's generation count now catches it); the game ran at 23 fps until then.

## Packaging

`scripts/linux/package.sh <build dir>` makes `out/automodellista-recomp-<version>-linux-x86_64.tar.gz`: the game,
Config, the importer, Insignia setup, the build's `libSDL3.so.0` (the binaries look beside themselves first), the
setup and texture scripts and `docs/linux-player.md` as the README. Players run `setup.sh` (game files, menu
entries, texture pack). Build on a system with glibc no newer than the oldest one to support (Ubuntu 24.04:
glibc 2.39, which SteamOS 3.6+ has).

## Building (WSL Ubuntu 24.04 or any recent distro)

```bash
sudo apt install build-essential cmake ninja-build meson pkg-config git glslang-tools libvulkan-dev \
  vulkan-validationlayers \
  libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev libxss-dev libxkbcommon-dev \
  libwayland-dev wayland-protocols libegl1-mesa-dev libasound2-dev libpulse-dev libpipewire-0.3-dev \
  libudev-dev libdbus-1-dev libdrm-dev libgbm-dev
scripts/linux/build-deps.sh          # SDL3 3.4.22 into ~/amdeps/prefix
git submodule update --init         # Vulkan-Headers, volk, glslang (SDK 1.4.370.0), xboxrecomp
scripts/apply-patches.sh             # the toolkit patches
# the game, Config and the importer:
cmake -S . -B build-linux -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=$HOME/amdeps/prefix
ninja -C build-linux
scripts/linux/package.sh build-linux
# the toolkit alone, as a check:
cmake -S external/xboxrecomp -B ~/amr/tk -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_PREFIX_PATH=$HOME/amdeps/prefix -DXBOXRECOMP_BUILD_D3D8=OFF
ninja -C ~/amr/tk
# the Vulkan core, as a check (AM_VK_API=1.1 for the fallback path):
cmake -S tools/vk_smoke -B ~/amr/vk -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=$HOME/amdeps/prefix
ninja -C ~/amr/vk && ~/amr/vk/vk_smoke
```

`src/recomp/gen` comes from `scripts/regen.ps1` (Windows) and is not in git; copy or link it in.

## Steam Deck

SteamOS is Arch-based; the archive runs on it as built on Ubuntu 24.04, with SDL3 shipped next to the binary
(RPATH `$ORIGIN`). Controls come through SDL3, which reads the Deck's built-in controller. Players' steps are in
`docs/linux-player.md`.
