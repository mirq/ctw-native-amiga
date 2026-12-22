# WarpOS (PowerPC) build on the R200 (Radeon 9200) MiniGL

The 68060 build stops at about 110-120 ms of drawing a frame (features/minigl-rework): the CPU side of the renderer
is too much for it. This builds the same game for the PowerPC card (MPC7410, WarpOS) over `minigl_ppc.dll`, the
R200 stack in `~/amiga/R200_MiniGL_PPC`. The Amiga is offline while this is written: everything that can be proven
on the PC is, and the rest is a list for the first session at the machine.

## What was found before planning

- 161 of the 168 sources compile unchanged with ppc-amigaos-gcc 11.5 + the MOS2WOS SDK (`-std=gnu++17`,
  `-fno-exceptions`). The others: `clock_gettime` / `CLOCK_MONOTONIC` missing (amiga_os, amiga_prof, gl_minigl_emul),
  `libraries/keymap.h` missing (host_amiga), exceptions (character.cpp, audio_ahi), 68k assembly (vamos_sqrt).
- The SDK has no pthreads worth using, no unwinder the converter accepts, and newlib's `stat`/`opendir`/`getenv` are
  known bad under WarpOS.
- There is no WarpOS emulator image on this PC (no CyberStorm ROM, no disk). `qemu-ppc` (user mode) runs here.

## Design

Everything WarpOS-only is in `amiga/warpos/`; the build is `amiga/Makefile.warpos` (from amiga/, output in
`build-warpos/`). The 68k build does not change.

1. **Build.** gcc flags of the port-to-warpos skill plus `-maix-struct-return` (the SDK's libstdc++ returns small
   structs in memory: civctp2's finding), `-fsigned-char`, `-fno-exceptions -fno-threadsafe-statics
   -fno-use-cxa-atexit`, `INT32` as on the 68k, the SDK's gthr header patched to its library's 60-byte mutex, COMDAT
   groups stripped. ET_REL link with the contract check, `elf2warpos.py` to a hunk executable.
   character.cpp alone is compiled with exceptions: it is reached only by mods (plugins.cpp), which the Amiga does not
   load; its tables are dropped at the link, so a throw there ends the program.
2. **Platform** (`amiga/warpos/`):
   - `wos_compat.h` (force-included): `clock_gettime(CLOCK_MONOTONIC)`, so amiga_os.cpp, amiga_prof.cpp and the bridge
     stay as they are.
   - `wos_os.cpp`: the time base clock (calibrated against DateStamp, never GetSysTimePPC), `getenv` through GetVar
     with the 68k build's cache, `stat`/`opendir`/`readdir`/`closedir`/`mkdir`/`usleep` over dos.library, the PPC
     exception record, PROGDIR:.
   - `wos_runtime.cpp`: operator new/delete, `__cxa_pure_virtual`, a logged `__cxa_throw`.
   - `amiga_malloc.c` is reused with `AllocVecPPC` as its source of chunks and no locks (one task).
3. **Sound** (`wos_audio.cpp`): no thread. One looped AHI sample as a ring with the 68k channel-info hook (the skill's
   pattern: no 68k call per feed); the SDL callback is called from the frame swap and from `Pak::read` (loading) when
   less than the lead (150 ms, `CTW_AUDIOLEAD`) is queued. Never while the game holds the audio lock. What was played
   is cleared, so a stall gives silence, not a stutter.
4. **Host** (host_amiga.cpp, `#ifdef __WARPOS__`): `MiniGLBase` is a DLL handle there, not a library; the window's
   port is looked at from the PPC before `GetMsg`; no sampler. MiniGL's own lighting
   (as on the 68k R200 library); no Evergreen hints. `CTW_CPULIGHT=1` lights in the bridge instead: which is faster is
   measured on the machine. Two buffers, sync off, the display locked across the swap (OpenCMR2's findings there).
   No SetSignal: `CTW_QUIT` in ENV: ends the program, looked at once a second. `CTW_LOG` names the file for stderr.
5. **MiniGL.** The DLL (converted here by elf2warpos), the 68k host and `minigl.library` as `R200_MiniGL_PPC` keeps them
   built, packaged by `make -f Makefile.warpos dist` with a start script. (The host's sources do not compile with gcc 16.)
6. **`amiga/tools/wosrun/`**: runs a WarpOS executable on the PC. A freestanding PPC Linux program under `qemu-ppc`
   that loads the hunk file, applies its relocation table as the 68k stub does, and gives it a fake
   `powerpc.library` whose `Run68K` serves the exec and dos calls the C library makes from Linux system calls.
   A call it does not know stops the run and names the library offset.

## What is proven on the PC

- the converter's output and the C++ runtime: `wostest` (static constructors, std::map/string/function,
  virtual calls, struct returns, files, directories, getenv, clock, big allocations);
- the game logic: `compare_trace.sh`'s scenarios, the WarpOS headless executable against the PC build, line for line;
- the GL bridge: gl_bridge_test (891 checks), the sound feed against wosrun's ahi.device, and the other unit tests of `make test`, as WarpOS executables.

Not provable here, so listed for the machine in `amiga/WARPOS-TEST.md`: MiniGL itself, the display, input, AHI, the
caches (qemu's are coherent), the cost of 68k calls, speed, and that the real powerpc.library behaves as wosrun's.

## Steps

1. Makefile, runtime, wosrun, wostest running.
2. Headless game; traces identical.
3. Tests as WarpOS executables.
4. The real program: host, sound, MiniGL stack; links and passes the contract check.
5. dist, WARPOS-TEST.md, docs/platform-specific.md, README.

## Review log

Plan review (Sonnet, standing in for GLM/Sol, which this session cannot reach):
- OS structures packed to 2 bytes; a logged exception record, operator new and `__cxa_throw` -> taken.
- clock and getenv must work before main (static constructors) -> both set themselves up on first use.
- `-ffp-contract=off` for identical traces -> taken.
- longer sound lead, 250 ms -> 150 ms and a switch; the log counts gaps, so the machine decides.
- usleep oversleeps on WarpOS -> spins on the time base.
- std::filesystem unproven -> `wostest` covers what the port uses (it found a freed name in our `stat`).
- the bridge's Evergreen paths -> only with the hints the host does not give; gl_bridge_test runs on the PPC.
- "do not look at the window's port from the PPC" -> not taken: OpenCMR2 does it on this A4000.
- "flush before each synchronous Read" -> not taken: OpenCMR2 and WiiStation read without it on this machine.

Code review (Sonnet): no blocker.
- exit() from operator new or a throw left the context open -> Host_Shutdown is an atexit handler; the display is
  unlocked before the context goes; a failed lock is logged.
- a stall longer than the ring was not seen as a gap -> told by the clock; tested with 1.6 s.
- ring and hook block now start on a cache line; GetVar's length clamped; `..` at a path's end; the log keeps the run
  before and names the time base rate.
- messages may wait up to 10 looks if the cached list head is stale -> kept (OpenCMR2 has no such net at all and its
  input works on this machine); on the test list.
- FS-UAE has no PowerPC: this build cannot be run there. The 68k build and `make test` under vamos were re-run.
