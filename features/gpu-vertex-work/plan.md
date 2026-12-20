# gpu-vertex-work: move the per-vertex work from the 68060 to the Radeon

## Why

Measured on the A4000 (features/minigl-renderer/plan.md, frame budget, 2026-12-20). Without sound a frame takes
~800 ms. The biggest item is the CPU work inside glBegin..glEnd blocks: **~390 ms a frame for ~25,000 vertices**,
about 15 us per vertex. That is the game's own per-vertex arithmetic plus the bridge's lighting. Drawing those
batched blocks takes another ~130 ms, and the world's draws ~60 ms.

The GPU (Radeon HD 5450, Evergreen) is almost idle. Today it only multiplies each position by the MVP matrix (the
vertex shader built by `BuildVs`, eg_emit.c).

## What runs on the CPU per vertex today (from the code)

| where | per vertex | per frame |
|---|---|---|
| `CharacterModel::draw` (port/src/gfx/character.cpp:662) | skinning with up to 4 bones, for position (12 mul-add per bone) and normal (9 per bone); 3 GL calls | every visible ped, every frame |
| `PropLibrary::drawModel` (port/src/world/props.cpp:240) | 3 int-to-float scales, **5 float divides** (`/32767.f`, `/2048.f`), the batch's node matrix for position and normal, a degenerate test; 3 GL calls | every visible prop, every frame, although the mesh never changes |
| vehicle model draw (port/game/vehicle.cpp:2393) | the same as props | every visible vehicle |
| bridge `imAdd` (amiga/src/gl_minigl_emul.cpp:283) | `litVertex`: normal matrix, sqrt and divides under GL_NORMALIZE, 8-light loop, 4 float-to-byte conversions; `push_back` | every lit immediate vertex |
| bridge `litArrays` (world) | `litVertexK` when a range is relit; the colour array is streamed to VRAM every draw | world draws |
| MiniGL `EgArraysDraw` | copies the batched vertices into the ring (`EgCopyLongs`) | every batched block |

Props and vehicles are static meshes, transformed on the CPU and re-sent every frame. Characters change every frame
only through their bone matrices.

## What the driver already has (from the code)

- **The MiniGL frontend already sends the full GL lighting state** in each draw record. It is left from the R200's
  hardware T&L (radeon3d_records.h:309, r200_state.c:2800). It holds the normal and inverse matrices, the scene
  ambient, the light control, the material and one 31-dword block per enabled light.
- **The Evergreen emitter refuses that state**: `Draw()` fails with stage 0x2101, "not yet: lighting, texgen,
  palette" (eg_emit.c:1499). `EgArraysDraw` refuses lighting and normal arrays (r200_egarrays.c:490). So the bridge
  lights on the CPU (`GlMiniGL_SetCpuLighting`).
- The vertex shader is generated per `VsKey` (eg_emit.c:304). Constants come from kcache bank 0. When only the MVP
  changes between two draws, only the constants are re-sent (eg_emit.c:1515). Many small draws with different
  matrices therefore stay cheap on the GPU side.

## Plan

Each step is measured on the A4000 before the next step starts. A step that does not pay is reverted and noted in
problem.md.

### Step 0: attribute the 390 ms (bridge only, no game change)

- **What `w_Begin` records.** It notes the caller (`__builtin_return_address(0)`) and keeps a fixed table of 32
  sites, with no heap allocation per frame. For each site it accumulates blocks, vertices and seconds from Begin to
  End.
- **The 10 s report.** It prints the top 8 sites, with each address given relative to `&main`. A host script
  resolves them with `m68k-amigaos-nm`.
- **amiga_prof.** It also wraps `CharacterModel::draw` (the mangled name from nm), so the skinning time is direct.
- **drawbench** measures the fixed cost per draw, with `DB_VERTS` 36, `DB_DRAWS` 500, lit and unlit. Steps 2 and 3
  turn one block into many small draws, so this cost decides whether they pay.

Exit: a table of the share of the 390 ms taken by characters, props, vehicles and the rest, plus the cost per draw.
The order of steps 1-3 follows this table.

### Step 1: lighting in the vertex shader (Evergreen MiniGL, branch ctw-dynamic-colors)

The emitter consumes `RADEON3D_DRAW_LIGHTING` for the subset the game uses, and refuses anything else with a new
stage code, as today:

- **Lights:** directional lights only (eye-space position w = 0), no spot, no attenuation, no local viewer, no
  two-sided lighting. The bridge already refuses positional and spot lights (`litPrepare`).
- **Material:** colour material with GL_AMBIENT_AND_DIFFUSE or one of the two. The specular term is computed only
  when the material's specular is non-zero; the game never calls glMaterial, so its specular is the default black.
- **Normals:** the normal matrix and GL_NORMALIZE (DOT3 then RSQ) or GL_RESCALE_NORMAL.
- **Shader key and constants.**
  - The VsKey gains `VS_LIGHT` and a light count of 1 to 8.
  - The constants are the MVP (4), the normal matrix (3), the scene ambient times the material ambient (1), and for
    each light the direction, ambient and diffuse (3 each). That is at most 32, which needs kcache LOCK_2 or a
    second bank.
  - The colour is clamped with `MOV_sat`.
- **EG_EXEC_ARRAYS gains a normal stream.** `EG_ARRAYS_DWORDS` goes from 16 to 18 (`EGA_NORM_GPU`,
  `EGA_NORM_STRIDE`), or interleaved at the byte offset in `EGA_OFFSETS` bits 24-31. The record's length word
  already tells the emitter which form it got.
- **EgArraysDraw.** It accepts lighting and a float3 normal array. The static hint keeps normals resident like
  positions.
- **Fixed-function pipe** (`EgImmediateDraw`, `EgDirectBegin`). It accepts the HW-TCL normal vertex
  (`RADEON3D_EXEC_HW_TCL_NORMAL_VERTEX_DWORDS`).
- **Capability.** It is advertised by a new hint answer, `EG_HINT_HW_LIGHTING` 0x52474c06; `glGetError` stays
  clean when the hint is accepted. The bridge turns CPU lighting off only when the driver says yes.

Bridge (amiga/src/gl_minigl_emul.cpp), with the capability present:

- `GlMiniGL_SetCpuLighting(false)`. The lit-colour cache, `litArrays` and `litVertex` are bypassed. The code stays
  for drivers without the hint.
- `IVtx` gains the normal (36 bytes, still 4-aligned). The batch sets a normal pointer and leaves MiniGL's lighting
  on.

Tests:

- **gl_bridge_test (fake).** The hint is answered and the normal array is passed through. No colour array is
  written for lit draws.
- **Evergreen repo.** A host test of `BuildVs` with `VS_LIGHT`, if the repo's tests can run it. On the A4000, the
  dynamic-colours checker is extended with a lit quad compared against a CPU-lit reference, within 2 colour steps.
- **A4000.** drawbench `DB_LIGHT=1`: the lit cost per vertex should fall from 1.11 us toward the unlit 0.14 us
  (estimated). Then the game's 10 s line, and a screenshot of kena01 against the CPU-lit one.

### Step 2: props and vehicles as resident buffers (game code, Amiga only)

`PropLibrary::drawModel` and the vehicle draw transform a static mesh on the CPU every frame.

- **At model load.** When the renderer asks for it, each `ModelBatch` gets one VBO of triangles: position times
  `scale`, normal / 32767, uv / 2048, with degenerate triangles dropped exactly as the loop drops them.
- **Per batch per frame.** `glPushMatrix; glMultMatrixf(node matrix); glDrawArrays; glPopMatrix`, with the same
  state calls in the same order as today. The per-vertex CPU work becomes zero.
- **Normals.** The node matrix moves the normal through the normal matrix instead of the CPU loop. The result is
  identical when the node matrix is a rotation. The load step checks that it is orthonormal, and a non-orthonormal
  node keeps the old loop.
- **The gate.** A renderer flag, `Gfx_ResidentModels()`, is true on the Amiga host only. The PC build keeps the
  immediate loops bit for bit; the flag is off there.
- **Test:** a ctest with a synthetic model. The VBO path and the loop produce the same triangles in eye space
  (capturing GL), within float rounding. The loop's degenerate-skip rule is kept.

### Step 3: characters, the rigid part resident (game code, Amiga only)

`CharacterModel::draw` skins every vertex with its bone matrices.

- **At load.** Triangles whose three vertices each have a single bone with weight 1, all the same bone, go into one
  VBO per bone in bind pose.
- **Per frame.** `glPushMatrix; glMultMatrixf(bones[b]); glDrawArrays` for each bone group. Only the triangles that
  span bones or blend stay in today's loop.
- **Payoff.** The payoff depends on the rigid share of the triangles. A PC tool over the converted data measures
  that share before any code is written; see the gate below.
- **Draw count.** It grows by about the bone count (up to 128 per model, typically ~20). Step 0's cost per draw
  decides whether it pays.
- **Gate and test.** The same renderer gate as step 2, and a ctest comparing both paths on a synthetic skinned
  model.

Gate: below ~60% rigid triangles, or a per-draw cost that eats the gain, skip to step 4.

### Step 4 (only if steps 1-3 leave characters dominant): skinning in the vertex shader

- **Driver.** A new MiniGL extension: a bone palette (constants, or a buffer fetched by index with
  `SQ_VTX_FETCH` from a GPR), plus per-vertex bone indices and weights as two extra streams. `BuildVs` gains
  `VS_SKIN4`.
- **ABI.** This needs new entry points in the dispatch table (append-only; `dispatch-abi.md`) and in the bridge's
  `gen_gltable.py` EXTRAS.
- **Separate plan.** It gets its own plan with its own review when it is reached.

## Not in this plan

These are measured but outside per-vertex work:

- `Game::tick` costs 34.9 ms per tick, and a slow frame runs 1-7 ticks.
- The mixer and minimp3 take ~56% of the time with sound.
- Streaming spikes.

Even with every one of the 390 ms gone, a frame without sound is ~400 ms (estimated), and the ticks dominate.
**30 fps is not reachable by this plan alone.** The target of this plan is the immediate-mode item, from ~390 ms
down to under ~60 ms a frame.

## Rules that apply

- Every step is verified on the A4000.
- PC behaviour stays bit for bit; the Amiga paths are gated.
- There is no per-frame heap allocation: the VBOs are built at load.
- The Evergreen docs are updated in the same change (`docs/performance.md`, `docs/dispatch-abi.md`).
- Quirks go in `docs/platform-specific.md`.

## Review log
