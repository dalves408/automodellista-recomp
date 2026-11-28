# Roadmap

Open items merged from both earlier projects, roughly in order.

## 1. Bring-up on this machine
Status 2026-11-27: builds clean (17,025/17,026 functions, 0 translation
failures, 1 unresolved stub); D3D11 at 60 fps, 0 ICALL failures and no ADX
errors in 60 s boots. Visuals, audio and input not yet checked by hand.

- [x] **Intermittent startup crash in the USB done queue**
      (`sub_002B9F67+0x80`): the one-CPU dispatch gate is on by default and
      `cli` holds it until `sti` (see NOTES, "USB done-queue crash"). 146
      boots clean since, 30 of them first boots with the gate on. The
      original rate (1 in 7) came from the partition-image builds and isn't
      reproducible on the current build with the gate off either, so the
      before/after comparison is by analysis, not by count. If it ever
      returns: `scripts\boot-stress.ps1 -FreshSaves`, and the crash log is
      kept in `work\stress\`.
- [ ] Boot through: ESRB notice, Sofdec/ADX logos, intro FMV, title, PRESS START
- [ ] Menus → arcade → course select → car select → first race, with the D3D11 renderer
- [ ] No ADX hang or `adxm_goto_mwidle_border` with `RECOMP_GUEST_CPUS=0`
      (Project A reached a race on the Deck/Mac; Project B on the PC with D3D11)
- [ ] Any new `ICALL failure` → add a seed to `config/seed_functions.json`
      with `"observed": true` and a note, then `regen.ps1`

## 2. Rendering
- [ ] Register combiners: the cel shading. Check D3D11 against `-Cpu` on the same scene
- [ ] Texture stages 1-3, specular and fog through the back-end interface
      (the patch notes them as not passed yet)
- [ ] Internal resolution scaling

## 3. Widescreen (port of Project A's work)
Reference: `docs/reference/automodellista-recomp-main/widescreen-*.md`, `hud.toml`, `hud_mod.c`.
- [x] Hor+ (`AM_ASPECT`, `src/d3d11_backend.c`): checked at 16:9 from boot
      through menus, car select and a Suzuka race, driving and steering
- [x] Race HUD at the screen edges (`src/am_hud.c`, wrappers in
      `am_overrides.c`): position, times, lap count, course map
- [ ] Gauge cluster (a 3D model, `sub_0001C050`) at the right edge: offset
      its batches in clip space (it's drawn from `sub_000230C0`, so a wrapper
      could flag its draws for the back end)
- [ ] Scenery the game culls by its 4:3 frustum may appear late at the far
      sides; widening the game's own cull angle would fix it
- [ ] A 4:3 race-frame comparison against a pre-Hor+ build (menus and intro
      checked at 4:3 so far)

## 4. Polish
- [x] Answer the Xbox Live menu's dashboard check (it launched dashupdate.xbe and exited); see section 5
- [ ] Config file and in-game options (Project A's `config.default.toml` is a template)
- [ ] Packaging: installer or portable zip that reads `game\` next to the exe
- [ ] Golden-frame regression runs once a race is reachable by script

## 5. Xbox Live and system link
- [x] NIC, router, identity, kernel calls (CounterStrikeXB + Halo2-Insig patches)
- [x] Dashboard-update check answered in-game (the Xbox Live menu no longer exits)
- [x] Setup Insignia.exe: import from another install, a drive dump or xemu; BIOS verification
- [x] Imported account listed on the game's sign-in screen
- [x] insignia-support coverage check (docs/NOTES.md table): title-key loader, KDPC 28, absolute timers, FXTRACT added
- [x] This game's title keys (Setup Insignia with the player's BIOS + MCPX 1.1)
- [x] NIC DMA through RAM mirrors (frames were empty); DHCP, DNS and Kerberos now reach Insignia
- [x] Sign-in to Insignia with a freshly recovered record: Kerberos, security gateway, Xbox Live menu
- [x] Leaderboards (ranking → World) load from Insignia; sign-out works
- [ ] Quick match / optimatch / club meeting: an online race (needs other players on Insignia)
- [ ] Account recovery in this game: ported (`src/am_account.c`, `AM_ACCT=recover` from Setup Insignia); offline path checked, a recovery against Insignia not yet
- [ ] System link match between two copies, then with xemu (`real_xbox=1`)
- [ ] Live matches at the console's frame rate if the tick pattern needs it (insignia-support 07, section 7)
- [ ] Keep the cache partition's header and XAPI's cache record (07, section 12): the game reformats Z: every boot
- [ ] Title update: Insignia may expect the game's TU (the disc's update.xbe); check what it serves on sign-in
