# Frustum culling of array draws in the GL bridge (renderer stage 2a, Amiga only)

## Why (measured on the A4000, 2026-12-19)
A 3000-sample profile of the real game's first frames (amiga sampler, 2 ms): ~67% of the time inside
minigl68k.library, ~30% in the bridge's CPU lighting (`litVertex`, `w_DrawArrays`). The renderer plan expected
73k-139k triangles submitted per frame of which ~2k are visible: the world draws every loaded block in full, the
bridge lights every vertex and MiniGL transforms and clips them all. Culling what is outside the view cuts both.

## Change (amiga/src/gl_minigl_emul.cpp only; no port code)
- A cache: (buffer name, first, count) -> axis-aligned box of the positions (GL_FLOAT xyz from the vertex array),
  computed at the first draw of that range, dropped when that buffer's data changes (glBufferData) or is deleted.
  Grows only when a new range is first drawn (load/stream time), kept between frames.
- glDrawArrays with a VBO-backed float vertex array and triangles/strips/fans/quads: the box's 8 corners through
  projection x modelview (glGetFloatv both, per draw); if all 8 are outside the same clip plane (x < -w, x > w,
  y < -w, y > w, z < -w, z > w), the draw is skipped: nothing is lit, nothing reaches MiniGL. Otherwise as before.
- Conservative: a draw that could touch the view is always drawn, so the picture is unchanged (only draws whose
  every vertex is outside one clip plane are dropped, and GL clipping would discard all their fragments).
- `CTW_CULL=0` turns it off (for comparing).
- Client-memory arrays (no VBO), immediate mode: unchanged (not cached; HUD, sprites, peds).

## Test
gl_bridge_test: a VBO range in front of the camera is drawn, one behind (z) / left / far beyond the far plane is not;
a range straddling a plane is drawn; glBufferData on the buffer invalidates its boxes (moved vertices are tested
anew); CTW_CULL off draws all; no draw is dropped for a non-float or client array.

## Verification
make test; on the A4000: frame time on the fps meter, the sampler profile before/after.

## Review log
### 2026-12-19, code review by a Claude Sonnet subagent (GLM/Sol not reachable from this session) - applied
- Confirmed: all-corners-outside-one-plane is conservative in homogeneous clip space (also for w < 0); the P x MV
  product; MiniGL answers both matrices; the game never changes VBO data except through glBufferData and has no user
  clip planes; worldrenderer draws one VBO per block with (first, count) per WorldDraw.
- major, applied: invalidation was a scan of all boxes per glBufferData/glDeleteBuffers: now a per-buffer generation
  (O(1)); a stale box is measured again at its next draw.
- minor, applied: only ranges at offset 0 (the key has no offset/stride) and of at least 12 vertices (debug paths draw
  single triangles) are cached; tests for a same-size glBufferData, a deleted and reused buffer name, a box behind
  the eye under a perspective projection.
- major, open: two matrix queries + a 4x4 product per tested draw (~10-20 us on the 68060); to be measured on the
  A4000 with CTW_CULL=0/1; the fix if it matters is a matrix generation bumped by the matrix calls.
- open: MiniGL's far-plane clipping assumed (GL semantics); compare a frame with culling on and off on the machine.
