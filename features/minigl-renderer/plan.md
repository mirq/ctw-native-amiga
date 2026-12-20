# Plan: the game's OpenGL on minigl68k / Radeon 9200 (step 7)

## Goal
Draw the game through the user's minigl68k (R200 frontend, ABI 5) at >= 15 fps first on a 68060/75
with a Radeon 9200, using the card's T&L, without rewriting the game's renderers.

## Facts that shape it (measured / documented)
- The port calls GL through glad's pointer table; 105 functions. MiniGL's dispatch
  (libraries/minigl_dispatch.h, `MGLD_gl*`) covers 64 of them directly. Missing: VBOs
  (glGenBuffers/BindBuffer/BufferData/GetBufferSubData), glActiveTexture (-> glActiveTextureARB),
  glCompressedTexImage2D (DXT), glPushAttrib/PopAttrib (11 call sites, ENABLE/COLOR/CURRENT/TEXTURE/
  DEPTH/VIEWPORT/STENCIL bits), glGetTexLevelParameteriv/GetTexParameteriv/GetTexImage, glLightModeli,
  glVertex2s, stencil (gamehud minimap mask), shaders + FBOs (postfx), DrawPixels/RasterPos/PixelZoom
  (only the --shot tool).
- 68k -> card vertex staging ~6 MB/s (docs/performance.md): ~0.8 us per dword. A lit TCL vertex is
  7-10 dwords. Budget at 15 fps: ~66 ms/frame total.
- City: 73k-139k triangles submitted per frame on the PC, only ~500-1,900 visible, in 16-42 draws.
  Immediate mode 11k-33k vertices/frame (HUD, sprites, peds, cars). 24-27 textures per frame.
- Resident vertex buffers (minigl68k_ext.h, LVO -36): 28-byte LE vertices in VRAM drawn with hardware
  TCL from resident 16-bit index lists, *unlit only*, one texture unit, no fog. Store up to ~3.5 MB.
- Textures are stored 16-bit by minigl68k (565 / 4444); the frontend keeps a CPU-side backing copy.

## Design, in stages (each stage ships, measured on the real machine)
### Stage 1: correct picture (bridge)
- `amiga/tools/gen_gltable.py --minigl` generates thunks `glad_glX = mgl_glX` for every function the
  dispatch has (a TU that includes only MiniGL headers, a pointer table indexed in name order; the
  installer TU includes glad). Same generator as the null GL, so the set follows upstream.
- `amiga/src/gl_minigl_emul.cpp` (hand-written): 
  - VBO emulation: buffers in fast RAM; gl*Pointer with a bound ARRAY_BUFFER -> base + offset;
    glGetBufferSubData copies.
  - glPushAttrib/PopAttrib: a stack of the state the game's masks name (enables it touches, blend
    func, alpha func, depth func/mask, colour, bound texture per unit, tex env, viewport), read
    back through MGLD_glGet*/glIsEnabled or shadowed at the setter.
  - Texture info shadow: sizes and filters per name (GetTexLevelParameteriv / GetTexParameteriv);
    GetTexImage -> unsupported (export tool only).
  - DXT1/3/5: decoded on the CPU at upload into 565 / 4444 (the game's DXT textures; dxt.bin).
  - glActiveTexture -> ARB, glVertex2s -> 2f, glLightModeli -> LightModelf, stencil -> no-op
    (minimap not clipped to its circle: listed as a known difference), shaders/FBOs -> fail as the
    null GL does, so postfx is off.
- Acceptance: the user's screenshots of menu, HUD, city by day/night, a car, peds match the PC
  build's frames in layout and colour (not pixel-exact; R200 rasterisation differs).

### Stage 2: performance (T&L, residency)
- Per-draw frustum culling on the CPU before submission (bounding boxes per WorldDraw computed at
  load): cuts 73k-139k submitted triangles to the visible ~2k.
- City blocks as resident buffers: per-vertex fixed-function lighting is evaluated exactly as GL
  does it (one directional light + ambient + colour material), baked into the resident vertex colour
  when a block is uploaded and re-baked when the timecycle light changes beyond 1/255; then
  DrawResidentIndexed (no per-frame vertex traffic). LRU over the ~3.5 MB store; blocks streamed in as
  the game streams them. Draws the extension refuses fall back to stage 1.
- Vehicles/props: same resident path when their model is static (lit by the same light).
- Immediate mode (HUD, sprites, peds): left on the normal path; measure.
- Acceptance: >= 15 fps in the city (frame time from timer.device in an on-screen counter and
  MINIGL_PERF), no visible difference from stage 1.

## Not in scope
Post effects (shaders), the movie player, mods (no DLLs on Amiga).

## Risks
- Lighting bake must match GL's formula (clamp, colour material, ambient) or the city's shading
  changes: unit-test the bake against the formula on synthetic normals.
- The resident store (3.5 MB) vs the city's streamed set; eviction churn when driving fast.
- DXT decode time at load (68060), CPU backing memory of minigl's texture copies (see feature
  data-converter for smaller textures).
- `statichint68k` showed 1 s fence stalls with two texture units: keep the world on one unit.
- No emulator has a Radeon: every stage needs the user's machine (build + run instructions).

## Review log
### 2026-12-19, glm53-plan-reviewer (GLM-5.3) - applied
- BLOCKER: MiniGL rejects glDrawArrays with count > 4096 (MAX_VERTICES, GL_INVALID_OPERATION) and drops
  glBegin/glEnd vertices past 4096 (AddVertex, GL_OUT_OF_MEMORY). Stage 1 adds: glDrawArrays split into <= 4095
  vertex chunks (multiple of 3 for GL_TRIANGLES, 2 for LINES, 4 for QUADS; strips/fans restart with overlap);
  Begin/End accumulation counted in the bridge and flushed (End + Begin) at a primitive boundary before 4096.
- major: frame budget table, with 75 MHz scaling, before stage 2 (below). Stage 2 split into 2a (per-draw frustum
  culling only, measured) and 2b (resident store sized from the measured frustum-intersecting set).
- major: immediate mode 11k-33k vertices x 7-10 dwords at ~6 MB/s = 60-260 ms: the bus floor caps non-resident
  geometry near 14k vertices per frame. Mitigations listed: batch the game's quads into client arrays + one
  glDrawArrays in the bridge, MGL_FLATTRIANGLES for screen-space HUD/text, lower particle counts as a last resort.
- major: the lighting bake is per draw (tint per list, alpha per draw, lit flag per draw), with GL_NORMALIZE and the
  identity modelview of city blocks; rotated vehicles/props stay on the lit TCL path; resident draws need lighting
  off per draw (state churn noted). Re-bakes and block uploads are time-sliced per block (no full-store re-bake in
  one frame); the light is quantised.
- major: MAX_TEXTURES 2048 live names in MiniGL; Assets_Texture never evicts: measure the live count (manifest of
  data-converter) and add eviction if near the cap. PrepareTextures (ext) after block load to avoid draw-time
  upload hitches.
- major: DXT decode in the bridge is only a fallback; data-converter removes DXT from the Amiga data.
- minor: glGetBufferSubData never called (skip); glClearStencil and STENCIL_BUFFER_BIT masked out of glClear;
  glColorMask all-FALSE refused by MiniGL -> no-op (HUD overdraw repaints it); stage 1 acceptance = screenshots.

## Frame budget (15 fps = 66.7 ms; measured on the A4000, 2026-12-20)
Measured in game, mission kena01, city after the intro, Evergreen minigl68k (ctw-dynamic-colors). Sources: the
Amiga build's 10 s stderr lines (bridge timers, frames, draws), amiga_prof.cpp (streaming), drawbench, the
headless benchmark. Audio off unless stated; a frame is ~800 ms (1.25 fps).

| item | source | measured | budget at 15 fps |
|---|---|---|---|
| Game::tick() | headless benchmark (600 walking ticks); a frame runs 1-7 ticks | 34.9 ms per tick | over budget by itself at 2+ ticks |
| world (culled, resident, kept lit colours) | 10 s line: glDrawArrays time, 15 draws / ~7,000 vertices | ~60 ms/frame (drawbench: 53 ms for 45,000 lit vertices) | about 1x |
| immediate mode: the batched draws | 10 s line: Begin/End blocks drawn as one array | ~130 ms/frame (~45 blocks, ~25,000 vertices) | 2x |
| immediate mode: the game's per-vertex work in the blocks | 10 s line: glBegin..End minus the draws | ~390 ms/frame (character skinning on the CPU, the bridge's lighting) | 6x |
| present (fullscreen 16-bit) | 10 s line: swaps | ~10 ms/frame | fits |
| world streaming (block builds) | amiga_prof.cpp | 0.4 s per block build; 0 per frame once the area is loaded | spikes only |
| sound mixer (audio thread, above the game) | 10 s line: callback time | ~56% of the time (minimp3 at 22 kHz mono is 30% of the CPU) | over budget by itself |
| total | | ~800 ms/frame without sound, ~2.2 s with | 12x-33x over |

30 fps (33.3 ms) is out of reach on the 68060 without cutting the game's own CPU work (skinning, ticks) and the
music decoding: see features/hardware-acceptance/results.md for what was done and what is left.
| uploads / re-bakes (time-sliced) | | ? |
