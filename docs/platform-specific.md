# Platform specifics: AmigaOS 68060 (+ Radeon 9200) port

Quirks of the target, the toolchain and the test tools that the Amiga port (amiga/) works around. Keep this list
current: every workaround in amiga/ points here or says the same thing next to the code.

## Target and toolchain (m68k-amigaos-gcc 16.2-rc28, newlib)
- **Big-endian.** All game data and our own tables are little-endian: every loader converts with port/src/os/le.h
  (feature endian-loaders). Saves, radio.dat and BMP screenshots stay little-endian on disk, so PC and Amiga files
  are interchangeable.
- **2-byte alignment** of int/float/double/int64/pointers in structs: struct {int16; int32} is 6 bytes. Every struct
  read in bulk from a file keeps a static_assert(sizeof); the m68k build compiling is the layout check.
- **int32_t is long** on m68k-amigaos. The build forces it to int (amiga/Makefile, INT32) because the port mixes
  int32_t and int in std::min/max. Same size and ABI; GCC's own __INT32_MAX__ / INT32_C stay long-typed.
- **newlib locks are no-ops**: every __retarget_lock_* in libc.a is a bare rts, and malloc/free call the unlocked
  allocator directly (not through __malloc_lock). Any second task (the AHI audio process) needs
  amiga/src/amiga_locks.cpp (allocator entry points under an exec semaphore) and the stdio lock (ld --wrap).
- **errno / _impure_ptr are shared** by all tasks (one global struct _reent).
- **usleep is Delay(ceil(us / 20000))**: 20 ms granularity. Never rely on sub-tick sleeps.
- **CLOCK_MONOTONIC** reads timer.device (microsecond class); CLOCK_REALTIME has 20 ms resolution.
- **std::filesystem::relative / canonical** do not understand volume paths (PROGDIR:data, DH1:x): they treat them as
  relative to the current directory and fail. Data_List uses lexically_relative.
- **Volume roots**: the game appends "/file" to its data directory, so the data must be in a drawer
  (PROGDIR:data), not a bare volume root ("DH1:" + "/file" means the parent).
- **No threads API**: OS_Thread*/Mutex*/Semaphore* (os.h) are not implemented for AmigaOS; nothing outside
  os_sdl.cpp calls them today. `make link-check` reports the first upstream use.
- **No mods**: SDL_LoadObject fails (mods are PC DLLs).
- **68060 FPU**: GCC uses the single/double-rounding forms (fsadd/fdmul/fssqrt...), so float results match the PC's
  SSE arithmetic. The 68060 lacks the transcendental FPU instructions: libm computes sin/cos/atan2 in software
  (68060.library traps the rest). Per-task FPU context switching needs 68060.library (standard on the target).

## Test tools
- **vamos (amitools 0.8.1)**, used for `make test` and tools/compare_trace.sh:
  - leaks a lock slot per Lock/UnLock (LockKey.no_locks inverted; frees through a missing attribute): after ~1,024
    every Lock fails. amiga/tools/vamos.py patches it in memory; always run vamos through it.
  - executes FSSQRT / FDSQRT (68040/68060 square roots) as moves: sqrt(x) == x. `make VAMOS=1` builds a test
    variant (build-vamos/) that routes __builtin_sqrt/sqrtf to FSQRT.X (src/vamos_sqrt.h/.cpp). Release builds keep
    the hardware instructions.
  - a program's stdout must be a file (a pipe makes newlib's writes fail with "Illegal seek"); it prints the
    program's stderr on its stdout.
  - never run two vamos instances at once: they share the temp volume ~/.vamos/volumes/ram and the second fails
    with "path setup failed" (empty output).
  - `-H disable` allows the game's large allocations; `--` separates vamos' options from the program's.
  - Amiga paths of the host: map volumes with `-V name:/host/dir`; mkdir under PROGDIR: fails in vamos (it has no
    host path for PROGDIR:), which only affects the save directory at exit.
- **No emulator has the Radeon**: the renderer and the display host run only on the real machine. The workspace
  rule "FS-UAE run on 68000 and 68020 configs" cannot apply to this program (68060 + FPU + 256 MB + RTG only).
