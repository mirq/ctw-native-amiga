# Implementation details: Amiga data converter

`amiga/tools/prepare_amiga.py DATA OUT [--halve-world] [--world-max N] [--png auto|raw|keep] [--check]`
(numpy, Pillow). No loader changes.

- dxt.bin textures decoded (DXT1/3/5) and written into game.pak under their own ids; dxt.bin left as an empty
  table so texload.cpp falls through to game.pak. PVRTC (byte-exact port of texload.cpp's DecodePVRTC), 5551 and,
  within the pak budget, PNG become GL-standard 565 (opaque) or RGBA4444 (alpha), little-endian.
- game.pak rebuilt (u16 page table, 4 segments); absent ids are zero-size resources (a 0xFFFF entry would hide the
  previous id); non-texture resources byte-identical.
- Sizes: nothing above 2048; world/model textures (found from models and world blocks as the port parses them)
  capped at 512 (256 with --halve-world); textures the game uses by pixel size (gGameDir 7, 9, 10, 12, 13, 22, 23,
  26: 696 ids) never change size; --check enforces it.
- Manifest (OUT/amiga_manifest.txt). On the user's data: 1842 texture ids, world/model 202.5 -> 51.5 MB, all
  textures as 16-bit 1062.8 -> 911.8 MB, game.pak 578 -> 768 MB (--png keep: 581 MB), --check 1842/1842 OK.
- Tests: amiga/tests/test_prepare_amiga.py, 32 synthetic tests (DXT, PVRTC vs the compiled C++, 5551, halving,
  pak/dxt.bin round trips incl. gaps, model validation, keep set).
- PC trace on converted vs original data identical (logic does not depend on texture data); BMP identical.
- Reviews: plan glm53-plan-reviewer; code Claude Opus (2 majors: 0xFFFF gaps, world/keep set). Fixed.
- Decision (user, 2026-12-19): 16-bit textures, world/model textures capped at 512 (the default);
  --halve-world (256) stays as an option, e.g. for a possible Voodoo (3dfx) target, whose textures are limited to
  256x256 (the non-world textures, up to 2048, would then need their own handling).
- Open: the PNG budget (default --png auto, 768 MB); on-screen look of 4444 without dithering; load time of the
  larger game.pak on the 68060.
