# Hardware acceptance: problems (2026-12-19)

Ranked by severity. Evidence in results.md.

## 0. The Evergreen minigl68k refuses lit draws (worked around: features/cpu-lighting)
- `[minigl] cp emit fail stage=0x00002101 ... draws=0` from the first world frame on. backend_evergreen/library/
  eg_emit.c `Draw()` returns FALSE with stage 0x2101 for `RADEON3D_DRAW_LIGHTING | TEXGEN | PALETTE`
  ("not yet: lighting, texgen, palette"). The game draws its world with GL fixed-function lighting (one directional
  light, ambient, colour material; features/minigl-renderer/plan.md).
- Options (owner decision, each a feature of its own with plan and review): (a) lighting in the Evergreen backend
  (`~/amiga/Evergreen_MiniGL`, other repo); (b) CPU lighting in amiga/src/gl_minigl_emul.cpp (send lit colours,
  lighting off) - the renderer plan's stage-2 "bake" covers static blocks only; (c) put the Radeon 9200 back.
- Not tried: anything that changes what the game draws (the porting rules forbid approximations).

## 0a. The first frame takes more than 15 minutes in the real game (open; the blocker after #0)
- With CPU lighting (features/cpu-lighting) the lit draws no longer fail, but the screen stays on the loading ring:
  no frame presented in > 15 min. Pause samples: `Game::tick` -> `WorldRenderer::stream` -> `build` ->
  `WorldMap::build` -> `Pak::read` / `fread`, and `free` -> `MemMap::free` -> `Tree::fixRemove` (many small
  allocations; ~20 us per malloc+free pair on this 68060, mallocbench).
- On the PC (gdb breakpoint counts, 300 frames, same data): without a mission 30 `WorldRenderer::build`; with
  `--mission kena01` (what the real game starts) 127 builds and 36 unloads, and each unload can rebuild its
  neighbours. The real renderer also decodes and uploads each block's textures (the last run's exit statistics:
  29 RGBA8 uploads, 36 MB), which the headless build skips.
- Disk: 1.22 MB/s through stdio by default, 2.2 MB/s with a 64-256 KB buffer (features/stdio-buffer, applied).
- Next steps (each a feature with plan and review): profile WorldRenderer::build per part on the 68060 (a
  timer-driven sampler, or CTW_BENCH counters around map_.build / upload / textures); cut the allocations in
  WorldMap::build; check why kena01 unloads and rebuilds blocks while the camera moves.

## 0b. The game logic alone takes 38 ms per tick (open; decides the 30 fps goal)
- GTACTW-headless, 600 ticks walking: 38.2 ms per tick (68060 75 MHz). 30 fps needs tick + frame <= 33.3 ms; 15 fps
  (66.7 ms) leaves ~28 ms for drawing. 30 fps needs the tick roughly halved first. Next step: a profile of
  Game::tick on the 68060 (pause sampling worked; a timer-driven sampler would give a real histogram).

## 0c. Every GameFs::open walked the whole data drawer (fixed)
- ~50 subsystems open their own GameFs; each open listed 1509 files with stat + fs::relative. Loading took 212 s
  headless and > 25 min in the real game (pause samples). Fix: features/datadir-index-once (index per directory,
  once per run). Headless loading 212.0 s -> 62.0 s.

## 1. The card is a Radeon HD 5450, not the Radeon 9200 (fixed for this machine; plan impact open)
- What happened: every MiniGL program exited with `Host_Init: cannot open minigl68k.library (ABI 5 ...)`.
  `C:PrmScan` lists PCI 1002:68F9 driven by `Evergreen.chip` 1.6 (18.12.2026); `Radeon9200.chip` is not resident, so
  the R200 `minigl68k.library` (both the installed 12.0 and one built from `~/amiga/R200_MiniGL_PPC`) fails in its
  init (`MGLInit`: `OpenLibrary("Radeon9200.chip")` = NULL), and `OpenLibrary` returns NULL (a diagnostic printed
  `base 0x0` for `PROGDIR:Libs/` and `LIBS:`).
- What was done: built `minigl68k.library` 29.1 from `~/amiga/Evergreen_MiniGL` (same dispatch ABI 5, table 3
  slots longer), put it in `DH1:ctw/Libs/`, rebuilt the game with `MINIGL=~/amiga/Evergreen_MiniGL`.
- Open: `amiga/AGENTS.md` and features/minigl-renderer/plan.md assume an R200 (TCL, 9200 limits). The renderer's
  stage 2 must be re-planned for Evergreen limits; `amiga/Makefile`'s default `MINIGL` (`~/MiniGL_WOS_V19_mglQ3`)
  does not exist on this PC. Owner decision: which card is the target.
- File: amiga/Makefile (MINIGL), docs/platform-specific.md.

## 2. AHI playback stalled after two buffers (fixed)
- What happened: `ahitone` exit 20, `callbacks 2 (expect ~43)` in both cycles.
- What was tried (instrumented copy, not committed): the callback's own work is irrelevant (all of it switched off:
  still 2); at the stop all 3 requests are pending, none done (`[0 sent 1 done 0] [1 sent 1 done 0] [2 sent 1 done
  0]`), i.e. AHI never started the third request, which was linked to a request that was itself still waiting. 2
  requests linked: 43 callbacks, 2-3 ticks apart; 3 unlinked: 75 callbacks (they play on top of each other).
- Fix: `kBufs = 2` in amiga/src/audio_ahi.cpp (46 ms of mixer slack instead of 93 ms).
- Open: whether 46 ms of slack is enough while the game loads (listen for clicks in test 4).

## 3. getenv() did not see AmigaDOS variables (fixed)
- What happened: `setenv CTW_WINDOW 1` was ignored; a 3-line program printed `getenv CTWX=(null)` with `ENV:CTWX` = 1.
  So `CTW_WINDOW`, `CTW_SCREEN`, `CTW_BENCH` (HARDWARE-TEST.md) and the port's `CTW_*DBG` switches never worked.
- Fix: amiga/src/amiga_env.cpp, linked into every program with `-Wl,--wrap=getenv` (GetVar fallback, cached).
  Verified: with the fix `CTW_WINDOW=1` gives `Host_Init: 640x480 window 32-bit`.

## 4. Window mode draws ~0.1 fps (open)
- `CTW_WINDOW=1`: `hosttest: done, 2 frames in 18.44 s` (vsync=1, 32-bit context on the 8-bit 1024x768 Workbench).
  Not investigated: whether vsync waits or the 32->8 bit P96 conversion blocks. Likely file: amiga/src/host_amiga.cpp
  (window/vsync choice) or the Evergreen library's window present. Fullscreen (the default) is fine.

## 5. Transfers: the a314eth network link dies under sustained load (worked around)
- Plain wget from this PC died after ~600 KB (and later ~50 MB at 200 KB/s); afterwards no ping until
  `NetShutdown` + `AddNetInterface DEVS:NetInterfaces/A314Eth`. Python's http.server ignores Range, so `wget -c`
  could not resume.
- Work-around: a rate-limited Range server on the PC and an AmigaDOS loop (`fetch`: one wget attempt, restart the
  stack on failure, resume). The TF Pi's upload page / ssh need a password this session did not have.

## 6. Session mistake: `assign ENV:` removed the ENV: assign
- Typed to look at the assign; AmigaDOS removes it. Jobs then hung on "Please insert volume ENV". Restored with
  `assign ENV: RAM:Env` and Retry. Noted in docs/platform-specific.md.

## 7. An orphaned AUDIO process after the game was stopped from the debugger (open)
- After pausing GTACTW (job 1) with the debugger and sending Ctrl-C, the game process disappeared but its `AUDIO`
  process (pri 5, waiting) stayed in the task list with the program's code freed. Harmless while nobody signals it;
  a reboot clears it. Not reproduced with a normal quit (the game never reached a frame). Likely file:
  amiga/src/audio_ahi.cpp (no close on this exit path) or the debugger's kill.

## Review log (fixes 2 and 3, and the frame-rate meter)
### 2026-12-19, code review by a Claude Sonnet subagent (GLM/Sol not reachable from this session) - applied
- BLOCKER, fixed: amiga_env.cpp called GetVar without checking DOSBase (a static constructor may call getenv before
  the startup opened dos.library) and from a non-Process task: now answers "unset" without caching in both cases.
- The 2-request AHI ring was checked by the reviewer (feed / reap / teardown loops); remaining risk: a link to a
  request that completed but was not yet reaped (one buffer of slack).
- minor, documented: the getenv cache is shared by all tasks (a Shell-local variable as the first asker saw it).

## 8. Killing the game from the debugger leaves the machine unusable for the next run (session lesson)
- `debug_continue mode=kill` on a running GTACTW (job 24) ended the process without its cleanup: the minigl68k
  context stayed owned by the dead task, so the next run failed `Host_Init: mglCreateContext(640x480, fullscreen
  16-bit) failed`, and the audio std::thread ("gthread", pri 2) survived with its code freed until it hit an illegal
  instruction (Software Failure #80000004 requester). Only a reboot recovers.
- Rule for testing: quit the game with Ctrl-C (seen between frames) or its menu, never kill it; while a frame takes
  minutes, wait. A possible hardening (not done): AudioAhi and the MiniGL context could be closed from an exit
  handler that also runs on a Ctrl-C seen inside long loading/streaming loops.
