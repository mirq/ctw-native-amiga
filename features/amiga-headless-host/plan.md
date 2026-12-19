# Plan: Amiga platform layer and headless host (steps 6a + harness for steps 4/5)

Status: implemented before the features/ workflow existed; this plan records it for review.

## Goal
Link the unchanged game (port/game/main.cpp and both libraries) on AmigaOS with our own
implementation of the OS_* / Host_* API (port/src/os/os.h) and the ~25 SDL functions the game calls,
first as a *headless* program (no screen, input or sound) that runs the real game logic on the real
data. It is the instrument for step 4 (behaviour identical to the PC, tick for tick) and step 5
(tick time on the real 68060).

## Target
AmigaOS 3.x, 68060 + FPU, newlib, m68k-amigaos-gcc 16.2. Same sources also build for the PC
(`make HOST=1`, build-host/) as the reference.

## Files (all under amiga/, no upstream edits)
- `src/amiga_os.cpp`: OS_File* (newlib stdio, '\' -> '/', root joining incl. `VOL:`), time
  (clock_gettime CLOCK_MONOTONIC), OS_ThreadSleep.
- `src/host_input.{h,cpp}`: device-independent input queues, Host_* input API as os_sdl.cpp has it,
  SDL_GetKeyboardState / SDL_GetMouseState / SDL_GetRelativeMouseMode. Backends feed it.
- `src/amiga_sdl.cpp`: SDL_GetBasePath (PROGDIR:), SDL_GetError/SetError, message box -> stderr,
  SDL_LoadObject fails (no mods on Amiga), SDL_GetScancodeName.
- `src/host_headless.cpp`: Host_Init/Pump/Shutdown, screen size 1280x720, audio device that never
  opens (every Audio_* checks g_dev).
- `tools/gen_gltable.py` -> generated `gl_null.cpp`: a do-nothing stub per GL function the port
  names; `src/gl_null_state.cpp`: the stateful part (texture names and sizes, viewport, matrix mode,
  current colour, shaders "fail" so postfx is off).
- `Makefile`: `GTACTW-headless`, `HOST=1`, link-check including the platform objects.

## Acceptance
1. m68k and HOST=1 builds link with no undefined symbols.
2. HOST=1 trace (`--frames 120 --walk 0 1 --trace`, no mods) is identical to upstream's own
   PC program in CTW_HEADLESS mode. (Done: identical, 245 lines.)
3. The m68k build under `vamos -C 68040` gives the same trace (needs feature endian-loaders).

## Risks
- `data:/x` paths: the game appends "/file" to the data dir, so a bare volume root ("DH1:") fails;
  use a drawer (PROGDIR:data). Documented.
- Null GL must answer every query the game makes consistently, or layout differs from the PC.
- FS-UAE/68000/68020 rule of the workspace AGENTS.md cannot apply (needs 68060+FPU, 256 MB);
  verification is vamos (68040 emulation) + the user's real 68060.

## Review log
### 2026-12-19, glm53-plan-reviewer (GLM-5.3): no blockers, no majors
- minor: tools/compare_trace.sh referenced but missing -> ADDED (amiga/tools/compare_trace.sh, runs both builds, diffs
  sorted output and the per-tick lines in order).
- minor: the CLOCK_MONOTONIC comment was wrong (epoch, resolution) -> FIXED in amiga_os.cpp.
- minor: newlib usleep = Delay(ceil(us/20000)) (20 ms granularity) -> documented in docs/platform-specific.md.
- minor: OS_Thread*/Mutex*/Semaphore* have no Amiga implementation (no caller outside os_sdl.cpp): the link-check
  target reports the first upstream use -> noted in docs/platform-specific.md.
- minor: int32_t override on the residual-risk list -> kept in amiga/README.md and docs/platform-specific.md.
### Findings during implementation
- vamos 0.8.1 leaks lock slots (LockKey.no_locks inverted, free via a missing attribute): amiga/tools/vamos.py
  patches it in memory. Without it the data drawer index (~1,500 files) exhausts the 1,024 slots.
- vamos executes FSSQRT/FDSQRT as moves: VAMOS=1 build variant (src/vamos_sqrt.h/.cpp). Release builds unaffected.
- newlib output to a pipe under vamos fails silently ("Illegal seek"): always redirect to a file.
