# minigl-rework: MiniGL's share of the A4000 frame

## Why

Goal: gameplay drawing at 50 ms a frame (now 125-168 ms). The user chose a MiniGL rework (2026-12-21).

## Step 0: the sampler took the FPU's FPIAR for the PC (amiga/src/amiga_sampler.cpp)

Every profile until now charged integer code to the FPU instruction before it: single instructions with 1000-4000
samples (CapturePendingDrawState+0xc02, MultiplyMatrix+0x136, gpuLitDraw+0x1e4). A dump of exec's saved frames
(gameplay, 1024 frames, every one starting `ffffffff`) showed the layout: exec's flag (-1: FPU registers saved),
FPCR, FPSR, **FPIAR** (the address
of the last FPU instruction), then the FPU registers and the exception frame. Calibration picked the lowest offset
whose values follow the spin: FPIAR at +12, which tracks the PC only in FPU code. It now takes the highest (+124, the
exception frame's PC, confirmed on the A4000 by the printed offset and the piles gone); a frame whose flag differs
from calibration's is counted as unknown (PC 1). The sampler is opt-in profiling on the A4000 only; the 68000 and
68020 configs do not run it.

Corrected gameplay profile (A4000, KEN_A01, CTW_PROF=0, 620-720 s, 21612 samples): **minigl68k 30.6 %** of the CPU
(was read as 16.5 %). EgCacheGet 10.8 % and EgArraysDraw 8.5 %, both almost all in their 4-store VRAM copy loops;
CapturePendingDrawState 1.0 %, Draw 1.0 %, MultiplyMatrix 0.5 %.

## Step 1: forget only the changed bytes' resident copies

MiniGL's resident-array cache (r200_egarrays.c EgCacheGet) keys a copy by (address, bytes, tag, generation).
The bridge (gl_minigl_emul.cpp `egForget`) sends `glHint(EG_HINT_STATIC_ARRAYS, GL_FASTEST)` on every glBufferData
and glDeleteBuffers: a new generation, so every resident array misses again and is copied over the bus. The
session's counters: 13080 misses, 512 MB copied; the 10 s report: 63-276 KB a frame in gameplay (~5 MB/s, so
13-55 ms a frame).

MiniGL (Evergreen_MiniGL, r200_egarrays.c):
- `EG_HINT_FORGET_RANGE` 0x52474c0c: `glHint(0x52474c0c, (GLenum)p)`, p two ULONGs {start, bytes}: every cache entry
  whose span overlaps [start, start + bytes) becomes empty (a scan of the 2048 slots). Lookups already continue past
  empty slots, so later entries of a probe chain stay reachable. The VRAM space is not reused until the next flush
  (as with GL_FASTEST), so batches in flight still read their copies.
- `glGetIntegerv(0x52474c0c)` answers 1 (an older library leaves the output untouched: the probe).
- docs/host-68k.md section 11 rows for both.

Bridge (amiga/src/gl_minigl_emul.cpp):
- At SetEvergreenHints(true), probe 0x52474c0c once; `g_egForgetRange`.
- `egForget(const void* p, size_t n)`: with the range hint, forget [p, p + n) and keep the static hint on; without it,
  GL_FASTEST as now.
- glBufferData: forget the storage written (after a resize, the new storage: a freed buffer's address may come back
  from malloc with keys still on it), and the old storage before it is freed; glDeleteBuffers: forget the storage it
  frees or orphans; an orphan (now kept with its size) is forgotten again when it is freed. freeBuffers runs only at
  install and shutdown, with the hints off: nothing to forget. An empty range forgets nothing in either mode.
- The range path leaves the static hint on (`g_egStaticOn` untouched); only the GL_FASTEST fallback clears it.
- Not covered by the range forget, as before: static index ranges (EgRanges, hint 0x52474c02) and the tag (0x04);
  the bridge sends neither.
- Every other path unchanged. No allocation (the two ULONGs are on the stack; MiniGL reads them during the call:
  glHint reaches EgArraysHint directly, and the bridge's call is not deferred).

Proof: gl_bridge_test under vamos (32-bit, so the pointer in the GLenum holds; the fake reads {start, bytes}):
BufferData sends a range hint with the storage's span, not GL_FASTEST, when the probe answers; a resize forgets the
old and the new storage; the static hint stays on; DeleteBuffers of a referenced buffer forgets it, and freeing the
orphan forgets it again; hints off and on with an older library probe again and fall back to GL_FASTEST (and
testEvergreenHints keeps the old library's behaviour). Evergreen_MiniGL builds with the hint. A4000: the 10 s
report's KB a frame, the session's cache misses, bytes and flushes against the run before (same scene), frame
sections; screenshots of the city and props. FS-UAE
68000/68020: the bridge is Amiga-only and the hint is gated on the Evergreen library, which neither config loads;
build and boot both.

## Step 1 measured (A4000, KEN_A01, 2026-12-21)

Session cache misses 13080 -> 504 (512 MB -> 16 MB), flushes 4 -> 0; gameplay copies 117-276 -> 63-71 KB a frame.
Corrected profile: minigl68k 30.6 -> 22.4 % of the CPU, EgCacheGet gone from the top. Gameplay drawing (frame
sections on) 117-159 ms a frame (was 125-168). Left in MiniGL: EgArraysDraw 9.5 % (its ring copy loops ~6 %: the
streamed arrays, ~65 KB a frame), then per-draw work spread thin (CapturePendingDrawState, Draw 1.1 % each,
glIsEnabled 0.75 %, PrepareScreenAppend, EgCtxReg, ...).

## Step 2: the queries of every lit draw answered by the bridge; the props' distance test

- glIsEnabled took 0.75 % of the CPU in MiniGL: the bridge's litPrepare asks for the 8 lights, GL_NORMALIZE,
  GL_RESCALE_NORMAL and GL_COLOR_MATERIAL at every lit draw and glBegin block, and props.cpp asks for GL_NORMALIZE
  per batch (~1000+ queries a frame). The bridge keeps MiniGL's enables of those caps and GL_LIGHTING (`rEnable` /
  `rIsEnabled` in gl_minigl_emul.cpp): set wherever the bridge enables or disables them (w_Enable / w_Disable, which
  glPopAttrib goes through, and mglLighting); a cap not set since the install (seedState) is read once. The other
  caps are asked as before. Test: gl_bridge_test testCapShadow (no query reaches the fake once known; PopAttrib
  restores the copy and MiniGL's state).
- Game::renderProps' distance test squared 64-bit values for every prop in ~19 x 19 cells (the 68060 multiplies
  64-bit numbers in software): |dx| + |dy| <= range is inside without the squares; otherwise the same test as before
  (same props; PC screenshots identical at 3000 and 6000 frames and driving).

Measured (A4000, frame sections on): gameplay drawing 114-136 ms a frame (one window 177), mean of 557-668 s
~123.5 ms (step 1: ~125); props 22.9 -> 22.5 ms. A small step: the queries were ~2 ms of the frame.
Code review 2 (Sonnet): no blockers or majors; a cap changed inside glBegin (MiniGL refuses it) is now read again
instead of kept (applied, after the A4000 run; no game path does it). Not applied: more test cases (GL_LIGHTING
under CPU lighting, a second install, GL_LIGHTING_BIT pops).

## Later steps

- The ring copies of streamed arrays (EgArraysDraw's copy loop, ~6 % of the CPU): text, sprites, immediate blocks.
- MiniGL's per-draw CPU work (docs/plan-per-draw-restructuring.md), once it shows in the corrected profile.

## Rules

- PC behaviour and images unchanged; Amiga paths gated. No per-frame heap allocation.
- Evergreen_MiniGL: docs in the same change.

## Review log

- Plan review 1 (Sonnet standing in for GLM/Sol): no blockers. Major: storage freed on a resize, and orphans and
  their frees, kept their keys (GL_FASTEST had hidden it): applied (old storage forgotten before the free; orphans
  keep their size). Minor, applied: the static hint left on in the range path; the bridge's comments; the sampler
  reads the layout only for a ready task and takes it from calibration's first frame, and copies the PC with memcpy;
  samples.py labels PC 1; the tests listed above. Not applied: a library-side probe-chain test (the library has no
  host test harness; EgCacheGet already looks past empty slots, checked by reading).
- Code review 1 (Sonnet): no blockers. Major "the first long is FPCR, which can change": it is exec's flag (the dump:
  `ffffffff`, FPCR follows); comments corrected. Major "the highest offset is unproven": the A4000 printed +124 and
  the piles are gone (s18). Minor, not applied: the older-library fallback may send GL_FASTEST twice in one call (a
  resize; a referenced delete), harmless since nothing is cached in between. The 0x0c query sits inside the
  MGL_EVERGREEN block already.
