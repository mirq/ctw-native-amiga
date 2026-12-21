// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// The game's OpenGL on minigl68k (R200 frontend): glad's pointer table filled with C thunks onto MiniGL's dispatch
// (generated, gl_minigl_thunks.c / gl_minigl_install.cpp by tools/gen_gltable.py --minigl) and the hand-written
// emulation of what MiniGL lacks or limits (gl_minigl_emul.cpp). Nothing here includes MiniGL's headers: they clash
// with glad's.
#ifndef _AMIGA_GL_MINIGL_EMUL_H_
#define _AMIGA_GL_MINIGL_EMUL_H_

#include <cstddef>
#include <cstdio>

// Fills every glad_gl* pointer the port uses. Call once, after MiniGL is open and its context exists (the state
// shadow is seeded from the context) and before the first GL call. Needs the generated GlNull_InstallDefaults().
void GlMiniGL_Install();

// Frees what the bridge owns (the emulated buffer objects, the upload scratch). Call before mglDeleteContext; the
// bridge can be installed again afterwards. The GL pointers must not be used after this.
void GlMiniGL_Shutdown();

// GL fixed-function lighting computed by the bridge (features/cpu-lighting), for a library that cannot light (the
// Evergreen minigl68k refuses lit draws). Off until the host turns it on; kept across GlMiniGL_Install.
void GlMiniGL_SetCpuLighting(bool on);
bool GlMiniGL_CpuLighting();
// Frustum culling of VBO draws (features/bridge-culling): on after GlMiniGL_Install unless CTW_CULL=0. Counts of
// tested draws that were drawn / dropped since the install.
void GlMiniGL_SetCulling(bool on);
// The bridge's per-call timers for the 10 s report (a timer.device read each; off with CTW_PROF=0).
void GlMiniGL_SetTiming(bool on);
// Consecutive glBegin blocks with no call between them reaching MiniGL drawn as one MiniGL draw, the state the game
// switches around them deferred (features/render-perf step 6). GlMiniGL_Sync draws a held-back block and applies
// the deferred state: the host calls it before anything it sends MiniGL itself (the display swap).
void GlMiniGL_SetBlockMerging(bool on);
void GlMiniGL_Sync();
unsigned long GlMiniGL_MergedBlocks();   // blocks that joined another since the last call
// The texture size cap (CTW_TEXMAX, default 1024; 0 = off): larger level-0 uploads are halved until they fit.
void GlMiniGL_SetTextureCap(int texels);
// Evergreen minigl68k's array hints: buffer-object draws resident in VRAM, colours streamed, normal arrays off
// while MiniGL's lighting is (host_amiga turns it on with the Evergreen library).
void GlMiniGL_SetEvergreenHints(bool on);
// Lit array draws lit in the vertex shader when the library offers it (probed by GlMiniGL_SetEvergreenHints);
// false keeps them on the CPU (CTW_GPULIGHT=0). GlMiniGL_GpuLighting: whether it is in use.
void GlMiniGL_SetGpuLighting(bool on);
bool GlMiniGL_GpuLighting();
// Seconds in texture uploads, buffer uploads, glDrawArrays and glBegin..glEnd since the last call.
// imDraw: the part of glBegin..End in the batched draws; batched: blocks drawn as one array.
void GlMiniGL_TimeStats(double* tex, double* buf, double* draw, double* im, double* imDraw, unsigned long* batched);
// Lit buffer ranges served from the kept colours, and lit again, since the last call.
void GlMiniGL_LitStats(unsigned long* reused, unsigned long* relit);
// Seconds glDrawArrays spent lighting vertices on the CPU, and how many it lit, since the last call.
void GlMiniGL_LitSeconds(double* seconds, unsigned long* verts);
// glDrawArrays calls that reached MiniGL (after culling) and their vertices, since the last call.
void GlMiniGL_DrawStats(unsigned long* calls, unsigned long* verts, unsigned long* imBlocks, unsigned long* imVerts);
void GlMiniGL_CullStats(unsigned long* drawn, unsigned long* culled);
// The 8 glBegin call sites with the most time from Begin to End since the last call, one line each.
void GlMiniGL_SiteStats(FILE* out, double now);

// Texture names handed out by MiniGL (its limit is 2047 live names): live now, the highest count seen, and how many
// names glGenTextures could not supply (the game then holds name 0).
unsigned GlMiniGL_LiveTextures();
void GlMiniGL_TextureStats(unsigned* live, unsigned* highWater, unsigned* genFailures);
// Bytes MiniGL keeps in fast RAM for the live textures (32-bit, full mip chain each), and the largest one's size.
unsigned long GlMiniGL_TextureBytes(unsigned* largestW, unsigned* largestH);

// Generated: points glad's pointers at the thunks for the functions MiniGL has, and fills g_mglx.
void GlMiniGL_InstallThunks();

// MiniGL calls the emulation makes that the game does not (generated thunks; see EXTRAS in gen_gltable.py).
struct MglExtra {
    void (*ActiveTextureARB)(unsigned int unit);
    void (*LightModelf)(unsigned int pname, float param);
    void (*ArrayElement)(int index);
    void (*ColorPointer)(int size, unsigned int type, int stride, const void* pointer);
    void (*Hint)(unsigned int target, unsigned int mode);
};
extern MglExtra g_mglx;

// MiniGL's limits and token values. The bridge keeps Begin/End blocks and glDrawArrays counts at or under
// kMglMaxVertices, the smaller of the two builds' MAX_VERTICES (4096 in classic_68k, 8192 in backend_r200/library,
// which is what minigl68k.library is built from). Textures: MAX_TEXTURES 2048 names, R200_MAX_TEXTURE_DIMENSION 2048.
enum {
    kMglMaxVertices = 4096,
    kMglMaxTextureSize = 2048,
    kMglUbyteArgb = 0x7019,
    // Evergreen minigl68k's array hints (r200_egarrays.c): under the static one an array span is copied into VRAM
    // once, keyed by its address; GL_FASTEST forgets every key (kEgHintForgetRange: one range). Dynamic colours (CTW's addition) stay streamed.
    kEgHintStaticArrays = 0x52474c01,
    // Lighting in the vertex shader (features/gpu-vertex-work step 1): glHint(kEgHintObjectLight, (GLenum)p), p 12
    // floats K.xyz 0, A.rgba, D.rgb 0 (0 turns it off); a lit draw the driver refuses meanwhile is dropped and
    // counted, glGetIntegerv(kEgQueryObjLightDropped) answers the count since the last query.
    kEgHintObjectLight = 0x52474c06,
    kEgQueryObjLightDropped = 0x52474c07,
    // glHint(kEgHintForgetRange, (GLenum)p), p {start, bytes}: the resident copies over those bytes are forgotten;
    // glGetIntegerv(kEgHintForgetRange) answers 1 when the library understands it (features/minigl-rework step 1)
    kEgHintForgetRange = 0x52474c0c,
    kEgHintDynamicColors = 0x52474c05,              // MGL_UBYTE_ARGB: colour array of A R G B bytes
    kMglUnsignedShort565 = 0x701A,       // MGL_UNSIGNED_SHORT_5_6_5: R5 G6 B5
    kMglUnsignedShortArgb4444 = 0x701B,  // MGL_UNSIGNED_SHORT_4_4_4_4: A4 R4 G4 B4 (r200_texture.c ConvertPixel),
                                         // NOT GL's R4 G4 B4 A4
};

// Pure helpers, exposed for the test (tests/gl_bridge_test.cpp).
// Bytes of DXT data for a width x height level (0x83F0..0x83F3; 0 when the format or size is not valid).
size_t GlMiniGL_DxtBytes(unsigned int format, int width, int height);
// Decodes DXT1/3/5 into 16-bit texels written as big-endian halfwords: RGB565 for 0x83F0, ARGB4444 for the others.
// `out` holds width*height halfwords (row-major, no padding). False when `size` is too small or the format is no DXT.
bool GlMiniGL_DecodeDxt(unsigned int format, int width, int height, const unsigned char* data, int size,
                        unsigned char* out);
// RGBA5551 (GL_UNSIGNED_SHORT_5_5_5_1) and RGBA4444 (GL_UNSIGNED_SHORT_4_4_4_4) halfwords, host order -> the ARGB4444
// MiniGL reads (host order). `in` and `out` may not overlap.
void GlMiniGL_Convert5551ToArgb4444(const unsigned short* in, unsigned short* out, unsigned long count);
void GlMiniGL_ConvertRgba4444ToArgb4444(const unsigned short* in, unsigned short* out, unsigned long count);

#endif  // _AMIGA_GL_MINIGL_EMUL_H_
