# Texture size cap in the GL bridge

## Why (measured on the A4000, 2026-12-19/20)
- The game ran out of fast RAM by its first cutscene (`std::bad_alloc` in `WorldRenderer::build` under
  `WorldRenderer::stream`). The fast RAM free fell to 5 MB of 267 MB.
- A heap/free line every 10 s (host_amiga, `[N s] heap ...`) showed where the memory went:
  - the game's own heap: 39 MB at most (see features/amiga-malloc);
  - MiniGL's texture copies: 109 MB for 31 textures, the largest 2048x2048. Evergreen MiniGL
    (`r200_texture.c`) keeps a 32-bit image with a full mip chain in fast RAM for every texture, whatever format
    was uploaded, so a 2048x2048 texture costs 22 MB;
  - the remaining ~100 MB: the textures' P96 bitmaps (`r200_surface.c` p96AllocBitMap). P96 keeps them in fast RAM
    once the card's window is full.
- The Amiga data caps world and model textures at 512 (`tools/prepare_amiga.py --world-max`). Textures whose pixel
  size the game reads (sprite sheets, fonts, PDA, effects) keep their size, up to 2048.

## What
- `gl_minigl_emul.cpp`: when a level-0 upload (`glTexImage2D` / `glCompressedTexImage2D`) is larger than the cap,
  it is halved with a 2x2 box filter until it fits. The cap is 1024 by default (`CTW_TEXMAX`; 0 turns it off).
  - Supported formats: packed 565 and 4444 per channel, and 1-4 bytes per pixel per byte. Other formats are sent as
    they are.
  - The game keeps its own size: `glGetTexLevelParameteriv` and `TexInfo::w/h`.
  - UVs are normalised, so only the resolution changes on screen (at 640x480, 1024 texels are still more than the
    screen shows).
  - The game's mip level L >= shift is MiniGL's level L - shift as it is. Levels between 0 and shift are dropped:
    level 0 halved, plus MiniGL's own mips, cover them.
  - `glTexSubImage2D` on level 0 is halved the same way, at offset x >> shift, y >> shift.
- `GlMiniGL_TextureBytes`: what MiniGL holds for the live textures (its own formula), printed every 10 s and used
  by the test.

## Test
- `gl_bridge_test` testTextureCap (cap 2 and 1 on 4x4 / 2x2 data):
  - the box averages for 565, the sub-image and RGBA8;
  - the game's size reported back;
  - mip level mapping;
  - the alignment restored;
  - cap 0 = unchanged;
  - the byte count.
- A4000: MiniGL textures 44 MB (largest 1024x1024), against 109 MB; 112 MB of fast RAM free at the end, against
  5 MB; no bad_alloc.

## Review log
- Plan written after the measurement (owner present). GLM/Sol not reachable here.
### 2026-12-20, code review by a Claude Sonnet subagent
- Checked fine: the box filter, rounding, ping-pong buffers, stride from the unpack alignment, `texReset` on
  gen/delete, the byte count with the shift, and that `g_down` grows at load only.
- minor, open: the shift is set by level 0. A game uploading small mips before level 0 would map them with a stale
  shift. CTW uploads level 0 first.
- minor, open: an odd sub-image offset or size on a capped texture loses a texel row or column (only dynamic
  partial updates of textures over 1024).
- minor, open: `glCopyTexImage2D` / generated mips are not capped (not used by the game).
