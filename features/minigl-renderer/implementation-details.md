# Implementation details: renderer on minigl68k, stage 1 (GL bridge)

Stage 1 only: the game's unchanged GL calls run on minigl68k through a bridge. Stage 2 (per-draw culling, resident
city geometry in VRAM through the minigl68k_ext buffer extension) waits for the frame budget measured on the real
68060 (amiga/HARDWARE-TEST.md).

## Pieces
- `amiga/tools/gen_gltable.py --minigl`: C thunks from glad's signatures (glad's primitive types on the game side,
  cast to MiniGL's at the call: GLboolean is unsigned char vs unsigned int, GLsizei int vs long) onto the MGLD_gl*
  dispatch inlines, plus `GlMiniGL_InstallThunks()`. Grouped make rule; regenerated when glad, the MiniGL header or
  the port's sources change.
- `amiga/src/gl_minigl_emul.{h,cpp}`: `GlMiniGL_Install()` (null stubs, then thunks, then emulation),
  `GlMiniGL_Shutdown()` (frees bridge buffers, puts the null stubs back), `GlMiniGL_TextureStats()`.
  - vertex limit: draws and Begin/End blocks split at 4096 on primitive boundaries (backend: 8192), strips/fans
    replay their kept vertices with their attributes;
  - VBOs as fast-RAM copies behind client pointers, orphaned on delete while an array still points into them;
  - Push/PopAttrib over a shadow seeded from the live context (per texture unit);
  - textures: RGBA4444 -> minigl68k's ARGB4444, 5551 -> ARGB4444, DXT decoded on the CPU, unpack alignment
    honoured, validation before allocation, 2047-name accounting (printed by Host_Shutdown);
  - colour mask all FALSE emulated with blend (ZERO, ONE); stencil, shaders, FBOs fail as in the null GL;
  - GL_VIEWPORT, GL_CURRENT_COLOR and bindings answered from the shadow.
- Backend facts: docs/platform-specific.md, "minigl68k (backend_r200) behaviour the GL bridge handles".

## Tests
`make test`: gl_bridge (221 checks under vamos) against a recording fake of MiniGL's dispatch table that enforces the
backend's limits, refusals and 8-bit colour; the backend's own pixel unpacking is ported into the test to check
texture colours. A mutation with splitting disabled fails 24 checks.

## Reviews
plan: glm53-plan-reviewer. code: amiga-code-reviewer-sol (1 blocker 4444 order, 4 majors), re-review on Claude Opus
(majors: colour mask, wheel - the latter in the host). All fixed.

## Not verified
Nothing has run on the Radeon. No per-frame allocation in steady state; VBO creation and first texture uploads
happen while world blocks stream in.
