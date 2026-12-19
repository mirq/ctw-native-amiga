# Plan: Amiga data preparation (step 3)

## Goal
Data the Amiga can load in reasonable time and memory: textures 125-150 MB as RGBA8 on the PC must
fit a 256 MB machine together with the game (PC peak RSS 172 MB) and the Radeon's VRAM, and load in
seconds rather than minutes on a 68060.

## Design
- `amiga/tools/prepare_amiga.py DATA OUT`: copies the output of scripts/setup_game.py and rewrites
  only what needs it, keeping file names so the game's loaders read it unchanged:
  - Textures (game.pak / dxt.bin texture resources): level 0 halved when larger than 512 (option),
    stored in the 16-bit formats the loader already supports (565 opaque, 4444 with alpha) so no
    DXT decode on the Amiga. The texture's logical size stays the one the game expects where code
    computes UVs from pixel sizes (sprites from glGetTexLevelParameteriv!): those keep full size.
    Decide per texture class from the loader code; list exceptions.
  - Radio/music: MP3s re-encoded to mono 22 kHz (or kept, if the ahi-audio measurement shows minimp3
    is cheap enough).
  - Everything else untouched (tables stay LE; feature endian-loaders reads them).
- A manifest with sizes before/after; `--check` verifies that every resource the game opens exists.

## Acceptance
- PC build runs on the converted data with only expected visual differences (lower texture
  resolution); trace with --trace identical (logic must not depend on texture data).
- Total texture memory as 16-bit <= ~20 MB; load time on the 68060 measured by the user.

## Risks
- Pixel-size-dependent UV code (assets.cpp, pda.cpp) breaks with halved textures: keep those full size.
- Format support in texload.cpp: only formats the loader already handles; otherwise a small loader
  change (with a test) is needed.
- Licensing: converted data is derived game data: never committed, generated from the user's APK.

## Review log
### 2026-12-19, glm53-plan-reviewer (GLM-5.3) - applied
- major: texture size drives UV math in ~15 call sites (sprite sheets, fonts, particles, pickups...): halving is
  only safe for textures whose UVs are normalised (world/model textures) unless the converter also rewrites the
  rect tables the game reads (effect, pickup, pda theme). First version: halve world/model textures only; the
  manifest measures the split; rect rewriting only if needed for the budget.
- major: DXT is only reachable via dxt.bin -> glCompressedTexImage2D: the converter decodes DXT to 565/4444 and
  writes those textures as game.pak-style entries, removing them from dxt.bin (or a small loader change with a
  test) - decided when implementing, by reading texload.cpp's lookup order.
- major: all format classes: DXT (0x83F0-3), PNG (0xBEEF), PVRTC (0x8C00-3), 5551 (0x8034 -> 4444; not a MiniGL
  source format), 565/4444 (kept). Textures over 2048 must be halved (R200 limit).
- minor: the budget counts VRAM and MiniGL's CPU backing copy; the manifest also records texture counts.
