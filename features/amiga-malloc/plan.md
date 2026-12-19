# The game's own malloc on the Amiga

## Why
On the A4000 the game (GTACTW, culling build) ran out of fast memory by the first cutscene: `memory_stats` showed
2.6 MB free of 267 MB (largest block 1.3 MB), and the game ended with `std::bad_alloc` while starting
`CSS_KEN_A01_NewIntro1.seq`. The PC build has 44 MB of heap in use (glibc `malloc_stats`, 64-bit) at the same point
(a breakpoint on `Game::startSequence`). The bridge's VBO copies do not account for the difference. The suspect is
the toolchain newlib's allocator (Bebbo's `mallocr.o`, a tree over `AllocMem` blocks), which keeps what is freed.
The owner asked for OpenCMR2's allocator (`src/platform/amiga/amiga_malloc.c`, same author, GPL-3.0), which runs
on this machine already.

## What
- `amiga/src/amiga_malloc.c`: OpenCMR2's allocator, unchanged in its algorithm:
  - blocks up to 8 KB come from size-class free lists in 64/256 KB slabs;
  - blocks up to 512 KB come from 2 MB chunks (boundary tags, merging, binned);
  - larger blocks get a system block each;
  - a wholly free chunk goes back to the system.
- Hooked in with ld `--wrap`, like getenv and fopen, for `malloc`, `free`, `realloc` and `calloc`, and for newlib's
  `_malloc_r`, `_free_r`, `_realloc_r` and `_calloc_r`. With `-pthread`, `newlib-threads.o` defines `_malloc_r` and
  `_free_r` itself, so a plain definition would clash.
- newlib's own malloc and free forward to the wrapped `_r` functions, so every block of the program is the
  allocator's. A stray pointer is ignored by free and refused by realloc, as in OpenCMR2. The `__real_*` functions
  must never be called: they come back through the wrap.
- Locking: `Forbid`/`Permit`, as in OpenCMR2's 68k build (the AHI thread also allocates).
- Exit: `ADD2EXIT(amiga_malloc_exit, -101)` (stored priority 27), the last entry. It runs after the C++
  destructors (228), stdio (128), newlib's `__free_all` (29, which frees through `_free_r`) and the libraries (28).
  The AHI thread is joined before that (`AudioAhi_CloseAll`, also an atexit).
- Stats: the exit summary prints the heap line (system bytes, free bytes kept, refusals).
- Only in programs that take `STACK_OBJ` (GTACTW, headless, hosttest, ahitone). The unit tests keep newlib's
  allocator, except the new one.

## Test
- `amiga_malloc` under vamos:
  - random malloc/realloc/calloc/free across every size class, checking that contents are kept;
  - the chunk walk (`am_check`) stays consistent;
  - after all blocks are freed, the memory held from the system drops to at most one chunk;
  - `new`/`delete` go through it;
  - newlib's malloc and strdup land in the allocator; a stray pointer is ignored by free and refused by realloc.
- On the A4000: `memory_stats` while the game runs and at the first cutscene; the fps meter; whether the intro
  plays without bad_alloc.

## Review log
### 2026-12-20, code review by a Claude Sonnet subagent (GLM/Sol not reachable from this session)
- blocker, applied: newlib's real `free`/`realloc` call the wrapped `_free_r`/`_realloc_r`. The fallback to
  `__real_free` for a pointer that is not ours recursed until the stack overflowed (likeliest after exit). Removed:
  such a pointer is ignored or refused, and after exit free and realloc do nothing. The test now checks that
  newlib's malloc lands here, and that a stray pointer is left alone.
- major, applied: the exit priority tied with `__free_all` (29); the heap now goes last (27).
- major, noted: a malloc after exit takes a chunk nothing frees. The heap now goes last, so nothing allocates that
  late (shortcut comment).
- major, checked: the AHI thread is joined before the exit list (`AudioAhi_CloseAll`, atexit and Host_Shutdown).
- minor, by design: small-class slabs never go back to the chunks (OpenCMR2 as it is).

## Result on the A4000
The game's heap peaks at about 39-43 MB, in line with the PC's 44 MB. The memory that ran out was MiniGL's texture
copies, not the heap: see features/texture-cap.
