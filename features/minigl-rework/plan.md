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

## The draw path, measured (2026-12-21; the user chose the full rework, then fewer draws)

MiniGL by stage in gameplay (corrected profile, line-level through the DWARF line table of `-S -g` builds):
EgArraysDraw + cache ~4 % of the CPU without its copies (~10 ms a frame), the emitter 3.8 % (~9.5 ms), GL entry
points ~2.8 % after step 2 (~7 ms), the state capture 2.8 % (~7 ms); the vertex copies ~6 % (~15 ms). The profile
is flat: no line but the copy loop and the command words' VRAM mirror stores (`eg_cp.h:69`, ~0.9 %) above 0.2 %.
Timing build (stage timers, ~19 us each subtracted): per array draw checks ~25 us, capture ~90-100 us, cache
lookups ~40 us, record ~25 us, the emitter's work per record ~107 us. 41 % of draws take a full capture and a full
emit; ~21.6 MiniGL entry calls per draw; ~3 serial bumps per draw.

## Step 3: the emitter emits only the state groups whose header words changed (eg_emit.c Draw)

Today an array record either matches the previous one in every header word but the textures and the MVP (the fast
path: textures, constants, vertex buffers, draw) or re-derives everything (targets, fragment, scissor, textures,
raster, both shaders, both constant sets). Step 3 keeps the fast path and replaces the all-or-nothing choice by a
mask of the groups whose words differ from the previous array record (PrevHdr) in the same buffer:

| group | header words (and record words) | emit |
|---|---|---|
| targets and depth | 2, 3, depth bits of 5 | SetTargets |
| fragment | 14, 5's blend/alpha/suppress bits | EmitFragment |
| scissor | 6-9 | EmitScissor |
| texture 0 / 1 | 4, 11-13 / 15-18 | EmitTexture (as now in the fast path) |
| raster | 37-43 (viewport, depth range, cull, face, point size) | EmitRaster |
| shaders | the VS and PS keys (formats, offsets, texture bits, flat, lit, K.w) | GetShader x2, BindShaders |
| constants | 21-36 (MVP), the lit record's K/A/D, 20 (PS constant) | BindVsConst(N), BindPsConst |

The shaders' keys are computed every time (cheap) and compared with the last bound pair, not derived from word
ranges. Anything outside an array record after another (Draw of the old path, a clear, a new buffer) keeps today's
full path. The emitter's own shadows (Sh, VbufShadow, SampShadow, CoalHdr) are untouched.
Proof: the same command words as today for a synthetic record sequence (a host test of eg_emit.c built for the PC,
if it links without the device, else the A4000: screenshots of the city, props, HUD); emit fast/full counters; the
emitter's stage timer per record; frame sections.

Measured: 75 % of the full emits became deltas (41788 of 55420), and the frame did not move (gameplay mean ~123.6 ms
against ~123.5). The emitter's cost is in what every record writes (textures, vertex buffers, constants, the draw,
mirrored into VRAM), not in deriving the unchanged groups. **Reverted** (no measurable gain). The timing build keeps a
histogram of CurrentContext's callers (the entry calls by GL function, below).

## Step 4: state groups in the capture (r200_state.c, r200_geometry.c)

The capture cache is keyed on one serial that every state call bumps. Each of the ~50 BumpSemanticStateSerial
sites bumps a group serial as well (the groups of step 3); a site not converted bumps all of them, as today. A draw
whose groups changed recaptures only those groups' header words from the cached capture (generalising
R68KPatchCaptureTexture, which already does it for the textures and the MVP). Converted first: the hottest sites of
the timing build's bump histogram.

## Step 5: fewer MiniGL calls a draw from the bridge

~21.6 entry calls a draw at ~1.9 us each. The timing build's histogram of CurrentContext's return addresses, shifted
onto the game's thunks (one offset puts all 27 game-side callers on a return address after a jsr): per draw
glGetFloatv 2.6, glColor4f 2.0, glEnableClientState 1.75, glEnable/glDisable 1.6, glHint 1.3, glVertexPointer and
glTexCoordPointer 1.1 each, glDrawArrays 1.0, glIsEnabled 0.9, glBindTexture 0.8, glGetIntegerv 0.6 (its 32 slots
were full: glPopMatrix and others are missing).

5a, the matrices: the bridge's frustum culling read the modelview and the projection from MiniGL and multiplied them
for every buffer draw, and litPrepare read the modelview for every lit draw (cullDraw was 1.9 % of the CPU). MiniGL's
matrices change only through the generated thunks of the matrix calls: gen_gltable.py's MATRIX set calls
MglBridge_TouchMatrix() (GlMiniGL_Sync, then the bridge's matrix generation bumped); the culling's product and
litPrepare's normal matrix are kept per generation; the install bumps it. Test: the culling reads the modelview once
while no matrix call comes, again after one (the fake keeps no matrices: tests that set its matrices announce it, as
a thunk does). A4000: gameplay mean ~123.5 -> ~122.0 ms.

## Step 6 (measured, not built): vertices written straight into VRAM by the bridge

The streamed ~65 KB a frame are the bridge's batched glBegin blocks (every other draw of the game is a buffer
draw kept resident). The idea: MiniGL lends a VRAM window, the bridge's imAdd stores each vertex there while the game
computes the next, and EgArraysDraw draws from it without copying. A microbenchmark on the A4000 (scratchpad
vstore.c: a P96 screen's bitmap on the board; per vertex the FPU work of a transform and 6 long stores) killed it:
the work with its stores to fast RAM 3.07 us a vertex, to VRAM 6.58 us, a tight copy fast RAM -> VRAM 4.70 us. Stores
spread between work are not hidden: the Prometheus bus takes ~0.6 us a long whatever the CPU does meanwhile.
Writing in place would save ~1.2 us a vertex, ~3 ms a frame. Per frame the bus floor is ~12 ms of vertices and
~6 ms of command words and constants: only fewer bytes or fewer draws lower it.

## Where step 1 of the user's choice ends

Measured, the per-draw work is spread thin (no line above 0.2 % but the copies), the emitter's groups gave nothing
measurable, and the copies are bound by the bus. Done: steps 0, 1, 2, 5a (gameplay drawing ~125-168 -> mean ~122 ms,
windows 112-129 ms). Left in MiniGL, ~1-3 ms each: the capture by state groups (step 4), the rest of step 5 (repeated
colours, pointers, client states, hints from the bridge). The large levers are now draws and bytes: the user's
option 2.

## Step 7: a model's batches that draw alike in one draw (gfx/modelgpu, props.cpp, vehicle.cpp)

The game's 426 models have 2489 batches; neighbours with the same texture, flags, node and alpha are split only by
their visibility masks (with the mask in the key no two neighbours are alike; without it 2489 -> 1255 runs).
PropLibrary::drawModel ignores the masks; Vehicle::render draws the batches its palette's bit selects. The resident
buffer holds the batches' triangles in batch order, so a run of neighbours is one range: Model_BatchRunEnd finds
the run (every batch visible under the caller's mask), Model_DrawBatchesResident draws it at once; the loops' state
calls, the same for every batch of a run, are made once. The same triangles in the same order with the same state:
the same picture. Resident path only (the Amiga); the immediate fallback and the PC draw batch by batch as before.
The world's draws are one per texture already (1 of 608 could join its neighbour; PC count). Test: model_gpu_test
(runs stop at another texture, flags, node, alpha, or a batch the mask hides).

Measured (A4000): props 22.5 -> 22.3 ms: no gain in this scene. New frame sections inside renderProps (kept) and a
counter (not kept): the player's view visits 513 props a frame and draws 11 of them, 31 batches, in 17.2 ms:
~0.55 ms a batch; the walk over the 513 is the other ~6 ms. Kept for the vehicles and other scenes (no measured gain
here).

## Step 8: the bridge's lit draw (gl_minigl_emul.cpp gpuLitDraw, litPrepare)

A prop batch is a lit array draw with a texture change: drawbench (DB_LIGHT=1, DB_TEXTURES=4, 30 vertices) measures
0.43 ms a draw. Its profile (drawbench now times a frame at a time under CTW_SAMPLE, whose clock reads otherwise
pile samples at the draw path's start) put a third in the bridge: litKey 9 %, w_DrawArrays 6.6 %, litPrepare 4.4 %.
- gpuLitDraw built litKey's whole key (85 floats through FPU loads and stores) for K of light 0: litK0 does litKey's
  check and that K with the same arithmetic (the same floats; litKey stays for the CPU path).
- litPrepare did its work (8 enable checks, each light's direction normalised, the caps) for every lit draw: its
  inputs but the matrices change only in rEnable (the lights, GL_NORMALIZE, GL_RESCALE_NORMAL, GL_COLOR_MATERIAL,
  GL_LIGHTING), w_Lightfv, w_ColorMaterial, GlMiniGL_SetCpuLighting, w_PopAttrib and the install: they bump
  g_litInGen, and litPrepare keeps its result while that and the matrix generation stay.
drawbench: 0.43 -> 0.35 ms a lit draw. gl_bridge_test (the lighting tests change lights and caps between draws).
A4000 game: props (the cells' loop) 22.3 -> 21.4 ms, gameplay drawing mean ~122.0 -> ~121.2 ms. Code review (steps 7
and 8, Sonnet): no blockers or majors.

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
