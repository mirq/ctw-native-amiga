# World draws on Evergreen MiniGL's fast array path, resident in VRAM, with kept lit colours

## Why (measured on the A4000, 2026-12-20)
- In game a frame took 62 s with 15 `glDrawArrays` and 45,000 vertices.
- `drawbench` (amiga/tests/drawbench.cpp) times the world draw through the bridge and minigl68k: an interleaved
  32-byte VBO, `GL_LIGHT0`, a texture, 15 x 3000 vertices.
- Profile (debugger pauses, sampler):
  - the time was inside MiniGL's `FetchArrayVertex` under `w_DrawArrays` / `WorldRenderer::render`;
  - every draw took the old path (`[egarrays] old path: L479`): `EgArraysDraw` refuses a draw with an enabled
    normal array or GL lighting;
  - the vertices then went through the slow generic fetch (the colour array was `GL_UNSIGNED_BYTE`, not
    `MGL_UBYTE_ARGB`) and the CPU's per-vertex path.

| drawbench, per vertex | lit | unlit |
|---|---|---|
| before | 39.9 us | 19.6 us |
| colours as `MGL_UBYTE_ARGB`, normal array off for lit draws | 21.9 us | - |
| + the static hint, colours streamed (MiniGL change) | 9.4 us | 0.14 us |
| + lit colours kept per buffer range | 1.11 us | - |

## What
- Bridge, lit draws:
  - colours are passed as `MGL_UBYTE_ARGB` (A R G B bytes);
  - the normal array is off in MiniGL for the draw (the bridge lit it);
  - so MiniGL's fast fetch and `EgArraysDraw` take the draw.
- Bridge, unlit draws: the normal array is off while MiniGL's lighting is off. The game uses no texgen, the only
  other reader of normals.
- Static hint (`GL_RGL_static_arrays`, 0x52474c01): MiniGL keeps array spans resident in VRAM, keyed by address,
  under it.
  - The bridge turns it on only for draws whose vertex and texcoord arrays are buffer objects. Its copies change
    only in `glBufferData` / `glDeleteBuffers`, which send `GL_FASTEST` (every key forgotten).
  - Client-memory arrays are never drawn under it.
- MiniGL (`~/amiga/Evergreen_MiniGL`, branch `ctw-dynamic-colors`): a new hint `EG_HINT_DYNAMIC_COLORS`
  (0x52474c05). Under the static hint the colour region is still streamed, because the bridge's lit colours are
  rewritten. The flag takes the place of an unused pad, so the context layout is unchanged.
- Lit colours kept per buffer range (`litArrays`, `litKey`, `litVertexK`):
  - for a normal matrix that is a rotation times a uniform scale, the diffuse term depends on n and on
    K = M^T L (divided by the scale under `GL_NORMALIZE`, times the rescale factor otherwise);
  - a range is lit again only when K, the light colours, the scene ambient or the material move by more than
    1e-3 (under half a colour step);
  - the colours are stored per buffer and dropped with its data;
  - another normal matrix, or client-memory normals, are lit every draw as before.
- Host: the hints are on with the Evergreen library (`CTW_EGHINTS=0` turns them off). The 10 s line adds kept /
  relit ranges, glBegin blocks and immediate vertices.

## Test
- gl_bridge_test (290 checks):
  - testCpuLighting: the colours in ARGB; the normal array off at the draw and back after;
  - testEvergreenHints: static only for buffer objects; forget on data change and delete; no repeated hint calls;
  - testLitCache: kept and relit counts; colours equal under a 90-degree camera turn with the light set again;
    relit when the light turns, its colours change or the data changes; not kept under a non-uniform scale.
- A4000: drawbench rows above; the game's 10 s lines (results.md).

## Review log
### 2026-12-20, code review by a Claude Sonnet subagent (GLM/Sol not reachable from this session)
- No blocker or major. Checked: the cache math, key coverage, ARGB order, buffer-name reuse, that no
  client-memory or changed array is drawn under the static hint, the normal-array restore, and no per-frame
  allocation.
- minor, applied: the lit-range key ignored the normal array's offset and stride. Both are now compared.
- minor, applied: overlapping ranges in one buffer could serve another range's colours. A per-buffer epoch now
  moves when a range is lit under another key (tested).
- minor, noted: an Evergreen library without commit 751464a (EG_HINT_DYNAMIC_COLORS) would cache the lit colours
  under the static hint and freeze them. Ship the matching minigl68k.library, or set `CTW_EGHINTS=0`.
- minor, noted: the map of ranges is never pruned (bounded by buffers x ranges, grows at load only).

## Also in this change
- A 10 s line with the seconds spent in the bridge: texture uploads, buffer uploads, glDrawArrays, glBegin..End,
  swaps.
