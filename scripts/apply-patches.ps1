# Applies this project's changes to the xboxrecomp submodule, every
# patches\*.patch in name order:
#   xboxrecomp-automodellista.patch  D3D11 back-end interface, vertex cache, MMIO counter
#   xboxrecomp-sdl3-input.patch      controllers through SDL3 (XBOX_INPUT_SDL3)
#   xboxrecomp-vdisk.patch           hard disk's raw partitions emulated in memory (no PartitionN.img)
#   xboxrecomp-xboxlive.patch        Xbox Live (Insignia) and system link: NIC, router, console identity
#                                    (CounterStrikeXB 0020-0041 + Halo2-Insig's router and identity)
#   xboxrecomp-z-performance.patch   KickOff answered mid-segment, vertex programs to the back end,
#                                    --direct-mmio, cached getenv, faster HRTF, D3D's software
#                                    method 5 (CounterStrikeXB 0023), RECOMP_VBLANK_HZ,
#                                    exit hook and timer thread id for frame pacing,
#                                    vblank hold and idle hook for the F1 menu's pause
#                                    (docs/PERFORMANCE.md)
#   xboxrecomp-zz-lan.patch          System Link: the NIC's frame hook for session announcements, the
#                                    RECOMP_NET_TRACE frame dump, xbox_PadPress (docs/system-link.md)
#   xboxrecomp-zzz-language.patch    the console language from RECOMP_XC_LANGUAGE (AM_LANGUAGE)
#   xboxrecomp-zzzz-ring-wrap.patch  the pushbuffer ring's wrap followed by its JUMP, and a method
#                                    cut by a kick finished in the next segment (RECOMP_PB_WRAP=0:
#                                    the old walk)
#   xboxrecomp-zzzzz-pad-hidden.patch  first-controller buttons the game never sees (g_xbox_pad_hidden:
#                                    the capture keeps RB)
#   xboxrecomp-zzzzzz-wheel.patch    racing wheels: g_sdl3pad_skip keeps a wheel out of the pad layer,
#                                    g_xbox_input_extra / g_xbox_rumble_extra merge it into the first
#                                    controller and pass the game's rumble on (src/am_wheel.c,
#                                    docs/wheels.md)
#   xboxrecomp-zzzzzzz-texq.patch    projected texture coordinates (s/q, t/q) on the CPU vertex path
#                                    (the GPU path divides per pixel in src/am_vsh_hlsl.c)
#   xboxrecomp-zzzzzzzz-file-remap.patch  xbox_FileRemap: a file shown to the game put together from
#                                    pieces of other files (custom music, src/am_music.c); named to
#                                    apply last
#   xboxrecomp-zzzzzzzzzz-pad-mark.patch  a pad's own buttons marked, so its triggers can be the pedals
#                                    (g_xbox_pad_mark, src/am_triggers.c)
#   xboxrecomp-zzzzzzzzzzz-pads-before-usb.patch  the host's pads opened before the title runs, and atomic
#                                    HcInterruptStatus (the rare hang at the start on Linux); applies last
#   xboxrecomp-zzzzzzzzzzzzzzzzz-speed.patch  less work on slow phones; xchg with memory as one exchange
#   xboxrecomp-zzzzzzzzzzzzzzzz-gyro.patch  a hook to read a controller's motion sensors (src/am_gyro.c)
#   xboxrecomp-zzzzzzzzzzzzzzz-insignia.patch  the console identity checked and DiskConfig.bin used on Linux and Android
#                                    too, a freeze after a handle is closed, an empty search's answer
# Run once after cloning / `git submodule update --init`. Safe to re-run:
# each patch is skipped if already applied.
#
# Native git writes to stderr on the expected "not applied yet" check; Windows
# PowerShell 5.1 turns that into a terminating error under "Stop", so native
# calls run with "Continue" and are judged by $LASTEXITCODE only.
$ErrorActionPreference = "Continue"
$root = Split-Path -Parent $PSScriptRoot
$sub  = Join-Path $root "external\xboxrecomp"
foreach ($p in Get-ChildItem (Join-Path $root "patches") -Filter *.patch | Sort-Object Name) {
    git -C $sub apply --reverse --check $p.FullName 2>$null
    if ($LASTEXITCODE -eq 0) { Write-Host "$($p.Name): already applied."; continue }
    git -C $sub apply --whitespace=nowarn $p.FullName
    if ($LASTEXITCODE -ne 0) { Write-Error "$($p.Name) failed to apply (is the submodule at the pinned commit 3eb5746?)"; exit 1 }
    Write-Host "$($p.Name): applied."
}
