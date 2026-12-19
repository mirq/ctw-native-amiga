# Plan: little-endian data on the big-endian Amiga (step 4)

## Goal
Every loader reads its little-endian file data correctly on a big-endian host, with the PC behaviour
bit-for-bit unchanged. Proven by identical per-tick traces from the m68k headless build (vamos) and
the PC.

## Background
An explorer mapped ~215 raw reads in 38 files (memcpy / istream::read / reinterpret_cast into host
integers, floats and structs) plus 8 shared reader helpers. All layouts are the same on m68k
(2-byte alignment) except none that matter: every static_assert holds.

## Design
- `port/src/os/le.h` (new, upstream-portable): `le::load<T>(p)`, `le::fix(x)` (scalars, arrays of
  any rank), `le::fixn(p, n)`. No-ops on little-endian hosts (if constexpr), so the PC compiles to
  the same code. Test: `tests/le_test.cpp` (ctest `le`, and `make test` under vamos).
- Fix at the point of reading, before validation. Shared helpers fixed once (savegame get/put,
  character Bytes::*, sequence Reader::get, worldmap rd<T>, props u32, five tableEntry copies).
- Structs read raw: fixed field by field next to the loader.
- Runtime files (saves, radio.dat, BMP) stay little-endian on disk so saves move between PC and Amiga.
- Byte-position colour punning (fire.cpp) -> shifts.
- 16-bit texel uploads: swapped to host order before glTexImage2D on BE. DXT: left to the renderer
  (feature minigl-renderer).

## Work split (parallel, disjoint files; amiga-mid-dev on claude-agent/sonnet)
- a: setup tables (lookups.cpp, rendertables, save_tables part of savegame, gpsroute, garages,
  scriptgarages, safehouse, zones, interiors, driving)
- b: engine loaders in port/src (pak, dxtbin, wad, collision, timecycle, spriteset, assets,
  worldrenderer, props, buildingswaps, worldmap, model, character, font, gxt, texload)
- c: game loaders + runtime files (roads, traffic, peds, sound, gGameDir copies, tableEntry
  helpers, weaponhud, sequence, fire, savegame, pdasettings, radio, main BMP) + a save round-trip test

## Acceptance
1. PC: ctest all pass; the 120-tick trace identical before/after.
2. m68k: builds; `make test` passes; the vamos trace identical to the PC trace (also a longer run
   with driving: `--frames 600` with a car scenario if main.cpp offers one).
3. Code review by amiga-code-reviewer and amiga-code-reviewer-sol (file formats/endianness = risky).

## Risks
- A missed site shows as a trace divergence; bisect by the first differing line.
- Floats read raw (gps colours, model scale, IFP keys) must swap as 32-bit words.
- Performance: swapping happens at load only.

## Review log
### 2026-12-19, glm53-plan-reviewer (GLM-5.3)
- major: the bulk-read strategy relies on identical record sizes; with 2-byte alignment sizeof can differ. Applied
  rule: every array-of-struct read keeps a static_assert(sizeof); the m68k build is the layout alarm (it compiles
  every one of them). No bitfields exist in port/ (checked), so le::fix covers every field.
- minor: safehouse.cpp fixes Info as 20 int32 via reinterpret_cast -> add static_assert(sizeof(Info) == 20 *
  sizeof(int32_t)) (done in the code review round).
- minor: savegame.cpp was split between devs a (save_tables part) and c (rest): done without conflict (disjoint
  line ranges, verified by the combined build).
- minor: name the car scenario flags -> compare_trace.sh scenarios: walk600 (--walk 0 1), drive (--car x y h
  --enter 5 --drive 1 0.3), fire (--weapon 2,3 --fire 20), night (--hour 22 --wanted 3), newgame (--newgame).
- minor: 16-bit texel swap cannot be proven under the null GL -> verified in feature minigl-renderer.
### Findings during implementation
- The explorer's hazard map missed game/radar.cpp and src/gfx/pedsprites.cpp (found by the trace); a full sweep of
  memcpy/read sites was done afterwards (see implementation-details.md).
- Data_List used fs::relative, which fails on AmigaOS volume paths and hid every loose file: replaced by
  lexically_relative (tests/datalist_test.cpp, ctest + vamos, mutation-checked).

### Code reviews (2026-12-19)
- amiga-code-reviewer-sol: major garages.dat read raw -> le::load + tests/garages_le_test.cpp (mutation-checked on
  m68k); major texload/model/collision/lookups fixed through wrong pointer types -> le::fixBytes16 and field-wise
  fixes; minor Data_List symlink parity -> fs::relative first, lexical fallback; minor stats test -> golden bytes.
- gpt6-plan-reviewer (second reviewer; GLM providers unavailable): major 32-bit wrap in roads.cpp / collision.cpp
  bounds -> uint64_t sums (also sound.cpp and collision sections 0/1); minor missing size asserts -> ModelVertex,
  Wad::Entry, ResolveEntry, Box/Cyl/Tri; minor radio doubles -> le_test double cases.
- Reported, not changed: dxtbin DXT3 size (faithful to GetDXTData; no DXT3 in the data).
