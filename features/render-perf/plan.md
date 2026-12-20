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
