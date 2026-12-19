# Implementation details: little-endian data on the big-endian m68k

## Mechanism
`port/src/os/le.h`: `le::load<T>(const void*)` (unaligned little-endian read), `le::fix(v)` / `le::fix(array)` /
`le::fixn(p, n)` (in place, its own inverse, so it also prepares LE writes) and `le::fixBytes16(bytes, n)` (16-bit
values in a byte buffer, e.g. texels, swapped without uint16_t access). All are no-ops on little-endian hosts: the PC
build is unchanged (identical traces before/after, ctest 89/89).

Rules applied in every loader:
- convert before validation; each value converted exactly once;
- structs read in bulk are fixed field by field (never one fixn across members) and keep a static_assert(sizeof)
  because m68k aligns int32/float/double/int64/pointers to 2 bytes;
- bounds sums with 32-bit file values are computed in uint64_t (a 32-bit size_t would wrap: roads.cpp,
  collision.cpp, sound.cpp);
- files we write (saves, radio.dat, pda settings, BMP screenshots) stay little-endian on disk, so PC and Amiga
  files are interchangeable.

## Changed (57 files under port/, see git diff)
Engine: os/{pak,wad,dxtbin,datafile}, gfx/{assets,character,font,model,pedsprites,rendertables,spriteset,texload},
text/gxt, world/{buildingswaps,collision,props,timecycle,worldmap,worldrenderer}.
Game: lookups (setup tables), savegame (StatsData field-wise via SaveStats_FromBytes/ToBytes, 0xFC bytes; the 4
tail bytes of the section are preserved instead of being overwritten by struct padding), safehouse, garages
(garages.dat and garage_tables.bin), gpsroute, roads, sound, radio, pdasettings, radar, fire, the minigame views,
and others that read setup tables.
`Data_List` (datafile.cpp): fs::relative fails on AmigaOS volume paths and gave empty names, hiding every loose
file; it now falls back to the path relative to the iterator's root when fs::relative returns nothing (the PC keeps
fs::relative, symlinks included).
Not changed: dxtbin.cpp's DXT size rule (`w*h/2` except DXT5) follows the original GetDXTData; the data has only
DXT1 and DXT5.

## Tests
- ctest (PC) and `make test` (m68k under vamos): `le` (loads, fixes, doubles, fixBytes16), `savegame_le` (script
  bits, stats section golden bytes incl. a 64-bit counter and preserved tail), `garages_le` (synthetic garages.dat:
  position, heading, door binding; fails on m68k with the old memcpy - mutation-checked), `datalist` (volume paths;
  fails with the old fs::relative - mutation-checked).
- Trace comparison PC vs m68k: 5 scenarios identical (amiga/tools/compare_trace.sh).

## Reviews
Code review: amiga-code-reviewer-sol (2 majors: garages.dat raw read, fixn across members / uint16_t access to bytes;
minors: datalist symlink parity, stats test) and gpt6-plan-reviewer as second code reviewer (GLM unavailable: Z.AI
5-hour limit, opencode-go key expired, Cloudflare plan) (major: 32-bit bounds wrap; minors: size asserts, double
coverage). All fixed.
