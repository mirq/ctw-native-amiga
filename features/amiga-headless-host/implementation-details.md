# Implementation details: Amiga platform layer and headless host

## What was built
- `amiga/src/amiga_os.cpp`: OS_File* on newlib stdio (path joining incl. `VOL:` roots, `\\` -> `/`),
  OS_TimeAccurate from CLOCK_MONOTONIC (timer.device, microsecond class), OS_ThreadSleep (usleep: 20 ms granularity).
- `amiga/src/host_input.{h,cpp}`: device-independent input state; the Host_* input API with os_sdl.cpp's semantics,
  plus SDL_GetKeyboardState / SDL_GetMouseState / SDL_GetRelativeMouseMode. Backends (host_amiga.cpp) feed it.
- `amiga/src/amiga_sdl.cpp`: SDL_GetBasePath (`PROGDIR:`, `./` for HOST=1), SDL_GetError / SDL_SetError, message box
  to stderr, SDL_LoadObject fails (no mods), SDL_GetScancodeName.
- `amiga/src/host_headless.cpp`: Host_Init / PumpEvents / Shutdown, a 1280x720 screen, an audio device that never
  opens. With `CTW_BENCH` set, Host_Shutdown prints the seconds since Host_Init (step 5: tick time on the 68060 =
  (t(--frames N) - t(--frames 0)) / N).
- `amiga/tools/gen_gltable.py` -> `build/generated/gl_null.cpp`: one do-nothing stub per GL function the port names;
  `amiga/src/gl_null_state.cpp` keeps the state the game reads back (texture names/sizes, viewport, shaders fail so
  postfx stays off).
- `amiga/Makefile`: `headless`, `HOST=1` (PC reference build, build-host/), `VAMOS=1` (build-vamos/: sqrt through
  FSQRT.X because vamos executes FSSQRT/FDSQRT as moves; `src/vamos_sqrt.{h,cpp}`), `link-check`, `test`.
- `amiga/tools/vamos.py`: amitools 0.8.1 with its lock-slot leak patched in memory.
- `amiga/tools/compare_trace.sh NAME [game options]`: the same `--trace` scenario on the PC build and the m68k build
  under vamos, compared line for line.

## Verification
- PC: the HOST=1 trace equals upstream's own PC program.
- m68k under vamos, 5 scenarios identical to the PC (walk600 1,206 lines, drive 1,206, fire 606, night 606,
  newgame 810), re-run after every loader change.
- `make test` (m68k under vamos): mulhigh64, le, datalist, savegame_le, garages_le, amiga_keys, gl_bridge pass.
- Real hardware (68060): not yet run (step 5 needs the user's machine).

## Platform quirks
Recorded in docs/platform-specific.md (vamos lock leak, FSSQRT, stdout to file only, one vamos at a time, volume roots,
fs::relative on volume paths, usleep granularity, no thread API).
