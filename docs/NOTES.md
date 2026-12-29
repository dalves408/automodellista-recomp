# Auto Modellista: engineering notes

Merged from the two earlier ports:

- **Project A**: `automodellista-recomp-main`, built with the `xbr` CLI on a
  private xboxrecomp fork (recomp_env table, mod API). Not buildable here.
  Its research is kept in `docs/reference/automodellista-recomp-main/`.
- **Project B**: `Auto-Modellista-Recompilation-main`, built on upstream
  xboxrecomp plus `patches/xboxrecomp-automodellista.patch`. It is the code
  base of this project.

## The disc

| | |
|---|---|
| Release | Auto Modellista (USA, Japan) (En,Ja,Fr,De,Es,It), Redump CRC d5b510ed |
| Title ID | 0x4343000E (Capcom) |
| XDK | 5558 (D3D8, D3DX8, XGRAPHC, DSOUND, XONLINES, XVOICE) |
| default.xbe | MD5 6d507f7c5775255f15be51f8b87545cd, 4.2 MB, 20 sections |
| Base / entry | 0x00010000 / 0x0017A750 (retail XOR decoded) |
| Kernel imports | 183 (all bridged by the toolkit) |
| Middleware | CRI Sofdec/ADX (PSGSFD* sections), DOLBY, XPP (USB) |

## Toolkit pin

`external/xboxrecomp` is upstream `sp00nznet/xboxrecomp` at **3eb5746**
(2026-11-20, inside v0.18.0), the base `patches/xboxrecomp-automodellista.patch`
was written against. The patch adds:

- D3D11 back-end interface: clip origin and clear rect on `Nv2aSurface`, P8
  palette on `Nv2aTexture`, per-vertex fog, the register-combiner program
  (`Nv2aBackendCombiner`) on each batch
- a post-transform vertex cache in the vertex-shader interpreter
- an MMIO fault counter in `xbox_memory_layout.c`
- the 2-second `[KERNEL] summary` turned off unless `RECOMP_KERNEL_SUMMARY=1`
  (it caused an audio underrun and visible hitch every time)

`patches/xboxrecomp-sdl3-input.patch` (ported from the local
`xboxrecomp-sdl3-base` toolkit) adds `XBOX_INPUT_SDL3`: `src/input/sdl3_pad.c`
implements `XInputGetState`/`SetState`/`GetCapabilities` with SDL3's gamepad
API, and `xinput_device.c` swaps those three names for it. Everything above
the three calls stays the same: the mapper, deadzones, `RECOMP_PAD_*`, the
keyboard merge, and the USB pad model this game reads through
(`RECOMP_USB=1` → `usb_gamepad.c` → `xbox_InputGetState`, rumble via `ohci.c`).
SDL runs only its gamepad subsystem with events off, and pads are polled at
most every 0.5 ms and rescanned every 250 ms. They still read while the
window is in the background.

`patches/xboxrecomp-vdisk.patch` emulates the hard disk's raw devices in
memory. It's CounterStrikeXB's patches 0032 + 0033, the same approach as
Halo 2 perf6 and RoboTech. `\Device\Harddisk0\Partition0-5` are sparse 4 KB
pages in `src/kernel/kernel_vdisk.c`, read as zeroes until written. The
partition table is built in, and cache partitions start unformatted every
run. Files on the partitions are unaffected: path rules put them in host
folders (UDATA, TDATA, TitleCache). The only device data that outlives the
process is the config area, sectors 8-23 (network settings, machine and
user accounts), kept in `DiskConfig.bin` (or `RECOMP_DISK_CONFIG=<path>`)
and written only when the title changes it. Existing `PartitionN.img` files
are migrated once and deleted; blank config sectors produce no file (a
local change on top of CS's version). This game opens Partition0 (table)
and Partition5 (Z: cache) and boots without Halo 2's extra FATX seeding or
`CacheHeaderN.bin`/`CacheDB.bin`.

Toolkit fixes this game depends on, all upstream before 3eb5746:

- narrow 8/16-bit `mul`/`imul` (#277) and `div`/`idiv` (#315). Without
  them the menu auto-repeat (`sub_00109670`, `imul bl` at 0x1096A5 reading
  DL back) saw a zero delay and every menu cursor scrolled by itself.
  Project A diagnosed this.

Moving the pin: check out the new commit, run `scripts/apply-patches.ps1`,
and fix any rejects before regenerating.

## Seeds (`config/seed_functions.json`)

Indirect-call targets the analysis misses. Both projects found the first six;
the rest came from crash reports and from comparing every code address the
game stores (immediates and data tables) with the dispatch table: the car paint
page (0x00085330) and the replay theater (0x000A2A90) among them. Most are marked `"observed": true` (Project A's form), which lets
0x001F0E2D, a start that lies inside `sub_001F0E23`, past the
disassembler's mid-instruction guard. Each entry's note says where it was
seen failing.

## Hand-written code

- `src/am_overrides.c`: functions that replace generated ones (passed to
  the recompiler with `--exclude-manual`, so callers and the dispatch table
  reach these). `sub_001EEB84`, the CRT `sqrt`, computed natively: the
  original's negative-argument error path crashed the attract demo.
- `src/recomp_manual.c`: runtime glue. `cli`/`sti` raise and restore the
  thread to HIGH_LEVEL IRQL, so the OHCI model's ISR can't run mid-edit of
  the XPP driver's transfer lists (fixes a startup crash in `sub_002B9F67`
  and a 0-flip startup hang).
- `src/d3d11_backend.c`: GPU renderer in the toolkit's back-end slot;
  register combiners translated to HLSL (`AM_D3D11_COMBINERS=0` falls back to
  texture x diffuse).
- `src/am_profiler.c`: `RECOMP_PROFILE=1` sampling profiler, ~1 kHz,
  report every 10 s, symbols from the Release PDB.

## Runtime settings (defaults in `src/main.c`)

Applied when the variable isn't already set; `automodellista.ini` next to the
exe (`[settings]`) or the environment overrides them.

| Variable | Default | Why |
|---|---|---|
| AM_D3D11 | 1 | GPU renderer; 0 = toolkit CPU rasteriser |
| RECOMP_STRIP_ALT_WINDING | 1 | hardware strip winding, so culling keeps every triangle |
| RECOMP_AC97_READY | 1 | otherwise DirectSoundCreate fails and engine init is skipped |
| RECOMP_VBLANK | paced | 60 Hz vblank; CRI ADX/ADXF streaming is driven by it |
| RECOMP_PB_EXEC | 1 | execute the pushbuffer so frames draw |
| RECOMP_TITLE_KEVENTS | 1 | CRI builds its own KEVENTs; without this waits fail and spin |
| RECOMP_USB | 1 | the XDK input library drives a modelled USB host, fed by XInput |
| RECOMP_CONTIG_AVOID_IMAGE | 1 | contiguous memory above the 9.5 MB image, else USB reads .data and the pad is never seen |
| RECOMP_HEAP_RECLAIM | 1 | otherwise a second race exhausts the 64 MB GPU pool |
| RECOMP_AUDIO_BUF_SAMPLES / _COUNT | 1024 / 6 | 128 ms queued, rides out APU-thread gaps (menu stutter) |
| RECOMP_GUEST_CPUS | 0 | all guest threads on one host core, like the Xbox |
| RECOMP_DISPATCH_GATE | 1 | one-CPU gate: ISRs, DPCs and `cli` sections never overlap (USB done-queue crash) |

### USB done-queue crash (fixed)

The crash was an access violation in `sub_002B9F67+0x80` on the timer
thread, which runs DPCs. The XPP driver's done-queue DPC `sub_002BA3C0` reads
`HCCA.DoneHead` (+0x84), reverses the TD chain via `NextTD` (phys + `[0x94B000]`)
and completes each TD (`sub_002BA05B` → `sub_002B9F67`). A garbage link gave
TD `0x7FFFFFFF`. With the gate off, three things could run at once that never
can on the Xbox's single CPU:
- the DPC
- the driver's ISR, run by the OHCI model on its own host thread after a
  racy "is any guest thread raised?" check
- guest code inside `cli` sections editing the same lists

Project B's `cli` override raised to HIGH_LEVEL, but `xbox_IrqlEnterInterrupt`
takes the gate only for levels ≤ DISPATCH, so it never excluded the DPC.
Fix:
- `RECOMP_DISPATCH_GATE=1` serialises ISR, DPC and DISPATCH code.
- `am_cli`/`am_sti` take and release the gate, so an ISR or DPC due during a
  `cli` section runs at the `sti`.

Measured with the gate on: about 60 fps unchanged, 0 forced or ungated USB
interrupts, longest wait for the gate 0.4 ms, no ADX errors, no APU gaps.
`RECOMP_DISPATCH_GATE=0` restores the old behaviour for A/B tests.

### Why guest threads share one core (CRI ADX)

CRI's ADX manager (`adxm_*`, 0x1AF4F0..0x1AFE10; lock `sub_001AF4F0`) keeps
its threads apart by priority and `SuspendThread` alone, and
`sub_001AF590` wakes the "mwidle" thread by raising its priority until it
clears 0x795840. With guest threads running in parallel on several cores,
that handshake races: a frozen boot, or after START "1060102: Internal
Error: adxm_goto_mwidle_border". Project B pins them to one core
(`RECOMP_GUEST_CPUS=0`). Project A's fork used a guest lock plus a
priority scheduler instead (6/6 runs passed). Don't set
`RECOMP_GUEST_LOCK=1` on this toolkit: it deadlocked at CRI thread creation.

## Known game behaviour

- **Xbox Live** on the main menu launches `d:\dashupdate.xbe` and the title
  exits through `HalReturnToFirmware(2)`. That's the stock dashboard-update
  path, not a crash. To do: hide the entry or answer it in-game.
- **Widescreen**: the game has no native 16:9 mode. Its one `XGetVideoFlags`
  caller (`sub_000F7C60`) stores 16/9 at 0x4330F4, which nothing reads, and
  every projection uses 4/3. Hor+ plus moving the HUD is the plan; see
  `docs/reference/automodellista-recomp-main/widescreen-design.md` for the
  2D library map (12 entries 0x10E180..0x10E6F0, 640x480 top-left).
- **Frame hook**: `sub_002077A0` is the XDK's `D3DDevice_Swap` (called from
  `sub_00102010` and `sub_00104A30`). It's the place for per-frame mod or
  HUD work.

## Xbox Live (Insignia) and system link

Approach (from `C:\Recomp\insignia-support`, CounterStrikeXB and Halo2-Insig):
don't reimplement Xbox Live. The title links Microsoft's XNet/XOnline;
give it a NIC, the player's console identity and the kernel calls it needs,
and it signs in by itself.

- **Toolkit** (`patches/xboxrecomp-xboxlive.patch`): CounterStrikeXB's
  patches 0020, 0027-0031, 0034, 0035, 0037, 0038 and 0041. They provide the
  MCPX NIC at 0xFEF00000, frames over UDP 30740 for system link, Tailscale
  peers, xemu/real-Xbox LAN key, a router with Insignia's DNS, XcModExp/DES
  for XNet's key exchange, ExQueryNonVolatileSetting from the EEPROM,
  RtlNtStatusToDosError facility 7, event objects and log privacy. On top go
  Halo2-Insig's newer `nvnet_nat.c/.h` (TCP relay) and `console_id.c/.h`
  (identity verified with the BIOS EEPROM key before anything reaches Live).
  The one conflict: CS's 0027 added XBOX_IRQ_NIC after an XBOX_IRQ_PGRAPH
  line (its 0023) this tree lacks, so only the NIC line was added.
- **Game** (`src/main.c`): RECOMP_NET=1 by default, `xbox_NvnetInit()`
  after OHCI. `am_net_setup()` maps `SaveData\Identity\*` and
  `automodellista.ini [network]` onto the toolkit's RECOMP_XBOX_* /
  RECOMP_NET_* variables.
- **Dashboard check** (`am_overrides.c`, `sub_0017F4F8`): the XDK check
  compares `d:\dashupdate.xbe` with `y:\xboxdash.xbe` and
  `y:\XODash\xonlinedash.xbe` and launches the updater when they're older or
  missing. That closed the game on every "Xbox Live" pick. It now reports
  current.
- **Accounts**: config sectors 8-23 of Partition0 live in
  `SaveData\DiskConfig.bin` (in-memory disk). XOnline signs each sector with
  the hard-drive key: HMAC-SHA1 over bytes 0..0x1F3, digest stored at 0x1F4
  (`RECOMP_XC_TRACE=1` says so by key name). The account records use K1/K2
  at VA 0x973E84/0x973E70 (XON_RD), found by their bytes from
  Counter-Strike's.
- **A bug of ours, fixed**: the in-memory disk's "no file for blank config
  sectors" change zeroed the config right after reading DiskConfig.bin, so
  every boot started with no accounts (the sign-in list showed only "Sign
  up"). `RECOMP_VDISK_TRACE=1` (raw accesses, config-area writes with their
  guest callers) found it: the game only ever writes sector 8 (XNet's
  network settings, from 0x0017C158).
- **Checked**: NIC up with frames and interrupts, router blocked without an
  identity, imported identity "verified against the console's BIOS", the
  imported gamertag on the game's sign-in screen. **Not checked yet**: an
  actual sign-in to Insignia, and a system link match between two copies.
- **Setup Insignia.exe** (`tools/insignia_setup/`): Halo 2's tool with a
  compatibility header, plus import from another install (`--from DIR` on the
  command line) and the game's keys made optional (they only give
  `lankey.bin`). Recover from Insignia needs a game-side port of
  CounterStrikeXB's `cs_account.c` / Halo 2's `h2_account.c` to this title's
  XOnline addresses.

### Coverage against insignia-support (2026-11-27, repo at 663765d)

Checked item by item against `docs/07-halo2.md` ("what Halo 2 needed") and
the kernel and network docs:

| # | Item | Here |
|---|---|---|
| 1 | Per-title keys (KDC_ERR_POLICY) | Loader added (`RECOMP_XBOX_TITLE_KEYS`). The keys must be derived from the player's BIOS + MCPX by Setup Insignia; another game's `titlekeys.bin` is not this game's |
| 2 | Lifter split mid-instruction (sign-in fails with no packet) | Watch for it at first sign-in: `0x80151001`, or no UDP 3074 in `[NAT]` |
| 3 | Identity verified before going online | Yes (Halo 2's `console_id.c` and router gate) |
| 4 | TCP relay | Yes |
| 5 | `XLaunchNewImage` hand-off | Not ported. No downloader on this disc; matters only if Insignia asks for a title update (`update.xbe`) |
| 6 | Content re-signing | Not needed: Insignia lists only leaderboards for this game |
| 7 | Live matches at the console's frame rate | Not done. `nat_live_match_recent()` is available; measure the tick pattern in a match first |
| 8 | Account recovery | Ported: `src/am_account.c` (CXo 0x7954B0, logon 0x27FA21, XRL post 0x293863, sectors 0x27B99D/0x27BA54; signed on the host with K1/K2). Offline path checked |
| 9 | LAN key zero by default | Yes; `real_xbox=1` turns on the real one |
| 10 | xemu system link | Yes (CS 0041) |
| 11 | Voice: KDPC 28 bytes, absolute timers, FXTRACT | Fixed (toolkit patch; `fxtract` in `recomp_manual.c`, used at 0x0019A3C4) |
| 12 | Cache records kept | Not ported. The game reformats Z: (Partition5) at every boot; harmless so far |
| - | MAC from the EEPROM, kernel 1.0.5838.1, Live DNS to Insignia, RtlNtStatusToDosError facility 7, event handles | Yes |
| - | Contiguous pages naming their window | Not applicable: this toolkit has no physical-translation map |

### Fixes taken from Halo 2's port (2026-12-28, for 1.1.3)

`patches/xboxrecomp-zzzzzzzzzzzzzzz-insignia.patch`:
- **Linux and Android could not go online**: `console_id.c` checked the
  identity with Windows' BCrypt only and answered "not verified" elsewhere, so
  the router let nothing out. It uses the toolkit's own HMAC there now.
- **Accounts on Linux and Android**: `DiskConfig.bin` was read on Windows only.
  It is copied into `Partition0.img` at the start and follows the title's writes.
- **A closed handle's event body** kept the host handle (`ObReferenceObjectByHandle`)
  and could signal or close a later object: Halo 2 froze that way.
- **A search that finds nothing** answers `STATUS_NO_SUCH_FILE`, as the console.

Android has its own setup screen (`IdentityActivity.java`, `Identity.java`;
`RecoverActivity.java` runs the game for an account recovery, which leaves its
result in the file `AM_ACCT_RESULT` names). Every setup is opened from the
settings menu's XBOX LIVE page.

Checked with a made-up console (offline): the three setups write the same
files, the game verifies them on all three systems, and an old save loads on
Windows. **Not checked**: a real sign-in or account recovery on Linux or Android.

### First sign-in attempts (2026-11-27)

- **Every frame went out empty** (`tx 0 B 00:00:00..`): XNet built its
  DHCP discover in a heap buffer at 0x056475A6. That is one of this runtime's
  RAM mirrors (the same bytes as 0x016475A6), and the NIC model only read the
  first 64 MB. Fixed in `nvnet.c` `guest()`: an address past RAM (below the
  contiguous window) wraps, as the hardware's address lines do.
  `RECOMP_NET_TRACE=1` shows each descriptor's buffer and where it resolves.
- **Then the game reached Insignia**: DHCP, DNS (`AS.XBOXLIVE.COM`), a
  413-byte Kerberos AS-REQ to the KDC 49.13.57.101:88, and a KRB-ERROR back:
  code 12, `KDC_ERR_POLICY` (the router now decodes the code). The game shows
  "Your Xbox console cannot connect to Xbox Live".
- **Cause: the account record.** The account in sector 12 is the old-style
  record (realm `PASSPORT.NET`). Halo 2's notes saw exactly this refused with
  `KDC_ERR_POLICY` and fixed it by account recovery, which writes a fresh
  record. Sector 9 holds a newer one (`passport.net`) that xemu wrote and
  signed with its own key, unusable here. No recovered record was found on
  this PC. The title keys aren't used by this game's AS-REQ: the crypto trace
  shows only the account's own keys there.
- **Title keys and saves**: a save made with the zero signature key didn't
  load once the real title keys were in ("Unable to load"). A save file is a
  20-byte XCalculateSignature digest (flags 0: the title's signature key, not
  the hard-drive key), then the data scrambled with the digest. Since 1.1.3 the
  loader (`sub_00018810`, wrapped in `src/am_overrides.c`) tries a refused file
  once more with the zero key; the next save signs it with the real one.
- **Signed in (2026-11-27, 05:0x).** After a fresh account recovery (run
  through Halo 2's Insignia Setup: the record is signed with the console's
  hard-drive key, so it carries over between games) and an import with Setup
  Insignia, the game signed the account in: AS-REP from the KDC, one more
  KDC_ERR_POLICY on the way (the library then went to MACS.XBOXLIVE.COM and
  carried on), TGS-REP, and a session with the security gateway
  51.68.122.14:3074. The Xbox Live top menu came up, **ranking showed
  Insignia's live World leaderboard**, and sign-out returned to the sign-in
  list. No crash, about 60 fps throughout. The realm case was not the issue:
  the recovered record still says `PASSPORT.NET`; the account data itself
  was stale.

## Gyro steering (2026-12-28, for 1.1.3)

`src/am_gyro.c`, `AM_GYRO*`; the toolkit hook is `patches/xboxrecomp-zzzzzzzzzzzzzzzz-gyro.patch`.

- The angle is how far the left-right axis is off level, so it works flat, upright or in between. The "up"
  vector is turned with the gyroscope and pulled to the accelerometer's (0.4 s); with no gyroscope the
  accelerometer is smoothed (0.07 s).
- **The stick has two dead zones in a row**: the pad reader's 24%, then 32 of the 127 steps in the steering,
  with both car handlings. `STICK_DZ` skips both (0.43 of the stick); measured, the steering angle over its limit
  is the tilt's share of full lock within 2%.
- It goes into the stick only while `g_am_race_ticks` moves, so no menu follows the tilt.
- `AM_GYRO_SIM=<file>` reads the tilt in degrees from a file and adds a made-up controller if none is plugged in.
  `AM_HANDLING_LOG=1` prints the steering and its limit.
