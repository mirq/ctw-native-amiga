# Hardware acceptance: results (A4000, 2026-12-19)

Machine as found: A4000, TF4060 (68060, FPU, 75 MHz), Kickstart 3.1 (exec 40.10), ~250 MB fast RAM, Prometheus with a
**Radeon HD 5450** (PCI 1002:68F9, `Evergreen.chip` 1.6 of 18.12.2026; the Radeon 9200 this port was planned for is
no longer in the machine), AHI with the CA0106 driver (unit 0: 2 channels, 48 kHz), Roadshow over `a314eth`.

Build: m68k-amigaos-gcc 16.2-rc28, `make -j16 dist MINIGL=~/amiga/Evergreen_MiniGL`; `minigl68k.library` 29.1 built
from `~/amiga/Evergreen_MiniGL` (`Makefile_dispatch_e68k.gcc LIBNAME=minigl68k.library`) in `DH1:ctw/Libs/`.
`make test` (vamos): 8/8 pass. PC: ctest 86/90 (the 4 failures, `loading_rendering`, `pause_rendering`,
`gameplay_hud_rendering`, `weapon_hud_rendering`, fail identically without this session's changes: pixel checks on
this PC's Mesa 25.2 / HD 4000).

## 1. Screen and input: `hosttest` - PASS (fullscreen), window mode FAIL

First run: `Host_Init: cannot open minigl68k.library (ABI 5, PROGDIR:Libs/ or LIBS:)`, exit 20. Cause: the R200
library's init needs `Radeon9200.chip`, which is not resident (the card is an HD 5450). With the Evergreen build:

```
[mgl] fs=ok buffers=3 screen=0x400C6200 sb=0x400C6200 sb=0x4015C200 sb=0x401F2200
Host_Init: 640x480 fullscreen 16-bit
hosttest: 640x480, fullscreen=1 vsync=0
key scancode 11 / text: 68     (h)
key scancode 12 / text: 69     (i)
key scancode 44 / text: 20     (space)
key scancode 58                (F1)
relative mouse on
delta 40,20
click mask 1 at 78,32
hosttest: done, 1880 frames in 10.01 s, 4 keys, 1 clicks, 0 wheel notches
```
Exit 0; ESC quits (scancode 41, run ended at 7.46 s). Clear-only frame rate ~190-205 fps. A screenshot taken
mid-run shows the 640x480x16 screen with the red clear colour changing over the capture (bands). Wheel not tested
(no wheel event source in the remote tools).

`setenv CTW_WINDOW 1` had no effect at first: newlib's getenv() does not read AmigaDOS variables (see problem.md,
fixed by src/amiga_env.cpp). After the fix: `Host_Init: 640x480 window 32-bit`, `vsync=1`, but
**`2 frames in 18.44 s`**: the window path on this 8-bit 1024x768 Workbench (vsync on) hardly draws. Open.

## 2. Audio: `ahitone` - PASS after a fix

Before: exit 20 both cycles, `callbacks 2 (expect ~43)`, `FAIL: too few callbacks`. After (2 requests in flight):

```
cycle 1: callbacks 43 (expect ~43), main loops 168, corrupt main 0 audio 0, after pause 0, after close 0, ...
  exceptions caught in the audio thread: 3
cycle 2: callbacks 43 (expect ~43), main loops 168, corrupt main 0 audio 0, after pause 0, after close 0, ...
  exceptions caught in the audio thread: 6
PASSED
```
`ahitone` rc 0, `ahitone exit` rc 0 (`exiting with the device open (atexit must close it)`, no guru, nothing on
serial), `ahitone` again rc 0 PASSED. Not checked: what it sounds like (nobody listening; remote session).

## Data on the machine
Converted with `tools/prepare_amiga.py ../port/data /tmp/opencode/amiga-data --check` (1842 textures, 0 problems,
1012 MB). On DH1:ctw/data: all 1509 files (name list byte-identical to the PC's); CRC-32 equal to the PC's copies:
`rom.wad` 27b125b1, `game.pak` 9ecf7be4 (767852740 bytes), `small.lha` (the other 1507 files) d3708f83, unpacked
with lha rc 0. Reading game.pak through a 64 KB fread loop took ~19 min (~0.7 MB/s) on DH1:.

## 3. Tick time (step 5): `GTACTW-headless`

| run | before (GameFs scans the drawer per open) | after (index once, features/datadir-index-once) |
|---|---|---|
| `--frames 0` (loading) | 212.018 s | **61.951 s** |
| `--frames 600 --walk 0 1` | 235.464 s | 84.891 s |
| per tick, (b1 - b0) / 600 | 39.1 ms | **38.2 ms** |

Logs end with `bench: N s from Host_Init to Host_Shutdown`; both also print `audio:` / `sound_tables.bin / resbnk.bin
invalid or no audio device` (the headless build has no audio device). The game logic alone needs 38 ms per 30 Hz
tick on this 68060: above the 33.3 ms a 30 fps frame has, before any drawing.

## 4. The game: `GTACTW` - FAIL (nothing of the city is drawn on the HD 5450)

- Screen opens (640x480 16-bit, 3 buffers), the loading ring is drawn correctly (photo and screenshots).
- First run (before the GameFs fix): > 25 min on the ring, then the Amiga reset itself (no Guru on serial; the
  reset came while the debugger agent read the game's process memory, so the cause is not proven). Four pause
  samples: `GameFs::open` -> `Data_List` -> `recursive_directory_iterator` / `fs::relative` / `stat`.
- With the fix: init passes (`AI node data loaded`), `Game::run` starts; samples sit in `Game::tick` ->
  `WorldRenderer::stream` -> `WorldMap::build` -> `Pak::read` -> `fread` / `read` (streaming the city from game.pak)
  and the screen never changes from the ring (no frame presented in > 10 min). minigl68k prints:
  ```
  [minigl] cp emit fail stage=0x00002101 rec=21908 op=1 draws=0 resident=0 ops: 1/11 2/2683 ...
  [minigl] cp emit fail stage=0x00002101 rec=21464 op=2 draws=0 resident=0 ops: 2/2683 ...   (16 reports, capped)
  ```
  `0x2101` is backend_evergreen/library/eg_emit.c `Draw()`: `/* not yet: lighting, texgen, palette */` - the
  Evergreen library refuses every draw with GL lighting, and the game lights its world with fixed-function lighting.
- `textures:` line, MINIGL_PERF counters, fps: not reached.
- Stopping: Ctrl-C is only seen between frames; the first frame had not ended when this was written.

## Frame-rate meter
Built and tested (features/fps-meter), on in the Amiga build; not yet seen on the machine (no game frame reached).

## Later the same day
- CPU lighting (features/cpu-lighting): `Host_Init: GL lighting computed on the CPU (... Radeon HD 5450 (Evergreen) ...)`
  and no more `cp emit fail stage=0x2101`. The city was still not seen: no frame after the loading ring in > 15 min
  (problem.md #0a).
- A quit with Ctrl-C (seen at the next frame) ended cleanly: `textures: 24 live, 31 most at once, 0 names refused
  (limit 2047)`, `[minigl.library] LibClose count=0`, rc 0.
- Disk (readbench, idle): 20 MB via fread 17.2 s default buffer, 9.7 s with 256 KB, 8.9 s dos Read 64 KB.
- Allocator (mallocbench, idle, priority 5): 20-23 us per malloc+free pair, flat from 1 000 to 100 000 live blocks.
- With the 64 KB read buffer: GTACTW-headless loading 59.341 s, 600 walking ticks 80.284 s -> 34.9 ms per tick.

## The first city frame (CPU lighting, before culling)
- A profile of the real game's first frames (amiga sampler, 3000 samples at 2 ms on the game task): ~67% of the
  time outside the game's code (inside minigl68k.library), ~30% in the bridge's `litVertex` / `w_DrawArrays`, the
  rest in game code. The game was rendering, each frame taking minutes: every loaded block drawn, lit and
  transformed in full (no culling).
- After the run was stopped, the monitor showed its last presented frame: the city (a lit, textured road with
  kerbs and pavement) and the frame-rate meter top right reading "-- fps" (not one full smoothing step yet). Phone
  photo kept outside the repository (it shows game graphics): ~/amiga/evidence-ctw/first-city-frame.jpg.
- So on the HD 5450 the whole chain works: Evergreen minigl68k, the bridge's CPU lighting, textures, the HUD and
  the meter. What is missing is speed: features/bridge-culling (committed, not yet measured on the machine).
- After the debugger killed that run (it held the MiniGL context), the machine stopped answering the agent; a
  reboot is needed (not done without the owner's OK).

## Frame rate in game, 2026-12-19/20 (A4000, HD 5450, Evergreen minigl68k ctw-dynamic-colors)
All numbers come from the 10 s lines the Amiga build writes to stderr: frames, draws, bridge time, mixer time,
streaming, and memory. The run is the first mission (kena01): its intro cutscene, then the city.

| Step | In-game frame rate | Commit |
|---|---|---|
| Culling build, no further fixes | bad_alloc at the first cutscene (fast RAM 5 MB free of 267) | - |
| Texture cap 1024 (MiniGL keeps 2 copies of each texture) | 0.01-0.02 fps (62 s frames); 112 MB free | 4e3d43d |
| Fast array path, VRAM-resident VBOs, kept lit colours | still ~0.01 fps: the CPU was elsewhere | 6b7a53f |
| Audio off (CTW_NOAUDIO=1): the mixer had taken 85% of the CPU | 0.68 fps | fe8e18a |
| + Begin/End blocks as one array draw | 1.25 fps (audio off) | fe8e18a |
| Audio on: music 22 kHz mono, the equaliser flushed and decimated, mixing at 22.05 kHz | 0.41 fps with sound | this change |

The game's own fps meter (top right) shows the same frame rate.

Where a frame goes now (audio off, about 800 ms):
- about 390 ms in the game's own per-vertex work in Begin/End blocks: CPU skinning of characters
  (src/gfx/character.cpp) and the bridge's lighting of those vertices;
- 130 ms in the batched immediate draws, 60 ms in the world's glDrawArrays (15 draws after culling);
- about 200 ms in the game ticks and the rest.

With sound on, the mixer takes about 60% of the CPU:
- minimp3 on a 22.05 kHz mono track: 30% of the CPU in real time (measured: 38.6 s of audio decoded in 11.7 s).
  At the original 44.1 kHz stereo it would need about 120%, more than the whole machine.
- The rest is the per-sample mixing of sound effects and music, in double and float.
- The equaliser's band filters had decayed into denormal floats. The 68060 traps on denormals: one second of
  silence took 40 s of CPU. They are now flushed, and run on every 2nd sample (68k build only, PC bit for bit).

30 fps is far off on this machine: a frame now costs 0.8 s (audio off) to 2.4 s (sound on). What is left to try:
- the mixer (fixed point, fewer voices, music at 11 kHz, or a non-MP3 format);
- skinning cached per pose;
- the game ticks.
- Fixed-point sound-effect and music mixing on the 68k build: the mixer went from ~60% to ~56% of the time, and the
  game from 0.41 to ~0.45 fps with sound. Most of what is left in the mixer is minimp3 (30% of the CPU at 22 kHz
  mono). The mixer's time is wall time in the callback, which includes the music's disk reads.
