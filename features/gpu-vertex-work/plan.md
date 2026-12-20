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
  changes between two draws, only the constants are re-sent (eg_emit.c:1515). This holds for unlit draws only:
  that test compares header words 2..43, and the lighting words after 43 are never compared. A lit draw whose
  lights or normal matrix changed would reuse stale state (step 1 fixes this).
- The game lights with GL_LIGHT0 only (worldrenderer.cpp:402, plugins.cpp:219), with GL_NORMALIZE on wherever it
  lights (worldrenderer.cpp:404, vehicle.cpp:2335, character.cpp:638).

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
- **drawbench** measures the fixed cost per draw, with `DB_VERTS` 36, `DB_DRAWS` 600, unlit first, and lit again
  after step 1. The lit cost includes the constant upload; the cost also includes the bridge's `cullDraw` (two
  GetFloatv and a 4x4 multiply). Steps 2 and 3 turn one block into many small draws (step 3: meshes x bones, about
  600 a frame for 30 peds), so this cost decides whether they pay.

Exit: a table of the share of the 390 ms taken by characters, props, vehicles and the rest, plus the cost per draw.
The order of steps 1-3 follows this table.

### Step 1: lighting in the vertex shader (Evergreen MiniGL, branch ctw-dynamic-colors)

Steps 2 and 3 depend on this step for their lit batches. Without it, a resident batch is lit by the bridge's
`litArrays`, whose cache key follows the modelview, so moving vehicles and peds would be relit on the CPU every
frame.

The emitter consumes `RADEON3D_DRAW_LIGHTING` for the subset the game uses, and refuses anything else with a new
stage code, as today:

- **Lights:** at most 2 directional lights (eye-space position w = 0); the game uses one. No spot, no
  attenuation, no local viewer, no two-sided lighting; more lights, or any of these, are refused with a new stage
  code. The bridge already refuses positional and spot lights (`litPrepare`). The light direction is normalised
  as `litPrepare` does it, in the driver when it fills the constants, not per vertex.
- **Material and colour:** colour material with GL_AMBIENT_AND_DIFFUSE or one of the two, from the **current
  colour** (a constant). A lit draw with a colour array is refused, as the bridge ignores one today. The output is
  rgb = clamp01(scene ambient x ca + sum(light ambient x ca + max(N.L, 0) x light diffuse x cd)) and
  alpha = clamp01(cd alpha), the formula of `litVertex`. The constants change with each batch's glColor (props
  set the alpha per batch). The specular term is refused when the material's specular is non-zero; the game never
  calls glMaterial, so its specular is the default black.
- **Normals:** the normal matrix and GL_NORMALIZE (DOT3 then RSQ) or GL_RESCALE_NORMAL.
- **Shader key and constants.**
  - The VsKey gains `VS_LIGHT` and a light count of 1 to 8.
  - The constants are the MVP (4), the normal matrix (3), the folded ambient term (1), the diffuse colour and
    alpha (1), 0/1 helpers (1), and for each light the direction and its diffuse x cd (2 each). That is at most 14
    for 2 lights.
  - Today the constant buffer is 16 dwords (`BindVsConst`, eg_emit.c:1298), and `SQ_ALU_CONST_BUFFER_SIZE_VS_0`
    is fixed at 1 (eg_emit.c:1308, 2069). `BuildVs` has a fixed ALU count of 16 and `KCACHE_LOCK_1`
    (eg_emit.c:249-325). All of these become parametrised: the ALU count per key, and LOCK_2 when needed.
  - The output is clamped with the `_sat` modifier (rgb and alpha).
  - **The fast path's same-state test** (eg_emit.c:1507) also compares the lighting words after 43. When only the
    MVP, the normal matrix or the colour changed, it re-binds the constants instead of the full state.
- **EG_EXEC_ARRAYS gains a normal stream:** a new record type `EG_EXEC_ARRAYS_N` with 18 descriptor dwords
  (`EGA_NORM_GPU`, `EGA_NORM_STRIDE`). When interleaved, the normal's byte offset goes in `EGA_OFFSETS` bits
  24-31. The emitter finds the descriptors after the header's real length (the lighting header is longer than
  `RADEON3D_EXEC_DRAW_HW_TCL_HEADER_DWORDS`), and the length check at eg_emit.c:1505 uses that length.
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

- **gl_bridge_test (fake).** The fake answers `EG_HINT_HW_LIGHTING`. Lit draws then reach it with lighting on,
  the normal array set and no colour array. Without the answer the CPU path stays, as the existing tests check.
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
  identical when the node matrix is a rotation, or a rotation and a uniform scale under GL_NORMALIZE (on for
  vehicles). Vehicle door and debris nodes are recomputed every frame (vehicle.cpp:2340-2377). So the check runs
  per batch per frame (3 dot products), and a node that fails it is drawn with the old loop for that frame. Each
  NodeMatrix becomes column-major as m[c*4+r] = r[r][c], m[12+r] = t[r].
- **Shared.** The VBO is shared by every instance of a Model. The vehicle `inst` mask and `dead_` stay per-batch
  state, as now: `dead_` only turns GL_LIGHTING off. Nothing writes a model's `verts` at run time (checked in
  review). Props and vehicles share one builder, because both loops apply the same `i & 1` swap and the same three
  same-position skips (props.cpp:244-248, vehicle.cpp:2395-2399).
- **Culling.** A resident batch gets the bridge's `cullDraw` box test for free.
- **The gate.** A renderer flag, `Gfx_ResidentModels()`, is true on the Amiga host only. The PC build keeps the
  immediate loops bit for bit; the flag is off there.
- **Test:** a ctest (it runs in `ctest`) with a synthetic model. The VBO path and the loop produce the same triangles in eye space
  (capturing GL), within float rounding. The loop's degenerate-skip rule is kept.

### Step 3: characters, the rigid part resident (game code, Amiga only)

`CharacterModel::draw` skins every vertex with its bone matrices.

- **At load.** A triangle is rigid when each of its three vertices has `weights[0] == 1` after the `w /= sum` at
  character.cpp:252 and the other weights 0, all on the same bone. Rigid triangles go into one VBO per (mesh,
  bone) in bind pose.
- **Normals.** The loop moves normals by the bone matrix itself (character.cpp:667-676); GL uses the inverse
  transpose of modelview x bone. Under GL_NORMALIZE (on, character.cpp:638) these agree when the bone is a
  rotation times a uniform scale. That is checked per bone per frame, and a bone that fails is drawn by the loop
  that frame.
- **Order.** The rigid groups are drawn before the leftover loop, so triangles within a mesh are drawn in a
  different order. With depth test and alpha test (no blending, character.cpp:642-645) the picture is the same
  except for exact depth ties. This is Amiga-only and accepted.
- **Per frame.** `glPushMatrix; glMultMatrixf(bones[b]); glDrawArrays` for each bone group. Only the triangles that
  span bones or blend stay in today's loop.
- **Payoff.** The payoff depends on the rigid share of the triangles. A PC tool over the converted data measures
  that share before any code is written; see the gate below.
- **Draw count.** It becomes meshes x bones per ped, about 600 a frame for 30 peds. Step 0's lit cost per draw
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

### Plan review 1 (2026-12-20, Claude Sonnet standing in for GLM/Sol)

No blockers. Seven majors, all applied:

1. Steps 2 and 3 need step 1, or resident lit batches are relit on the CPU every frame through `litArrays`. The
   dependency is now stated.
2. The emitter's MVP-only fast path compares header words 2..43 only, so lit draws would reuse stale lighting.
   Step 1 now extends the compare and re-binds the constants.
3. The per-draw cost of lit draws is higher: a constant upload and a 16-dword `BindVsConst` with a fixed buffer
   size. These are parametrised, and step 0 measures the lit cost as well.
4. Eight lights do not fit the constants. The game uses GL_LIGHT0 only (checked), so `VS_LIGHT` is capped at 2
   lights and the rest refused.
5. The colour source is now spelled out: the current colour, no colour array, the constants changing per batch,
   and alpha = clamp01(cd alpha).
6. The light direction is normalised in the driver, and rgb and alpha are both clamped.
7. Bone normals use the bone matrix and not the inverse transpose. There is now a per-bone, per-frame check, and
   the rigid test is stricter.

Minors applied:

- The draw count is meshes x bones (about 600 a frame).
- The triangle order change is accepted on the Amiga only.
- Vehicle node matrices are per frame, and the check now runs per frame.
- There is one shared builder for the winding and degenerate rules.
- `cullDraw` is counted in the per-draw cost.
- The normal stream is fixed as a new record type with 18 dwords.
- The fake driver covers the hint, and the ctests run in ctest.

## Measured (A4000, HD 5450, Evergreen minigl68k ctw-dynamic-colors, audio off, kena01), 2026-12-20

### Step 0: where the glBegin time went

City cutscene, 13 frames per 10 s, 1.28 fps; the 10 s report's glBegin sites, resolved with nm:

| site | per frame | vertices/frame | us/vertex |
|---|---|---|---|
| `Vehicle::render` | 172 ms | 5,000 | 34 |
| `PropLibrary::drawModel` | 170 ms | 5,100 | 33 |
| `WorldRenderer::renderWater` | 162 ms | 13,400 | 12 |
| everything else | < 20 ms | | |

`CharacterModel::draw` was not among the top 8: peds are sprites here, so step 3 (character skinning) does not pay
for this scene and was not started. Each batched vertex costs ~5 us in MiniGL itself (the copy into the VRAM ring
over the PCI bridge), so the plan's order changed: vertices that are not sent at all come first.

### Results

| change | city cutscene | glBegin vertices/frame |
|---|---|---|
| start | 1.22-1.30 fps | ~24,000 |
| attributes not forwarded inside batched blocks | 1.25-1.44 fps | ~24,000 |
| + props and vehicles resident (step 2) | 1.8-2.18 fps | ~14,600 |
| + water tiles outside the view not sent | **2.73-2.98 fps** | ~2,000 |

In gameplay after the cutscene (0.8-1.0 fps), glDrawArrays now takes ~540 ms a frame: 63,000 vertices in 73 draws,
and nearly every lit range is lit again each frame ("kept 0, lit again ~600" per 10 s). The bridge lights them on
the CPU, because the light colour and the view change. Step 1 (lighting in the vertex shader) is the next item.

Code review 1 (Claude Sonnet standing in for GLM/Sol): no blockers. These were applied:
- the PC no longer calls glIsEnabled per batch;
- an empty model gets no buffer;
- the bridge test is exact (attribute calls == 3).

These were noted:
- A resident draw leaves the client arrays off and buffer 0 bound. Every array draw in the game sets its own state
  first, and no model is drawn inside the world's array window.
- The first draw of a model creates a buffer, and the bridge then forgets the resident spans (`egForget`): a
  one-time hitch per model.
- The lit cache relights each instance with its own orientation: the gain of step 2 is the transform and the bus
  bytes, not the lighting (that is step 1).

Code review 2 (water culling, Claude Sonnet): no blockers, no majors.
- Strip joins: verified degenerate whichever tiles are skipped.
- The P x V product: verified column-major.
- The clip test: exact, so conservative.
- Minors applied: the test comment; the includes in host_amiga.cpp.
- Minor not applied: the P x V product inline in renderWater has no test of its own.

## Step 1, revised (2026-12-20): object-space lighting in the vertex shader

The measurements change step 1's design:
- the game lights with one directional light;
- the bridge already computes, per draw, the light direction in object space, K = M^T L (litKey), with the
  normalisation scale folded in;
- the bridge also computes the colour terms.

So the shader needs neither the normal matrix nor GL's lighting header. Per vertex:

    rgb   = clamp(A + max(n . K, 0) * D)       A = scene ambient x ca + light ambient x ca, D = light diffuse x cd
    alpha = clamp(cd alpha)

This is litVertexK's arithmetic without its per-vertex 1/|n|. The bridge uses this path only for ranges whose
normals are unit length within 1e-3: it checks each range once, when the range is first lit, and keeps the result.

**Driver (Evergreen_MiniGL, ctw-dynamic-colors):**
- **The hint.** `glHint(EG_HINT_OBJECT_LIGHT 0x52474c06, (GLenum)(const float*)p)` takes 12 floats: K.xyz 0,
  A.rgb alpha, D.rgb 0. The values are copied at the call. `glHint(.., 0)` turns it off.
- **EgArraysDraw.** While the hint is on, it accepts a float3 normal array, with lighting off in MiniGL. It emits
  `EG_EXEC_ARRAYS_LIT` 0x44: the HW-TCL header, then the 16 descriptors, then the normal's gpu and stride, then
  the 12 constants (30 descriptor dwords).
  - An interleaved normal is read from buffer 0 at its offset (`EGA_OFFSETS` bits 24-31); a separate one from
    vertex buffer 4.
  - Lit records never use the TEXONLY/TEXW short forms, and they are not taken by the emitter's fast path (full
    state each draw, for now).
- **The emitter.** `VS_OBJLIGHT`: the colour fetch is replaced by the normal fetch (w = 0) and these ALU groups,
  one instruction per group (the pixel shader's pattern, kcache constants c4..c6):
  1. one DOT4 (n, c4);
  2. MAX with c6.w (= 0);
  3. three MULADDs with clamp;
  4. one MOV with clamp for alpha.
  The ALU count and the vertex-clause address follow the key. The VS constant buffer holds 28 dwords (MVP, K, A,
  D), still one 256-byte block under kcache LOCK_1.
- **A refused draw.** If EgArraysDraw refuses a draw while the hint is on, the old path must not draw it: its colours
  would be the current colour. The draw is dropped and counted. `glGetIntegerv(EG_QUERY_OBJLIGHT_DROPPED
  0x52474c07)` returns the count and resets it.

**Bridge:** when the driver accepts the hint at start-up (checked once with a probe hint and glGetError), a lit
glDrawArrays with a float normal array, one light (or none) and an orthonormal-times-scale modelview goes like this:
1. it sends the hint with A, D and K, and keeps MiniGL's lighting off and the normal array on;
2. it draws;
3. it turns the hint off and reads the dropped count;
4. if the draw was dropped, it draws again through today's CPU lighting (litArrays).

The lit-colour cache is not touched on this path.

**Tests:**
- **gl_bridge_test (fake driver).** The fake answers the hint and the query. A lit draw reaches it with no colour
  array, the normal array on, and A, D, K as computed by the same formula as litVertexK. A dropped draw is drawn
  again with CPU colours. Non-unit normals stay on the CPU path.
- **A4000.** drawbench `DB_LIGHT=1`: the lit cost per vertex should approach the unlit one. Then the gameplay 10 s
  line: "CPU lighting in glDrawArrays" should fall toward 0, plus a screenshot.

### Step 1 measured (A4000, 2026-12-20)

drawbench, 15 x 3000 lit vertices: 0.24-0.34 us per vertex in the vertex shader, against 1.11 us lit on the CPU with
the colours kept and 0.14 us unlit.

In the game, kena01, audio off:

| window | before step 1 | lighting in the vertex shader |
|---|---|---|
| city cutscene | 2.73-2.98 fps | **3.3-3.58 fps** |
| gameplay | 0.8-1.0 fps | **1.5-1.9 fps** |
| CPU lighting in glDrawArrays (gameplay, per 10 s) | 3.2-5.1 s | 0 (a few windows 0.1-0.9 s: modelviews that are not a rotation times a scale) |

No draw was refused. The pictures match the CPU-lit runs.

A gameplay frame is now ~565 ms. The GL bridge takes ~190 ms of it: glDrawArrays ~110 ms for 73 draws, each lit
draw going through the emitter's full path, and glBegin ~72 ms. The rest is the game's own work.

Design changes made during implementation:
- The world's normals are not unit length (int16 / 32767, which is why the game sets GL_NORMALIZE), so the shader
  normalises (DOT4, RECIPSQRT_CLAMPED in the transcendental slot, MUL) when K.w is set. The planned unit check is
  gone.
- Draws over 4096 vertices (lists and quads) are sent in chunks. A refused chunk is lit on the CPU.
- The bridge counts the lit draws it leaves on the CPU, by reason, in the 10 s report.

Plan review 3 (Claude Sonnet) found 7 majors. All were applied:
- the fast path is skipped after a lit record, and `egRecValid` is reset;
- the constants shadow holds 28 dwords;
- a normal is never in a separate buffer when the draw uses the interleaved window;
- a lit draw with a colour array is refused;
- the MUL then ADD split: one kcache operand per instruction;
- drops are counted in glDrawElements too;
- chunks are counted per draw.

Code review 3 (Claude Sonnet) found no blockers. Minors applied:
- the alpha MOV's unused second operand is a GPR;
- the bridge leaves lit draws with a colour array on the CPU;
- comments added.

Noted:
- A batch the emitter fails (shader cache or constant stream full) is lost as a whole, as for any record.
- 64 consecutive refusals turn the path off until the host turns it on again.
