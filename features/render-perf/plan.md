# render-perf: the frame's drawing on the A4000

## Why

After game-logic-perf, a gameplay frame in KEN_A01 is ~400 ms: drawing ~280 ms, logic ~97 ms. The bridge's own
timers and the frame sections could not say where inside drawing the time goes: every one of their clock reads
costs ~33 us and the driver's tick counters distort what they measure (drawbench: 0.25 ms a draw untimed, 0.36 ms
with the driver's timers).

## Step 0: a sampling profiler (amiga/src/amiga_sampler.cpp, amiga/tools/samples.py)

`CTW_SAMPLE=1`: a task at priority 10 wakes every ~2 ms (timer.device UNIT_MICROHZ) and, with interrupts off,
copies where the game's task was preempted. The PC's place in exec's saved frame is calibrated at start-up (the
task spins in a known function; the lowest offset whose values fall inside it and change; +12 on this machine).
`CTW_SAMPLE_FROM`/`_TO` (seconds) choose the window written to `T:ctw.samples`; the Amiga posts it to the PC
(`wget --post-file`). samples.py places PCs with nm plus each object's static functions from the link map (the
hunk linker drops local symbols; `-Wl,-Map`), the driver's through its own map.

Found while building it:
- Every clock read wakes the sampler early (timer.device services the due request), so samples pile up right
  after clock reads. Profile with `CTW_PROF=0`, which now also turns off the GL bridge's per-call timers
  (`GlMiniGL_SetTiming`).
- Double-precision FPU immediates are not trapped on this 68060 (timed: as fast as a memory operand).

## Profile (gameplay, 100 s, CTW_PROF=0)

| where | share of the frame |
|---|---|
| bridge `cullDraw` | 15.8 % |
| MiniGL `CapturePendingDrawState` | 18.0 % |
| MiniGL `Draw`, `MultiplyMatrix`, `PackColor` | 7.7 % |
| bridge `w_DrawArrays`, `imAdd`, `w_End`, `gpuLitDraw` | 12.3 % |

The log's culling line: 534,531 buffer draws dropped as outside the view against 38,007 drawn over the run.
WorldRenderer::render issues every draw of every loaded block, each with ~7 state calls (texture, cull face,
lighting, depth mask, colour) that reach MiniGL, then `glDrawArrays`, where the bridge reads both matrices back
(`glGetFloatv`), multiplies them and tests the draw's box; 14 of 15 are then dropped.

## Step 1: cull the world's draws in WorldRenderer::render (Amiga only)

- `WorldDraw` gets `lo[3]`, `hi[3]`: its vertex range's box, filled in `upload()` (the vertices are freed there).
- `WorldRenderer_SetDrawCulling(bool)` (the host turns it on with the water culling). Then `render()` reads the
  projection and modelview once (as renderWater does), and a draw whose box lies wholly outside one clip plane
  (`WorldRenderer_BoxOutside`, the bridge's and TileOutside's conservative test over 8 corners) is skipped before
  any of its GL calls. What GL would clip away completely is all that is skipped.
- GL state after the loop stays what the uncut loop leaves: if the last draw that would have set the colour and
  texture was skipped, its `glColor4f` and texture binding are issued after the loop. (Everything else the loop
  sets is reset after it.)
- The PC never turns it on: its GL call sequence is unchanged.
- Test: `WorldRenderer_BoxOutside` cases in tests/water_cull_test.cpp (inside, straddling a plane, wholly outside
  each side, beyond the far plane). A4000: the culling line's dropped count falls toward 0, the 10 s fps, a
  sampler profile.

## Step 1 measured (A4000, KEN_A01, audio off, frame sections on as before; 2026-12-20)

| | before | culled in WorldRenderer |
|---|---|---|
| gameplay | 2.0-2.6 fps | **2.6-3.35 fps** |
| city cutscene | 5.4-5.7 fps | **7.5-8.4 fps** |
| render (all), gameplay | 278 ms/frame | 193 ms/frame |
| world.render | 206 ms/frame | 124 ms/frame |
| draws the bridge dropped (whole run) | 534,531 | 33,710 |

PC: forced on in a scratch build, the screenshots at `--newgame` frames 1500, 2200, 3000, 6000 and a 2500-tick drive
are identical to off; it culled ~93 % of the world's draws there. Off (the PC's setting): the same images as before.

## Step 2: MiniGL's lighting stays off while the bridge lights (amiga/src/gl_minigl_emul.cpp)

The driver's own counters (the PERF_TIMING build, one run) name what makes MiniGL rebuild its whole draw state
(`CapturePendingDrawState`, 17 % of a frame): the bumps of its state serial come from `glEnable` 139,642 and
`glDisable` 139,640 times, in pairs, and 64 % of the full rebuilds follow a `glEnable`. The bridge lights every lit
draw itself (the vertex shader, else the CPU) and turned MiniGL's `GL_LIGHTING` off before each such draw and on
after it, so the next draw always found a changed state. (The bump addresses are relative to the inlined bump:
one constant puts all ten right after a call in GTACTW, the thunks of glEnable, glDisable, glDepthMask,
glBindTexture, glBlendFunc.)

While the bridge lights (`g_lit.cpu`), the game's `GL_LIGHTING` is a shadow (`capEnabled`, PushAttrib/PopAttrib
through it) and MiniGL's is changed only when it must differ (`mglLighting`): off for a draw the bridge lights, as the
game set it for a lit draw the bridge leaves to MiniGL (`unlitDrawLighting`: a positional light, two-sided
lighting). `GlMiniGL_SetCpuLighting` hands the state over in both directions. Lighting itself stays where it was: the
array draws in the Radeon's vertex shader (gameplay: 1,400-1,960 draws per 10 s, 0 vertices on the CPU, 0
refused); lit glBegin blocks are counted now ("lit on the CPU in glBegin blocks") to see whether they matter.

Test: gl_bridge_test, two lit draws in a row reach MiniGL with no GL_LIGHTING call (`lightingCalls`); the checks that
expected MiniGL's lighting back on after a lit draw now expect it off with `glIsEnabled` still true.

## Step 3: a box per block first (port/src/world/worldrenderer.cpp)

`WorldRenderer_BoxOutside` per draw was 6 % of a frame. Each block keeps the box of all its vertices; a block wholly
outside skips its draws without their own test. Every draw in such a block is outside too, so the decisions are the
same. PC, forced on: the same screenshots (frames 1500, 3000, 6000, a drive).

## Step 4: each draw visited once; lamps culled (port/src/world/worldrenderer.cpp)

- `render()` walked every draw of every block for each of the 12 render lists (3.6 % of a frame in its own code).
  Each block now keeps its draws grouped by list, each list in draw order (`byList`, `listStart`, filled in
  `upload`): the same draws in the same order, the same GL calls, on the PC too.
- `renderLights` drew every lamp of every loaded block through glBegin (one block of ~2,300 vertices a frame: 30 ms
  in the bridge's site report). With the draw culling on, a lamp whose glow and streak, or whose core, lie wholly
  outside one clip plane (a box around the sprite centre: each corner of a camera-facing quad is within |sx| + |sy|
  of it on every axis) is skipped; the current colour and texture coordinate after glEnd are put back when the last
  core was skipped. PC, forced on, `--hour 23`/`--hour 2` scenes and a night drive: the same screenshots; 98 % of
  lamps skipped.

## Steps 2-4 measured (A4000, KEN_A01, audio off, frame sections on; 2026-12-20)

| | step 1 | steps 2-4 |
|---|---|---|
| render (all) | 193-203 ms/frame | **152.7 ms/frame** |
| world.render | 124-130 ms/frame | 82 ms/frame |
| glDrawArrays in the bridge, per 10 s | 2.1 s | 1.1 s |
| gameplay | 2.6-3.35 fps | 3.9 fps |
| CPU lighting (array draws / glBegin blocks) | 0 / 0 vertices | 0 / 0 vertices |

The lamp block still costs ~21 ms a frame for 536 vertices: the loop's own work over all ~570 lamps (next: a box per
block's lamps). The HUD is ~35 ms a frame, ~2 ms per glBegin block (MiniGL's state capture after each state change).

Sampler note: on the 68060 the samples of a function gather on the instruction after an FPU instruction (FPCR is
0 in the game, checked; no traps): read the profile per function, not per instruction.

## Step 5: the lamps' test as a sphere against the clip planes

`WorldRenderer_BoxOutside` (8 corners) for every lamp was ~5 % of a frame. `WorldRenderer_ClipPlanes` takes the 6
planes from the frame's matrix once (unit normals); a lamp's sprites (each corner within r of the centre on every
axis, so within r * sqrt(3)) are skipped when the sphere lies wholly beyond one plane: one dot product per plane.
Tests: plane cases in water_cull_test (inside, crossing an edge, wholly outside each side, behind the camera).
PC, forced on: the same night screenshots. A4000: world.render 82 -> 71 ms a frame, the lamp site 0.83 -> 0.40 s
per 10 s; render ~150-157 ms a frame (the scene varies), gameplay 2.9-4.1 fps.

Not done (measured, for the next steps): a lit 3-vertex draw costs 0.42 ms in drawbench against 0.25 ms unlit
(MiniGL's lit records take no emitter fast path); a batched glBegin block costs 2-3 ms in the HUD (each one a MiniGL
draw with a full state capture after the texture and blend changes between them): merging consecutive blocks
that no state change separates would remove most of them.

## Step 6 (plan): consecutive glBegin blocks as one MiniGL draw (amiga/src/gl_minigl_emul.cpp, tools/gen_gltable.py)

A batched block (imBatchDraw) is one MiniGL draw: 2-3 ms each in the HUD, ~55 a frame, most of it MiniGL's state
capture after the state calls between blocks, many of them redundant or undone before the next block (the font
enables GL_TEXTURE_2D, binds, enables blending before each string and disables texturing after it).

1. **Lazy state.** For GL_TEXTURE_2D (per unit), GL_CULL_FACE, GL_ALPHA_TEST, GL_DEPTH_TEST, the depth mask, the
   blend function, the alpha function and the texture binding the bridge keeps the game's wanted value and MiniGL's
   applied value; a call only changes the wanted one. `applyLazy()` sends the differences, and runs before every
   call that reaches MiniGL other than a pure query (below). GL_BLEND keeps its colour-mask emulation and is only
   filtered when the call would not change MiniGL's state. Reads go to the wanted value: `capEnabled`, PushAttrib,
   PopAttrib, glGet* of those (answered from the shadow).
2. **The flush hook.** gen_gltable.py puts `MglBridge_Touch()` first in every generated thunk (and the extras)
   except the pure queries (glGetError, glGetFloatv, glGetIntegerv, glGetBooleanv, glIsEnabled, glGetString,
   glIsTexture). Touch draws a pending block, then applies the lazy state. Host calls that bypass the thunks
   (mglSwitchDisplay in OS_ScreenSwapBuffers, Host_Shutdown) call it first.
3. **Merging.** w_End of a batched block leaves it pending (its draw state = the applied state after applyLazy at
   its Begin). w_Begin with a block pending appends to it when the mode is the same and GL_TRIANGLES or GL_QUADS
   (whole primitives concatenate), the lit flag is the same, nothing reached MiniGL since (no Touch: a flag the
   flush clears) and the wanted lazy state equals the applied one; else Touch, then a new block. The current
   colour, texture coordinate and normal MiniGL gets after a block (imBatchDraw's put-back) move to the flush;
   glGetFloatv(GL_CURRENT_COLOR) is answered from the shadow (MiniGL's lags while a block is pending).
   drawArraysSplit already cuts a merged block over 4096 vertices at whole primitives.

Order of everything MiniGL draws is unchanged: a pending block is drawn before any other call reaches MiniGL. Tests
(gl_bridge_test, the fake driver): two font-like blocks separated by redundant/undone state calls reach the fake as
one draw with all their vertices in order; a matrix call or a real state change between them gives two draws in
order; glGetFloatv(GL_CURRENT_COLOR) inside the pending window; glReadPixels/swap flush; PopAttrib restoring a lazy
cap; a merged block over 4096 vertices. A4000: glBegin blocks per frame reaching MiniGL, the HUD section, fps.

## Step 6 as built, and step 7 (the driver), measured (A4000, KEN_A01, frame sections on; 2026-12-21)

Built after plan review 5 (two blockers: the hook re-entering itself through the bridge's own calls, and shadows
changing before a thunk runs): `GlMiniGL_Sync` (a held-back block drawn, then the deferred state applied) is
guarded against re-entry and called at the top of every bridge wrapper except the attribute setters, the queries,
the block calls and the deferred setters; `MglBridge_Touch()` in every generated thunk except the pure queries
covers the calls the game makes straight to MiniGL (matrices, glReadPixels, ...). Deferred: unit 0's GL_TEXTURE_2D,
binding and texture mode; GL_CULL_FACE, GL_ALPHA_TEST, GL_DEPTH_TEST; blending and its function outside the colour
mask emulation; the depth mask. Reads answer the wanted values. Code review 5: two majors applied (a block is cut
to whole primitives at glEnd from its own start, so a short tail cannot shift a merged block's primitives -- it
showed as a grey bar on screen; a merged block reopened is not pending, so a call reaching MiniGL inside it cannot
draw half of it), the held-back draw timed again.

Step 7 (Evergreen_MiniGL d7a1f9f): lit array records take the emitter's fast path after a lit one with the same
K.w. drawbench: 0.42 -> 0.39 ms a lit draw.

| | merging off | merging on |
|---|---|---|
| glBegin blocks a gameplay frame | ~54 MiniGL draws | ~36 (18 merged) |
| city cutscene, render (all), mean of 11 windows | 84 ms | 81 ms |
| the heaviest window (437 s) | 562 ms | 408 ms |
| gameplay windows (540-580 s) | 157-216 ms | 146-212 ms |

Screenshots with it on and off are the same (the square radar is the Amiga's without a stencil buffer, both ways).
A MiniGL draw saved is worth ~0.3 ms: the glBegin site times (2-3 ms a block) include the game's own work between
glBegin and glEnd. What is left in a gameplay frame's drawing is mostly MiniGL's per-draw work (~0.45 ms on ~85
draws: the state capture after real state changes, the record, the ring copy) and the game's CPU work around the
draws.

## Step 8: where a gameplay frame's drawing goes (finer frame sections), and canSee once per pass

Laps inside WorldRenderer::render and around the HUD parts (2026-12-21, 630 s, render 211.5 ms a frame):
world blocks of render lists 0-1 (the opaque city) 68.9 ms, lists 2-11 11.1, water 1.1, props 31.5, lamps 7.4;
markers/skidmarks/vehicles 28.6; HUD: gameplay (radar, meters) 18.9, mission (fade, objective line) 12.1; prop
lights 8.9; effects 9.0. The bridge's glDrawArrays took 2.5 s per 10 s in this run against 1.1-1.2 s in the runs
before, with the same draws (49, 64 k vertices): the first draws of a frame look like waits for the GPU or the ring,
to be measured inside the driver.

`Game::canSee` took the camera, a tanf and two square roots for every prop: `viewCone()` takes them once per
renderProps pass and `canSeeIn` tests with the same expressions (the same results; PC screenshots identical).

## Step 9: GPU waits measured; the resident-array cache 16 MB (Evergreen_MiniGL aa5963f)

The 10 s report now prints MiniGL's GPU fence waits (glGetIntegerv 0x52474c08/09): 0-4 waits per 10 s, ~0 ms a frame
in gameplay. The frame is CPU-bound; the swings of the world's draw time are not GPU waits. drawbench (new
DB_TEXTURES, DB_TOGGLE): a lit 3000-vertex draw 0.49 ms, with a texture change 0.55, plus culling toggled 0.63 --
the world's ~49 draws are ~30 ms of MiniGL and bridge work. The 4 MB resident-array cache was emptied 26 times a
session (each time waiting for the GPU and copying every array again): 16 MB, 5 times. Gameplay drawing 148-215 ->
141-187 ms a frame.

## Step 10: the props' per-frame lookups

With the 16 MB cache the opaque city's draws are ~17 ms (the 69 ms was the 4 MB cache emptying). The props were
next (prop lights 8.8 + props 29.5 ms a frame): `PropLibrary::lights` scanned the whole light table for every prop in
range (now a per-prop index in table order, built at load), `PropLibrary::radius` looked the model up in a map for
every prop (now cached after its first call, which still loads the model then), and renderProps' distance test
squares 64-bit values for every prop (a one-axis check first). The same lights, radii and props; PC screenshots
identical by day and at night. A4000: prop lights 8.8 -> 5.7, props 29.5 -> 26.8 ms; gameplay drawing 135-178 ms.

## Step 11: strips and fans join merged blocks

Of ~57 glBegin blocks a frame only 7 joined the one before; ~22 were refused because they were triangle strips or fans
(DrawSheetSprite: every particle sprite a 4-vertex strip, ~20 a frame, each its own MiniGL draw). w_End now rewrites a
held-back strip or fan as a triangle list (each triangle keeps its winding and its last, flat-shading vertex, in order)
and holds it as GL_TRIANGLES, so the next one joins it. A4000: ~30 blocks a frame joined (was 7); "script props,
vehicle lights, particles, effects" 13.2 -> 7.1 ms a frame; the bridge's glBegin..End time 1.5 -> 1.1 s per 10 s.
Code review (Sonnet standing in for GLM/Sol): no blockers or majors; the fake's vertex capture now skips buffer
offsets, and a strip-then-quads test was added.

## Step 12: a model's resident batches share one array setup

11 props a frame cost ~23 ms and the props and vehicles made ~85 resident batch draws a frame. Each batch bound the
model's buffer, enabled three arrays, set three pointers and pushed its node matrix, then undid it all: ~20 GL calls
around one draw. Model_DrawBatchResident now leaves the arrays set up for the model's next batch (Model_ResidentEnd
after the callers' loops, before a glBegin fallback and before a buffer is built) and draws an identity node without a
matrix of its own. A4000: props 27.5 -> 23.5 ms a frame; props and cars drawn as before (screenshot). Code review: no
blockers or majors; gpuFor puts the arrays away before it builds a buffer.

## Step 13: glColor*ub without divisions; bytes kept for batched vertices

Text and sprites send glColor4ub per vertex: the bridge divided each byte by 255 (four FPU divisions a call) and
the batch turned the floats back into bytes for every vertex. A table of i / 255.0f (filled at run time with the
same expression, so the same FPU rounding) replaces the divisions, and while the current colour came from bytes an
unlit batched vertex takes them as they are (toByteF(i / 255.0f) == i). The same colours and the same vertex bytes
(gl_bridge_test). A4000: mission HUD (objective, help box) 16.6 -> 14.7 ms a frame, ~30 -> ~27 ms under cutscene
subtitles. Tried and reverted (no effect): MiniGL light and material calls not bumping the state serial while its
lighting is off (full captures 43.5 % -> 41.6 % of draws, no change in time).

## Step 14: the radar's circle from a table

disc() and meterArc() worked out sin and cos of i * 2 pi / 64 every frame: ~520 libm calls (the 68060 has no FPU
sine). A table filled once with the same expressions gives the same floats. PC screenshots identical. A4000: gameplay
HUD (radar, meters) 14.2 -> 12.3 ms a frame.

## Rules

- PC behaviour and images unchanged; Amiga paths gated. No per-frame heap allocation.
- docs/platform-specific.md: the sampler, the clock-read bias.

## Review log
- Plan review 1 (Claude Sonnet): no blockers. Skipping before the state calls is invisible (every later draw and
  every later pass sets its own state); the colour and texture restore after the loop is kept anyway (cheap).
  Major: textures load lazily in `Assets_Texture`: a culled draw still calls it, so loads happen in the same frame
  as before. Minors: the new fields have initialisers and go last (worldmap.cpp's brace init gives 6 values); the
  picking debug pass stays uncut; the culling switch is on by itself, not tied to the resident-buffer setting.
- Code review 1 (Claude Sonnet): no blockers. Majors applied: the sampler task's `tc_MemEntry` initialised
  (RemTask walks it); `atexit(AmigaSampler_Stop)` for exits that skip Host_Shutdown; the stack copy and the caller
  scan clamped to `tc_SPUpper` and done outside Disable. Minors applied: the sample buffer freed when calibration
  fails, a message when the file cannot be written, one `Assets_Texture` per draw (in the PC's order when off).
  Noted: samples.py places only one-line `.text` map entries and `t` symbols (enough for these builds).
- Code review 2 (Claude Sonnet, steps 2-3): no blockers or majors. Minor applied: tests of the reverse transitions
  (a light the bridge cannot do after a lit draw reaches MiniGL lit; then the bridge's own again; glDisable).
- Code review 3 (Claude Sonnet, step 4): no blockers or majors. With the culling off the GL calls are unchanged; the
  sprite boxes cover each quad (camera right/up are unit vectors); the state after glEnd is the uncut block's;
  byList visits each list's draws in draw order.
- Plan review 5 (Claude Sonnet, step 6): blockers (hook re-entry; shadows changed before the thunk) and majors
  (colour calls between blocks, unit switches, reads of deferred state, host calls) applied as described in "Step 6
  as built".
- Code review 5 (Claude Sonnet, step 6): no blockers; majors applied (whole primitives per block; a reopened merged
  block not pending). Minors noted: glGetError and GL_CURRENT_NORMAL/TEXTURE_COORDS queries are not synced (the
  game reads neither while a block is held back); w_ActiveTexture past kUnits predates this.
