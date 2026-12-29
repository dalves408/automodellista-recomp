# Performance: profile, changes and results (2026-11-27)

## Result

A Suzuka race, eight cars, 36 s holding the accelerator, frame rate every
10 s ([GPU] lines):

| Build | fps |
|---|---|
| Before | 29.6, 29.7, 41.3, 59.4 |
| After all six steps | 59.1, 59.4, 59.5, 59.4 |

The game flipped between 30 and 59 fps; it now holds 59-60 (the vblank's
pace) from the start line on.

| Thread | Before | After |
|---|---|---|
| Game (main) | 57% waiting, 28% in D3D's KickOff spin | 73% waiting, 12-13% KickOff |
| Pushbuffer executor | 35% asleep, ~8% CPU vertex programs, 3% `getenv` | 58-60% asleep, no vertex programs, no `getenv` |
| Audio (APU) | 56% in the HRTF filter | no longer among the four busiest threads |

## How it was measured

`work/ws/race_profile.sh` (local): boot, Suzuka single race, 36 s holding the
accelerator, with `run.ps1 -Profile` (am_profiler: the four busiest threads
sampled ~1,000 times a second, a report every 10 s). The Release build carries
debug info for the toolkit's libraries and links with `/OPT:NOICF`. The
profiler shows a symbol outside the exe with its module, and far from the
symbol, as `name+offset [module]`: the old reports' `strchr` was an unexported
`ucrtbase` routine behind `getenv`, not `strchr`.

Two diagnostics came out of this:

- `-DAM_GETENV_PROBE=ON` (CMake, off by default) counts the toolkit's
  `getenv` calls by source line and lists the busiest with each profile
  report. It found the per-draw lookups below.
- The profile report names the host functions behind trapped APU register
  accesses (`[PROFILE] APU trap N x function+offset`).

## The diagnosis

A frame sat right at the 16.7 ms budget; over it, vsync shows it for two
vblanks and the game drops to 30. The work was serialised: the segment scan
(the default pushbuffer path) never answered KickOff while it executed, so
the game's next KickOff spun until the whole segment was done, and the game's
CPU and the GPU model never overlapped. CounterStrikeXB measured the same
("half of every frame"). The DMA walk answers mid-walk, but with it D3D takes
its "sleep until the GPU interrupt" path and the game froze at 0 fps.

## What changed

All in `patches/xboxrecomp-z-performance.patch` (toolkit) and `src/` (this
game), in plan order.

1. **KickOff answered mid-segment** (`nv2a_pb_scan.c`, CounterStrikeXB patch
   0016's segment-scan half). The flush bit is cleared every 256 words (now 32, see "After the six steps") while
   the segment scan runs, bounded as CounterStrikeXB bounded it: at most 8
   kicks per walk, only while the game is under 192 KB past the walked
   segment, never while a flip is held, so D3D never takes its "GPU far
   behind" path. The kick-marker latch (PGRAPH 0x400B10) is kept for the
   segment scan too. This alone took open track to 59 fps; the start, with
   eight cars close by, still dipped to 46-55 until step 5.
   `RECOMP_PB_SEG_ACK=0` turns it off.
2. **Clock reads on the executor thread.** `xbox_VblankAckHeld()` (a
   performance-counter read) ran once per acknowledged register, six times a
   pass; it now runs once. `kernel_clock_ms` divides by a precomputed
   ticks-per-millisecond. The thread's `QueryPerformanceCounter` share went
   from 23% to 4-5%.
3. **`getenv` in hot paths.** Cached once: `RECOMP_PB_EXEC_VERBOSE`
   (per draw, 9,000-24,000 calls a second), `RECOMP_KEYBOARD` (per pad poll),
   `RECOMP_APU_TRACE` (per trapped APU access), and our own back end's
   `AM_ASPECT` (per draw).
4. **Direct APU register access** (CounterStrikeXB patch 0018,
   `--direct-mmio`, in `regen.ps1`). The 106 accesses at literal APU
   addresses call the APU model instead of faulting; the regen changed those
   lines and nothing else. Traps went from about 73,000 to 62,000 per 5 s.
   That is less than the plan's estimate of a third: the hottest registers
   (`0xFE820010`, `0xFE8202F8`) are mostly reached through a pointer, in
   DirectSound's voice update (`sub_0024F1D0`, `sub_0024F333`,
   `sub_0024F708`), which only the trap catches. (Not so: most were literal
   addresses in decimal form; fixed later, see "After the six steps".)
5. **Vertex programs on the GPU** (CounterStrikeXB patch 0016's back-end half;
   `src/am_vsh_hlsl.c`, `be_draw_program` in `src/d3d11_backend.c`). The
   executor hands a program batch over untransformed: the program, c[0..191],
   each distinct vertex's inputs once, and a triangle list assembled as the
   CPU path assembles it. The program becomes an HLSL vertex shader, once per
   program, mirroring the CPU interpreter instruction for instruction; its
   output feeds the existing pixel shaders, so combiners, fog and alpha test
   are unchanged. The CPU path's two clip planes (w = 1e-3, and the near plane
   z = c[59].z * w) are two `SV_ClipDistance`s, and its per-triangle cull is
   the rasteriser's. Small batches on a widened (Hor+) target stay on the CPU,
   since a full-width flat pass is drawn unsqueezed by its positions. In a
   race, about 3,500 draws a second, 3-10 programs. It is what holds the race
   start at 59: with `AM_GPU_VSH=0` (the CPU interpreter, everything else as
   now) the same run measured 46.1, 54.7, 59.4, 59.4.
6. **The HRTF filter** (`apu_state.h`). Every tap of every sample wrapped its
   index with a modulo; the delay line is now stored twice, so the indices
   need no wrap. Output is bit-identical to the old filter (checked over
   200,000 frames of random input with moving delays and coefficients) at
   about twice the speed.

## Uncapped

60 fps hides how much headroom is left, so the race was also run with the cap
taken away. Two things hold it at 60, and both had to go:

- **The emulated vblank.** The game paces itself on it. `RECOMP_VBLANK_HZ`
  raises its rate (the game then also steps faster: a race runs about 4x
  real speed). `RECOMP_VBLANK_HZ_AFTER` keeps 60 Hz through boot, since CRI's
  logo movie never finishes at a raised rate.
- **The window.** A windowed flip-model swap chain presented at interval 0 is
  still paced by the compositor at the monitor's refresh. At 240 Hz vblanks
  the game stayed at 60 fps, with the executor blocked in `Present`.
  `AM_UNCAPPED=1` presents with tearing.

`work/ws/race_bench.sh` (local) runs the Suzuka race with both, plus
`AM_FPS_LOG=1`, switching at 115 s, and averages the 20 s after the switch
(per-second `[FPS]` lines). Earlier tries averaged 36 s windows and at 4x
speed the race had finished inside them ("now loading" in the last frame).
The car only holds the accelerator, so where it ends up against a wall
varies, and with it the scene: expect about 10-20 fps of spread between runs.

| Build | Uncapped mean, 20 s |
|---|---|
| KickOff checked every 256 words | 255.3, 253.1 |
| Every 32 words (now) | 254.4, 268.4, 274.7 |

So the race runs at about 4x the frame rate the 60 Hz cap allows. At that
rate the GPU-model thread is about 75% busy (`nv2a_pb_exec_method` 42%,
`tex_hash` 9%) and the game thread about 30% in the KickOff spin, which is
now mostly the game 192 KB ahead of the walk: the GPU model is the limit.

## After the six steps

1. **KickOff.** The walk now checks for a pending KickOff every 32 words, not
   every 256: with the profiler, 233 -> 249 fps uncapped and the game thread's
   spin 37% -> 28-32%; without it, about 5% (above). Each check counts why it
   declined, in a new `[PB] mid-segment kickoffs` line: at 256 almost none
   were declined (the wait was the gap between checks); at 32 most declines
   are "too far ahead".

   Raising the bounds froze the game at boot, before patch 0023 below: 10
   kicks a walk or 224 KB ahead, while 9 kicks ran. Checking every 8 words
   froze once mid-race (game thread in an endless wait). CounterStrikeXB's
   patch 0023 delivers what D3D waits for there: XDK D3D's BlockOnTime
   rewrites a fence slot to NO_OPERATION(5) and sleeps until its interrupt
   handler for software method 5 sets an event, which the executor used to
   treat as a no-op. It also rescues a wait whose slot the executor had
   already passed. With it, 16 kicks and every 8 words booted and raced
   (no rescues logged); without any bound, D3D took that path hundreds of
   times and the race fell to 116-203 fps. So the bounds stay at 8 kicks
   and 192 KB, and 0023 stays in as a safety net. `RECOMP_PB_SEG_ACK_KICKS`,
   `_AHEAD_KB` (0: no bound) and `_EVERY` are there for experiments;
   `RECOMP_PB_SW_INTR=0` turns 0023's interrupt off.
2. **APU traps.** Step 4 had missed most literal accesses: the lifter prints
   a displacement-only address as a signed decimal, `MEM32(-25033992)` for
   0xFE8200F8, and `--direct-mmio` only matched hex. It now takes both, and a
   register index in front (`MEM32(edx * 8 + 0xFE820600u)`, a voice's
   register pair): 307 accesses call the APU model, up from 106. Traps went
   from about 38,000 to 560 per 5 s at 60 fps. The rest are through a
   register holding the base (`sub_0025556A`, `sub_002514C2`), about 110 a
   second. One of the functions fixed, `sub_00251EEF`, runs on the game
   thread once a frame: uncapped it trapped about 17,000 times a second.

## Frame pacing

Asked for frame interpolation to smooth 60 fps play, I measured first: this
PC's display runs at 59.94 Hz, so it cannot show more than the 60 frames the
game makes, and interpolation has nothing to add there. What a 60 Hz display
shows as stutter is a refresh with no new frame, so that is what was measured.

`AM_PACE_LOG=1` logs each second the display's rate, its refreshes, how many
of our frames reached it, repeats (a refresh with no new frame) and drops,
from the swap chain's statistics, plus the flip intervals; every flip 30 ms or
more apart is a `[PACE] hitch` line with what that frame did (draws, time
drawing, texture uploads, shaders compiled). `AM_HITCH_PROFILE=1` also samples
the game thread, the GPU model's thread and the kernel timer (the vblank
clock) into a ring of timed stacks, and for each hitch of 60 ms or more lists
where each was (`[HITCH]` lines). `work/ws/pace_bench.sh` (local) is the Suzuka
race at 60 Hz with both.

Two causes, two fixes:

1. **Shader compiles.** A combiner program's pixel shader or a vertex
   program's shader compiled on the GPU model's thread the first time it was
   used: 100-200 ms, a 216 ms hitch mid-race. They now compile on a pool
   thread; until one is ready its draws take the generic combiner shader or
   the CPU vertex path, which draw the same picture more slowly.
   `AM_ASYNC_SHADERS=0` compiles in place again.
2. **Log writes.** The toolkit flushes stderr in many places, the GPU model's
   10 s report and the vblank clock's among them. A flush now and then took
   70 ms in the file write, and the thread that flushed stalled: a 101 ms
   hitch with the GPU model in `NtWriteFile`, and the vblank clock itself
   stopping for up to 360 ms ("gap 16.1-360.8 ms" in its report) while the
   game waited on D3D's vblank event (`sub_001FF600`). stderr is now a pipe
   and a thread of its own copies it to the log; a flush only fills the
   pipe. Before the process ends itself (bug check, return to firmware, the
   watchdog, the window closing, a crash) what is in the pipe is written out
   first (`xbox_exit_hook`, toolkit). `AM_LOG_ASYNC=0` writes the file
   directly again. (A TLS callback for the same purpose got the exe blocked by
   Windows' application control, so the exits call it explicitly.)

Between them they were the rare long freezes (0.2-0.7 s) that some runs had
and others did not.

| Suzuka race, 36 s at 60 Hz | Refreshes | Repeats | Hitches 30 ms+ |
|---|---|---|---|
| Before | ~2,150 | 7-258 a run | 5-17 a run, up to 732 ms |
| After, three runs | 2,158 each | 0, 0, 0 | 0-3 a run, all under 50 ms, none shown as a repeat |

The flips come at the display's 59.94 Hz, not the vblank's 60: Present waits
for the compositor and the game waits for the GPU model, so there is no slow
drift that drops a frame every 16 s. Uncapped was unchanged (269.9 fps).

Frame interpolation would only help on a display faster than 60 Hz (this one
does 75 Hz at most), and between two frames 16.7 ms apart it has to guess
what moved: blending shows ghosts, and motion-estimated in-between frames
smear the HUD and fast edges. Not done.

## Anti-aliasing (AM_AA=smaa)

SMAA 1x, Ultra preset, in three passes on the frame about to be presented
(`src/am_smaa.c`); its shaders compile on a thread of their own at the first
flip (131 ms here) and frames go out unfiltered until then. Suzuka race on
a Ryzen 7 6800H mini PC (Radeon 680M integrated graphics, 1080p window).

**Every measurement in this file before this section ran on Windows' software
renderer.** The Radeon was disabled in Device Manager, so D3D11 got
"Microsoft Basic Render Driver" (WARP) and drew on the CPU; the profiles'
`d3d10warp.dll` was the giveaway. The back end now logs the adapter it got
(`[D3D11] adapter: ...`) and warns when it is a software one. The relative
results above (pacing, KickOff, APU traps) stand; the absolute numbers moved:

| Suzuka race | Software (WARP) | Radeon 680M |
|---|---|---|
| Scale 1, 60 Hz | 59-60 fps | 59.9-60.0, 0 repeats |
| Scale 1, uncapped | 269.9 | 288.9 |
| Scale 2, 60 Hz | 33-41 | 58.5-59.0* |
| Scale 3, 60 Hz | 23-25 | 59.8-60.0, 2 repeats |
| Scale 3 + SMAA Ultra, 60 Hz | 26-28 | 59.7-60.0, 3 repeats |
| Scale 3 + SMAA Ultra, uncapped | - | 144.1 |
| Scale 4 + SMAA Ultra, 60 Hz | - | 59.3-59.9, 17 repeats |
| Scale 1 + SMAA Ultra, uncapped | 264.4 | - |

\* With the benchmark's screenshot every 60 flips, which reads the frame back
from the GPU and stalls once a second (the scripts now take one every 1,200).

So on this PC render scale 3 with SMAA Ultra holds 60. Uncapped at scale 1
the GPU barely matters (270 -> 289): the GPU model's thread is the limit
there, as below.

## What is left

- **The GPU model's thread** is the limit uncapped: `nv2a_pb_exec_method`
  and `tex_hash` (texture change detection).
- **The other MMIO faults**, about 6,400 per 5 s, outside the APU (listed in
  the `[MMIO-FAULTS]` lines); not looked at.

Keep: `RECOMP_GUEST_CPUS=0` (CRI's ADX needs one guest core) and the dispatch
gate (the USB fix).

## A slow phone (Moto G5 Plus, 2026-12-28)

Snapdragon 625 (eight Cortex-A53, Adreno 506), 2 GB, 1080p. Suzuka, seven opponents, the race's first half minute,
render scale 1. The game advances one step per frame, so under 60 it runs in slow motion.

| | Steps a second at the start | Later in the lap |
|---|---|---|
| Before | 20-24 | not measured |
| Constant buffers no longer read back from uncached memory, vertex columns, index runs | 29-31 | |
| Every second frame's drawing left out, late steps not held to the next vblank | 47-52 | 60 |
| Fewer repeated Vulkan commands, descriptor sets kept | 50-54 | 60 |
| Two of three frames left out when needed, the point-in-triangle test native | 56-58 | 58-60, nothing left out |

HD textures cost nothing there; render scale 2 holds about the same speed with 20-25 pictures a second, so match
display is 1x on an Adreno 5xx. Its driver hangs on the generic combiner shader, so draws wait for their own.

## A small tablet (Amazon Fire HD 8, 2026-12-28)

MT8169A (six Cortex-A55 at 2 GHz, Mali-G52 MC2), 2 GB, 1280x800, HD textures. Suzuka, seven opponents.

- The road, the cars' bodies and most scenery were missing: this GPU reads 65536 elements of a buffer view
  (`maxTexelBufferElements`) and the vertex input ring has 1048576 rows. The ring is now shown to it in sections; GPUs
  that read all of it keep one.
- Without frame skipping a race starts at 36-37 fps at 480, 600 and 800 lines alike: the CPU is the limit. With it
  the race holds 60 steps a second at 800 lines.
- The opening movie's full-screen layers are the GPU's limit (about 57 fps at 480 lines, 40 at 800), and match display took its
  scale from there. On Android it is judged in a driven race only; elsewhere frames are left out. Tyre smoke that fills
  the screen can still lower it, to 1.3x (624 lines), a step only Android has.
- Frame skipping needed again within 20 s of being turned off stays on longer each time (it went on and off every 10 s).
