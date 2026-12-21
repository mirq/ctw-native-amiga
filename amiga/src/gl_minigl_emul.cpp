// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// The game's OpenGL on minigl68k: what MiniGL lacks or limits, written over glad's pointer table. GlMiniGL_Install()
// starts from the null GL (every function a do-nothing stub), points the pointers at the generated thunks onto
// MiniGL's dispatch for the functions it has, captures those as the "real" calls and overrides the ones below.
//
//   - Vertex limit (MiniGL: MAX_VERTICES is 8192 in backend_r200/library/minigl_r200_internal.h:97, 4096 in the
//     classic_68k copy; Lib_glDrawArrays refuses a larger count and AddVertex drops vertices past it): the bridge keeps
//     to 4096, a conservative choice that holds for both. glDrawArrays and glBegin/glEnd are split at primitive
//     boundaries.
//   - VBOs: buffers live in fast RAM, gl*Pointer with an ARRAY_BUFFER bound becomes a client pointer.
//   - glPushAttrib/glPopAttrib: a stack over a shadow of the state the game's masks name (MiniGL has no attribute
//     stack and answers glIsEnabled for only some caps; the rest is shadowed at the setter).
//   - Texture info (sizes, filters) for the glGetTex* queries, glActiveTexture, DXT decoded on the CPU into 16-bit
//     texels (MiniGL stores R5G6B5 / A4R4G4B4: its 4444 is ARGB, GL's is RGBA), 5551 and RGBA4444 converted to
//     ARGB4444, GL_CLAMP_TO_EDGE as GL_CLAMP. Limits checked against backend_r200/library (the library's source).
//   - Stencil: no-ops (the stencil enable is shadowed). Shaders and framebuffers "fail" so the post effects stay off.
//   - Colour mask: MiniGL cannot mask colour. glColorMask(all FALSE) (the dumpster minigame's depth-only strip) is
//     emulated with blending (GL_BLEND on, GL_ZERO / GL_ONE: depth is written, colour is not) while the game's own
//     blend enable and function live in the shadow and come back at the unmask.
// Nothing here allocates per frame: buffers and the upload scratch grow only when data is loaded.
// Nothing here includes MiniGL's headers (they clash with glad's); MiniGL is reached through the thunks.
#include "gl_minigl_emul.h"
#include <time.h>
#include <glad/gl.h>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <vector>

void GlNull_InstallDefaults();

namespace {

// ------------------------------------------------------------------------------------------ the real calls
struct Real {
#define R(name) decltype(glad_gl##name) name;
    R(Begin) R(End) R(Vertex2f) R(Vertex3f) R(Vertex3fv) R(Color3f) R(Color3ub) R(Color4f) R(Color4ub) R(Color4ubv)
    R(TexCoord2f) R(TexCoord2fv) R(Normal3fv) R(DrawArrays) R(VertexPointer) R(NormalPointer) R(TexCoordPointer)
    R(GenTextures) R(DeleteTextures) R(BindTexture) R(TexImage2D) R(TexSubImage2D) R(TexParameteri) R(TexEnvi)
    R(PixelStorei) R(Enable) R(Disable) R(IsEnabled) R(BlendFunc) R(AlphaFunc) R(DepthFunc) R(DepthMask)
    R(Viewport) R(Scissor) R(CullFace) R(PolygonMode) R(ColorMaterial) R(ClearColor) R(Clear) R(ColorMask)
    R(MatrixMode) R(GetIntegerv) R(GetFloatv) R(EnableClientState) R(DisableClientState) R(Lightfv)
    R(LightModelfv)
#undef R
};
Real r;

// ------------------------------------------------------------------------------------------ shadow state
constexpr int kUnits = 2;          // MiniGL's texture units
constexpr int kMaxTex = 4096;      // names tracked (MiniGL's MAX_TEXTURES is 2048)
constexpr int kMaxAttribDepth = 16;
constexpr GLenum kGlTexture0 = 0x84C0;

// ------------------------------------------------------------------------------------------ time in the bridge
// Seconds spent in texture uploads, buffer uploads, glDrawArrays and glBegin..glEnd (GlMiniGL_TimeStats): where a
// frame goes on the real machine. timer.device per call (microseconds): only around calls a frame has dozens of.
double g_tTex = 0, g_tBuf = 0, g_tDraw = 0, g_tIm = 0, g_tImStart = 0, g_tImDraw = 0;
double g_tLit = 0;   // the part of glDrawArrays spent lighting vertices on the CPU (GlMiniGL_LitSeconds)
unsigned long g_litVerts = 0;   // vertices lit on the CPU for glDrawArrays
unsigned long g_imLitVerts = 0;   // ... and inside glBegin/glEnd blocks (GlMiniGL_ImLitVertices)
unsigned long g_imBatched = 0;   // Begin/End blocks drawn as one array
double nowSec() {   // CLOCK_MONOTONIC: timer.device's microsecond counter (as amiga_os.cpp's OS_TimeAccurate)
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec * 1e-9;
}
bool g_timing = true;   // GlMiniGL_SetTiming: the per-call timers (each a timer.device read) on or off
struct Timed {
    double& acc;
    double t0;
    explicit Timed(double& a) : acc(a), t0(g_timing ? nowSec() : 0) {}
    ~Timed() { if (g_timing) acc += nowSec() - t0; }
};

struct TexInfo { uint16_t w, h, minF, magF, wrapS, wrapT; uint8_t shift; };   // w, h: the game's level 0 size

TexInfo g_tex[kMaxTex];
int g_units = 1;   // texture units in use so far (a game that never selects unit 1 pays nothing for it)

TexInfo* texOf(GLuint name) { return name > 0 && name < (GLuint)kMaxTex ? &g_tex[name] : nullptr; }
void texReset(GLuint name) {
    if (TexInfo* t = texOf(name)) *t = TexInfo{0, 0, GL_NEAREST_MIPMAP_LINEAR, GL_LINEAR, GL_REPEAT, GL_REPEAT, 0};
}

// What the attribute groups save. Fields flagged "known" were set by the game (or read once); a field never seen is
// not restored, so a Pop cannot overwrite MiniGL's own default with a guess.
enum Known : uint32_t {
    kBlend = 1u << 0, kAlpha = 1u << 1, kDepthFunc = 1u << 2, kDepthMask = 1u << 3, kViewport = 1u << 4,
    kScissor = 1u << 5, kCull = 1u << 6, kPolygon = 1u << 7, kColorMat = 1u << 8, kClear = 1u << 9,
    kTexEnv0 = 1u << 10,  // + unit
};
struct State {
    uint32_t known = 0;
    float color[4] = {1, 1, 1, 1};
    unsigned char argb[4] = {255, 255, 255, 255};   // the colour as bytes (IVtx order) while argbOk: glColor*ub set it
    bool argbOk = true;
    float tc[2] = {0, 0};
    float normal[3] = {0, 0, 1};
    GLenum matrixMode = GL_MODELVIEW;
    int unit = 0;
    GLuint bound[kUnits] = {0, 0};
    GLenum texEnv[kUnits] = {GL_MODULATE, GL_MODULATE};
    GLenum blendSrc = GL_ONE, blendDst = GL_ZERO;
    GLenum alphaFunc = GL_ALWAYS;
    float alphaRef = 0;
    GLenum depthFunc = GL_LESS;
    GLboolean depthMask = GL_TRUE;
    GLint viewport[4] = {0, 0, 0, 0};
    GLint scissor[4] = {0, 0, 0, 0};
    GLenum cullMode = GL_BACK;
    GLenum polygonMode = GL_FILL;
    GLenum cmFace = GL_FRONT_AND_BACK, cmMode = GL_AMBIENT_AND_DIFFUSE;
    float clearColor[4] = {0, 0, 0, 0};
    bool stencilTest = false;
    bool blendOn = false;    // the game's GL_BLEND (MiniGL's differs while the colour mask is emulated)
    bool maskOff = false;    // glColorMask(all FALSE) in force: emulated with blending
};
State g;
// i / 255.0f for every byte, worked out as glColor*ub did per call (the same FPU rounding: filled at run time)
const float* ubToFloat() {
    static float k[256];
    static bool done = false;
    if (!done) {
        for (int i = 0; i < 256; ++i) k[i] = (unsigned char)i / 255.0f;
        done = true;
    }
    return k;
}

// Capabilities the attribute stack saves, each with the attribute groups (besides GL_ENABLE_BIT) that own it.
struct CapDef { GLenum cap; uint32_t groups; };
const CapDef kCaps[] = {
    {GL_DEPTH_TEST, GL_DEPTH_BUFFER_BIT},
    {GL_FOG, GL_FOG_BIT},                       {GL_BLEND, GL_COLOR_BUFFER_BIT},
    {GL_ALPHA_TEST, GL_COLOR_BUFFER_BIT},       {GL_SCISSOR_TEST, GL_SCISSOR_BIT},
    {GL_CULL_FACE, GL_POLYGON_BIT},             {GL_POLYGON_OFFSET_FILL, GL_POLYGON_BIT},
    {GL_LIGHTING, GL_LIGHTING_BIT},             {GL_NORMALIZE, GL_TRANSFORM_BIT},
    {GL_COLOR_MATERIAL, GL_LIGHTING_BIT},       {GL_STENCIL_TEST, GL_STENCIL_BUFFER_BIT},
    {GL_LIGHT0 + 0, GL_LIGHTING_BIT},           {GL_LIGHT0 + 1, GL_LIGHTING_BIT},
    {GL_LIGHT0 + 2, GL_LIGHTING_BIT},           {GL_LIGHT0 + 3, GL_LIGHTING_BIT},
    {GL_LIGHT0 + 4, GL_LIGHTING_BIT},           {GL_LIGHT0 + 5, GL_LIGHTING_BIT},
    {GL_LIGHT0 + 6, GL_LIGHTING_BIT},           {GL_LIGHT0 + 7, GL_LIGHTING_BIT},
    {GL_RESCALE_NORMAL, GL_TRANSFORM_BIT},
};
constexpr int kNumCaps = (int)(sizeof kCaps / sizeof kCaps[0]);

// ------------------------------------------------------------------------------------------ held-back blocks
// Consecutive batched glBegin blocks with nothing between them that reaches MiniGL are drawn as one MiniGL draw
// (each draw costs MiniGL a state capture and a record; the HUD and sprites draw dozens of tiny blocks a frame,
// features/render-perf step 6). A batched block is held back at glEnd; anything that reaches MiniGL other than a
// pure query (MglBridge_Touch, first in every generated thunk) draws it first. For the next block to join it, the
// calls between them must not reach MiniGL: the attributes stay in the shadow meanwhile, and the state the game
// switches around each block (texturing, blending, the depth mask, culling, the alpha and depth tests, unit 0's
// binding and texture mode) is wanted in the shadow and applied to MiniGL only before something needs it.
// GlMiniGL_SetBlockMerging (the host; off: everything is sent at once, as before).
bool g_merge = false;
bool g_pending = false;           // a batched block held back (g_imBuf, g_pendMode)
GLenum g_pendMode = 0;
bool g_pendLit = false;
size_t g_blockStart = 0;          // where the open block's vertices start in g_imBuf (a merged one: after the others)
bool g_syncing = false;           // inside GlMiniGL_Sync: the bridge's own calls do not re-enter it
unsigned long g_blocksMerged = 0;   // blocks that joined a held-back one (GlMiniGL_MergeStats)
struct Applied {                  // MiniGL's own values of the deferred state (unit 0)
    bool tex2d = false, blend = false, cull = false, alpha = false, depth = false;
    GLuint bound = 0;
    GLenum env = GL_MODULATE, src = GL_ONE, dst = GL_ZERO;
    GLboolean depthMask = GL_TRUE;
};
Applied g_have;
struct Wanted { bool tex2d = false, cull = false, alpha = false, depth = false; };   // (the others: State g)
Wanted g_want;
void imBatchDraw(GLenum mode);
void applyDeferred();
bool deferredClean();
}  // namespace
// A held-back block drawn, then the deferred state applied: before anything else reaches MiniGL.
void GlMiniGL_Sync() {
    if (g_syncing || (!g_pending && (!g_merge || deferredClean()))) return;
    g_syncing = true;
    if (g_pending) {
        g_pending = false;
        Timed timed(g_tImDraw);
        imBatchDraw(g_pendMode);
        r.TexCoord2f(g.tc[0], g.tc[1]);   // the attributes the blocks' calls did not send, as they stand now
        r.Normal3fv(g.normal);
        r.Color4f(g.color[0], g.color[1], g.color[2], g.color[3]);
    }
    applyDeferred();
    g_syncing = false;
}
extern "C" void MglBridge_Touch(void) { GlMiniGL_Sync(); }
// MiniGL's matrices change only through the generated thunks of the matrix calls (gen_gltable.py MATRIX): the
// bridge's copies of them (frustum culling, lighting) are read again after a new generation.
uint32_t g_matrixGen = 1;
extern "C" void MglBridge_TouchMatrix(void) { GlMiniGL_Sync(); ++g_matrixGen; }
namespace {

// MiniGL's enables of the caps the bridge asks about at every lit draw or block (the lights, GL_NORMALIZE,
// GL_RESCALE_NORMAL, GL_COLOR_MATERIAL, GL_LIGHTING), kept here as the bridge sets them: ~13 library queries a lit
// draw before (features/minigl-rework step 2). A cap not set since the install is read from MiniGL once.
uint32_t g_capKnown = 0, g_capOn = 0;
// litPrepare's inputs but the matrices (the lights' shadows, the caps above, the colour material mode): a new value
// whenever one may have changed, so litPrepare can keep its result (features/minigl-rework step 8)
uint32_t g_litInGen = 1;
int capBit(GLenum cap) {
    if (cap >= GL_LIGHT0 && cap < GL_LIGHT0 + 8) return (int)(cap - GL_LIGHT0);
    switch (cap) {
    case GL_NORMALIZE: return 8;
    case GL_RESCALE_NORMAL: return 9;
    case GL_COLOR_MATERIAL: return 10;
    case GL_LIGHTING: return 11;
    default: return -1;
    }
}
bool rIsEnabled(GLenum cap) {
    const int b = capBit(cap);
    if (b < 0) return r.IsEnabled(cap) != 0;
    const uint32_t m = 1u << b;
    if (!(g_capKnown & m)) {
        g_capKnown |= m;
        if (r.IsEnabled(cap)) g_capOn |= m;
        else g_capOn &= ~m;
    }
    return (g_capOn & m) != 0;
}
bool imInside();   // inside glBegin .. glEnd (below): MiniGL refuses a cap change there, so it is read again
void rEnable(GLenum cap, bool on) {
    if (on) r.Enable(cap);
    else r.Disable(cap);
    const int b = capBit(cap);
    if (b < 0) return;
    ++g_litInGen;
    if (imInside()) {
        g_capKnown &= ~(1u << b);
        return;
    }
    g_capKnown |= 1u << b;
    if (on) g_capOn |= 1u << b;
    else g_capOn &= ~(1u << b);
}

// While the bridge lights (g_lit.cpu: its CPU path or the vertex shader), the game's GL_LIGHTING is a shadow and
// MiniGL's own stays off except for a lit draw the bridge leaves to MiniGL. It was turned off and on around every
// lit draw: each toggle made MiniGL rebuild its whole draw state for the next draw (features/render-perf).
bool g_lightOn = false;      // the game's GL_LIGHTING (while g_lit.cpu)
bool g_mglLightOn = false;   // MiniGL's
void mglLighting(bool on) {
    if (on == g_mglLightOn) return;
    g_mglLightOn = on;
    rEnable(GL_LIGHTING, on);
}
bool cpuLightingMode();   // g_lit.cpu (the lighting state is below)
bool lightingOn() { return cpuLightingMode() ? g_lightOn : rIsEnabled(GL_LIGHTING); }
// Before a draw the bridge does not light: MiniGL's lighting as the game set it.
void unlitDrawLighting() { if (cpuLightingMode()) mglLighting(g_lightOn); }

// The game's view of GL_BLEND is the shadow: while the colour is masked off, MiniGL's own blend state is the mask's.
bool capEnabled(GLenum cap) {
    if (cap == GL_STENCIL_TEST) return g.stencilTest;
    if (cap == GL_BLEND) return g.blendOn;
    if (cap == GL_LIGHTING && cpuLightingMode()) return g_lightOn;
    if (g_merge) {
        if (cap == GL_TEXTURE_2D && g.unit == 0) return g_want.tex2d;
        if (cap == GL_CULL_FACE) return g_want.cull;
        if (cap == GL_ALPHA_TEST) return g_want.alpha;
        if (cap == GL_DEPTH_TEST) return g_want.depth;
    }
    return rIsEnabled(cap);
}

bool* deferredCap(GLenum cap) {   // the wanted flag of a deferred capability, or null
    if (!g_merge) return nullptr;
    if (cap == GL_CULL_FACE) return &g_want.cull;
    if (cap == GL_ALPHA_TEST) return &g_want.alpha;
    if (cap == GL_DEPTH_TEST) return &g_want.depth;
    if (cap == GL_TEXTURE_2D && g.unit == 0) return &g_want.tex2d;
    return nullptr;
}
void GLAD_API_PTR w_Enable(GLenum cap) {
    if (bool* w = deferredCap(cap)) { *w = true; return; }
    if (g_merge && cap == GL_BLEND && !g.maskOff) { g.blendOn = true; return; }
    if (cap == GL_LIGHTING && cpuLightingMode()) {
        g_lightOn = true;           // (MiniGL's follows at the draw that needs it)
        return;
    }
    GlMiniGL_Sync();
    if (cap == GL_STENCIL_TEST) {   // no stencil buffer: shadow only
        g.stencilTest = true;
    } else if (cap == GL_BLEND) {
        g.blendOn = true;
        if (!g.maskOff) r.Enable(cap);
    } else {
        rEnable(cap, true);
    }
}
void GLAD_API_PTR w_Disable(GLenum cap) {
    if (bool* w = deferredCap(cap)) { *w = false; return; }
    if (g_merge && cap == GL_BLEND && !g.maskOff) { g.blendOn = false; return; }
    if (cap == GL_LIGHTING && cpuLightingMode()) {
        g_lightOn = false;
        mglLighting(false);         // (a MiniGL call only when it changes it)
        return;
    }
    GlMiniGL_Sync();
    if (cap == GL_STENCIL_TEST) {
        g.stencilTest = false;
    } else if (cap == GL_BLEND) {
        g.blendOn = false;
        if (!g.maskOff) r.Disable(cap);
    } else {
        rEnable(cap, false);
    }
}
GLboolean GLAD_API_PTR w_IsEnabled(GLenum cap) { return capEnabled(cap) ? GL_TRUE : GL_FALSE; }

// ------------------------------------------------------------------------------------------ current attributes
// Inside a batched Begin/End block (g_imBatch) the attributes only go into the shadow: the block is drawn from its
// own arrays, and MiniGL gets the last values once at glEnd (a library call per attribute per vertex saved).
extern bool g_imBatch;
void GLAD_API_PTR w_Color3f(GLfloat a, GLfloat b, GLfloat c) {
    g.color[0] = a; g.color[1] = b; g.color[2] = c; g.color[3] = 1;
    g.argbOk = false;
    if (!g_imBatch && !g_pending) r.Color3f(a, b, c);   // batched: sent once at glEnd
}
void GLAD_API_PTR w_Color4f(GLfloat a, GLfloat b, GLfloat c, GLfloat d) {
    g.color[0] = a; g.color[1] = b; g.color[2] = c; g.color[3] = d;
    g.argbOk = false;
    if (!g_imBatch && !g_pending) r.Color4f(a, b, c, d);   // batched: sent once at glEnd
}
void GLAD_API_PTR w_Color3ub(GLubyte a, GLubyte b, GLubyte c) {
    const float* k = ubToFloat();
    g.color[0] = k[a]; g.color[1] = k[b]; g.color[2] = k[c]; g.color[3] = 1;
    g.argb[0] = 255; g.argb[1] = a; g.argb[2] = b; g.argb[3] = c;
    g.argbOk = true;
    if (!g_imBatch && !g_pending) r.Color3ub(a, b, c);   // batched: sent once at glEnd
}
void GLAD_API_PTR w_Color4ub(GLubyte a, GLubyte b, GLubyte c, GLubyte d) {
    const float* k = ubToFloat();
    g.color[0] = k[a]; g.color[1] = k[b]; g.color[2] = k[c]; g.color[3] = k[d];
    g.argb[0] = d; g.argb[1] = a; g.argb[2] = b; g.argb[3] = c;
    g.argbOk = true;
    if (!g_imBatch && !g_pending) r.Color4ub(a, b, c, d);   // batched: sent once at glEnd
}
void GLAD_API_PTR w_Color4ubv(const GLubyte* v) {
    const float* k = ubToFloat();
    g.color[0] = k[v[0]]; g.color[1] = k[v[1]]; g.color[2] = k[v[2]]; g.color[3] = k[v[3]];
    g.argb[0] = v[3]; g.argb[1] = v[0]; g.argb[2] = v[1]; g.argb[3] = v[2];
    g.argbOk = true;
    if (!g_imBatch && !g_pending) r.Color4ubv(v);   // batched: sent once at glEnd
}
void GLAD_API_PTR w_TexCoord2f(GLfloat s, GLfloat t) {
    g.tc[0] = s; g.tc[1] = t;
    if (!g_imBatch && !g_pending) r.TexCoord2f(s, t);   // batched: sent once at glEnd
}
void GLAD_API_PTR w_TexCoord2fv(const GLfloat* v) {
    g.tc[0] = v[0]; g.tc[1] = v[1];
    if (!g_imBatch && !g_pending) r.TexCoord2fv(v);   // batched: sent once at glEnd
}
void GLAD_API_PTR w_Normal3fv(const GLfloat* v) {
    g.normal[0] = v[0]; g.normal[1] = v[1]; g.normal[2] = v[2];
    if (!g_imBatch && !g_pending) r.Normal3fv(v);   // batched: sent once at glEnd
}

// ------------------------------------------------------------------------------------------ Begin / End split
// A Begin/End block holds at most kMglMaxVertices vertices. At the 4097th the block is closed and reopened at a
// primitive boundary: lists restart clean, a strip repeats its last two vertices (the restart index stays even, so
// the winding alternates as before), a fan repeats its first and last, a line strip repeats its last. A repeated
// vertex carries the colour, texture coordinate and normal it had; the current attributes are put back afterwards.
struct VRec { float p[3]; float c[4]; float t[2]; float n[3]; };
enum Keep { kKeepNone, kKeepStrip, kKeepFan, kKeepLineStrip };
struct Immediate {
    bool in = false;
    GLenum mode = 0;
    unsigned n = 0;                 // vertices in the open block
    unsigned limit = 0xFFFFFFFFu;   // block size at which the next vertex opens a new block
    Keep keep = kKeepNone;
    bool gotFirst = false;
    VRec ring[2];                   // the last two vertices (strip), ring[cur] the last
    VRec first;                     // a fan's first vertex
    int cur = 0;
    bool lit = false;               // GL lighting computed here for this block (MiniGL's lighting is off during it)
};
Immediate g_im;
bool imInside() { return g_im.in; }

// Evergreen (GlMiniGL_SetEvergreenHints): a Begin/End block of a triangle or quad mode whose MiniGL lighting is off
// (lit here, or no lighting) is collected into one interleaved array and drawn with glDrawArrays at glEnd, through
// MiniGL's fast array path, instead of four calls per vertex into its per-vertex path (measured on the A4000: about
// 50 us a vertex that way, 24,000 vertices a frame).
struct IVtx { float p[3]; unsigned char argb[4]; float t[2]; };   // 24 bytes, MiniGL's strides stay 4-aligned
bool g_imBatch = false;   // (declared above, with the attribute setters)
std::vector<IVtx> g_imBuf;   // grows to the largest block, kept
std::vector<IVtx> g_imTmp;   // a strip or fan block, while it becomes triangles (kept too)

void imSetup(GLenum mode) {
    g_im.in = true;
    g_im.mode = mode;
    g_im.n = 0;
    g_im.gotFirst = false;
    g_im.keep = kKeepNone;
    g_im.limit = 0xFFFFFFFFu;   // modes the game does not use (LINE_LOOP, POLYGON, QUAD_STRIP): left to MiniGL
    switch (mode) {
        case GL_TRIANGLES: g_im.limit = kMglMaxVertices - 1; break;   // 4095, a multiple of 3
        case GL_QUADS: case GL_LINES: case GL_POINTS: g_im.limit = kMglMaxVertices; break;
        case GL_TRIANGLE_STRIP: g_im.limit = kMglMaxVertices; g_im.keep = kKeepStrip; break;
        case GL_TRIANGLE_FAN: g_im.limit = kMglMaxVertices; g_im.keep = kKeepFan; break;
        case GL_LINE_STRIP: g_im.limit = kMglMaxVertices; g_im.keep = kKeepLineStrip; break;
        default: break;
    }
}

bool litPrepare();                                            // lighting on the CPU, below
void litVertex(const float* n, const float* color, float out[4]);

void imPutBackAttributes() {
    r.Color4f(g.color[0], g.color[1], g.color[2], g.color[3]);
    r.TexCoord2f(g.tc[0], g.tc[1]);
    r.Normal3fv(g.normal);
}

void imReplay(const VRec& v) {
    if (g_im.lit) {
        float c[4];
        litVertex(v.n, v.c, c);
        r.Color4f(c[0], c[1], c[2], c[3]);
    } else {
        r.Color4f(v.c[0], v.c[1], v.c[2], v.c[3]);
    }
    r.TexCoord2f(v.t[0], v.t[1]);
    r.Normal3fv(v.n);
    r.Vertex3f(v.p[0], v.p[1], v.p[2]);
    ++g_im.n;
}

void imFlush() {
    r.End();
    r.Begin(g_im.mode);
    g_im.n = 0;
    switch (g_im.keep) {
        case kKeepStrip: imReplay(g_im.ring[g_im.cur ^ 1]); imReplay(g_im.ring[g_im.cur]); break;
        case kKeepFan: imReplay(g_im.first); imReplay(g_im.ring[g_im.cur]); break;
        case kKeepLineStrip: imReplay(g_im.ring[g_im.cur]); break;
        default: break;
    }
    if (g_im.keep != kKeepNone) imPutBackAttributes();
}

unsigned long g_imVerts = 0, g_imBlocks = 0;   // immediate-mode vertices and Begin blocks (GlMiniGL_DrawStats)

unsigned char toByteF(float v);   // below

inline void imAdd(float x, float y, float z) {
    ++g_imVerts;
    if (g_imBatch) {
        float c[4];
        const float* col = g.color;
        if (g_im.lit) {
            litVertex(g.normal, g.color, c);
            col = c;
            ++g_imLitVerts;
        }
        if (!g_im.lit && g.argbOk) {   // (bytes as glColor*ub gave them: what toByteF(i / 255.0f) gives back)
            g_imBuf.push_back(IVtx{{x, y, z}, {g.argb[0], g.argb[1], g.argb[2], g.argb[3]}, {g.tc[0], g.tc[1]}});
            return;
        }
        g_imBuf.push_back(IVtx{{x, y, z}, {toByteF(col[3]), toByteF(col[0]), toByteF(col[1]), toByteF(col[2])},
                               {g.tc[0], g.tc[1]}});
        return;
    }
    if (!g_im.in) {   // outside Begin: MiniGL flags the error
        r.Vertex3f(x, y, z);
        return;
    }
    if (g_im.n >= g_im.limit) imFlush();
    if (g_im.keep != kKeepNone) {
        g_im.cur ^= 1;   // written in place, no copy of the previous vertex
        VRec& v = g_im.ring[g_im.cur];
        v.p[0] = x; v.p[1] = y; v.p[2] = z;
        std::memcpy(v.c, g.color, sizeof v.c);
        std::memcpy(v.t, g.tc, sizeof v.t);
        std::memcpy(v.n, g.normal, sizeof v.n);
        if (g_im.keep == kKeepFan && !g_im.gotFirst) {
            g_im.first = v;
            g_im.gotFirst = true;
        }
    }
    if (g_im.lit) {
        float c[4];
        litVertex(g.normal, g.color, c);
        r.Color4f(c[0], c[1], c[2], c[3]);
        ++g_imLitVerts;
    }
    r.Vertex3f(x, y, z);
    ++g_im.n;
}

bool imBatchable(GLenum mode, bool lit);   // below, with the Evergreen hints
void imBatchDraw(GLenum mode);

// glBegin call sites (GlMiniGL_SiteStats): where the immediate-mode time goes. A fixed table, no allocation.
struct Site { uintptr_t pc; unsigned long blocks, verts; double sec; };
constexpr int kSites = 32;
Site g_sites[kSites];
int g_siteCur = -1;
unsigned long g_siteVerts0 = 0;

void GLAD_API_PTR w_Begin(GLenum mode) {
    ++g_imBlocks;
    g_tImStart = g_timing ? nowSec() : 0;
    {
        const uintptr_t pc = (uintptr_t)__builtin_return_address(0);
        g_siteCur = -1;
        for (int i = 0; i < kSites; ++i)
            if (g_sites[i].pc == pc || !g_sites[i].pc) { g_sites[i].pc = pc; g_siteCur = i; break; }
        g_siteVerts0 = g_imVerts;
    }
    const bool lit = litPrepare();   // colour per vertex: the current colour may change inside the block
    // joins the held-back block: the same whole-primitive mode, lighting and MiniGL state (nothing reached MiniGL
    // since, or the block would have been drawn)
    // (a strip or fan joins as the triangles w_End makes of it)
    const GLenum asMode = mode == GL_TRIANGLE_STRIP || mode == GL_TRIANGLE_FAN ? GL_TRIANGLES : mode;
    if (g_pending && asMode == g_pendMode && (asMode == GL_TRIANGLES || asMode == GL_QUADS) && lit == g_pendLit &&
        imBatchable(mode, lit) && deferredClean() &&
        (lit ? !g_mglLightOn : (!cpuLightingMode() || g_mglLightOn == g_lightOn))) {
        imSetup(mode);
        g_im.lit = lit;
        g_imBatch = true;
        g_pending = false;   // (open again: a call reaching MiniGL inside it must not draw half of it)
        g_blockStart = g_imBuf.size();
        ++g_blocksMerged;
        return;
    }
    GlMiniGL_Sync();
    imSetup(mode);
    g_im.lit = lit;
    if (lit) mglLighting(false);
    else unlitDrawLighting();
    g_imBatch = imBatchable(mode, lit);
    if (g_imBatch) g_imBuf.clear();
    else r.Begin(mode);
    g_blockStart = 0;
}
void GLAD_API_PTR w_End() {
    g_im.in = false;
    if (g_imBatch && g_merge) {   // held back: drawn by the next call that reaches MiniGL (GlMiniGL_Sync)
        // whole primitives only (alone, MiniGL drops a short tail; merged, it would shift every later one)
        const size_t unit = g_im.mode == GL_TRIANGLES ? 3 : g_im.mode == GL_QUADS ? 4 : 1;
        if (g_imBuf.size() > g_blockStart) g_imBuf.resize(g_blockStart + (g_imBuf.size() - g_blockStart) / unit * unit);
        GLenum pendMode = g_im.mode;
        if (pendMode == GL_TRIANGLE_STRIP || pendMode == GL_TRIANGLE_FAN) {
            // as triangles, so the next block can join it: each keeps its winding and its last vertex (the
            // flat-shading one), in the strip's or fan's order
            g_imTmp.assign(g_imBuf.begin() + (std::ptrdiff_t)g_blockStart, g_imBuf.end());
            g_imBuf.resize(g_blockStart);
            const bool fan = pendMode == GL_TRIANGLE_FAN;
            for (size_t i = 0; i + 2 < g_imTmp.size(); ++i) {
                const size_t a = fan ? 0 : (i & 1) ? i + 1 : i, b = fan ? i + 1 : (i & 1) ? i : i + 1;
                g_imBuf.push_back(g_imTmp[a]);
                g_imBuf.push_back(g_imTmp[b]);
                g_imBuf.push_back(g_imTmp[i + 2]);
            }
            pendMode = GL_TRIANGLES;
        }
        g_imBatch = false;
        ++g_imBatched;
        g_pending = true;
        g_pendMode = pendMode;
        g_pendLit = g_im.lit;
    } else if (g_imBatch) {
        g_imBatch = false;
        ++g_imBatched;
        Timed timed(g_tImDraw);
        imBatchDraw(g_im.mode);
        r.TexCoord2f(g.tc[0], g.tc[1]);   // the attributes the block's calls did not send (the colour: imBatchDraw)
        r.Normal3fv(g.normal);
        if (g_imBuf.empty()) r.Color4f(g.color[0], g.color[1], g.color[2], g.color[3]);
    } else {
        r.End();
    }
    const double dt = g_timing ? nowSec() - g_tImStart : 0;
    g_tIm += dt;
    if (g_siteCur >= 0) {
        Site& st = g_sites[g_siteCur];
        ++st.blocks;
        st.verts += g_imVerts - g_siteVerts0;
        st.sec += dt;
    }
    if (g_im.lit) {
        g_im.lit = false;   // (MiniGL's lighting stays off)
        if (!g_pending) r.Color4f(g.color[0], g.color[1], g.color[2], g.color[3]);   // (else: at the draw)
    }
}
void GLAD_API_PTR w_Vertex2f(GLfloat x, GLfloat y) { imAdd(x, y, 0.0f); }
void GLAD_API_PTR w_Vertex3f(GLfloat x, GLfloat y, GLfloat z) { imAdd(x, y, z); }
void GLAD_API_PTR w_Vertex3fv(const GLfloat* v) { imAdd(v[0], v[1], v[2]); }
void GLAD_API_PTR w_Vertex2s(GLshort x, GLshort y) { imAdd((GLfloat)x, (GLfloat)y, 0.0f); }

// ------------------------------------------------------------------------------------------ VBOs
// A buffer is a malloc'd copy. MiniGL keeps the client pointer it was given, so the storage must outlive every
// array that points into it: a buffer that moves (glBufferData with another size) re-points those arrays at once,
// and a buffer deleted while an array still uses it is orphaned (kept until the array is pointed elsewhere).
struct Buf { unsigned char* data = nullptr; size_t size = 0; bool used = false; };
void cullForget(GLuint buf);   // frustum culling, below: a buffer's kept boxes are dropped when its data changes
void litForget(GLuint buf);    // lighting on the CPU, below: a buffer's lit colours likewise
void egForget(const void* p, size_t n);   // Evergreen's resident array copies of [p, p + n), below
std::vector<Buf> g_bufs;   // index = name; [0] unused. Grows only in glGenBuffers (load time).
std::vector<Buf> g_orphans;   // deleted buffers' storage an array still points into
GLuint g_arrayBuffer = 0;

struct ArrayState {
    GLuint buf = 0; uintptr_t off = 0; const void* raw = nullptr; GLint size = 0; GLenum type = 0; GLsizei stride = 0;
    const unsigned char* keep = nullptr;   // an orphaned buffer's storage this array still points into
};
ArrayState g_vArr, g_nArr, g_tArr;

Buf* bufOf(GLuint name) { return name > 0 && name < g_bufs.size() && g_bufs[name].used ? &g_bufs[name] : nullptr; }

const void* arrayPointer(const ArrayState& a) {
    if (!a.buf) return a.raw;
    const Buf* b = bufOf(a.buf);
    return b && b->data ? (const void*)(b->data + a.off) : nullptr;
}

void applyVertex() { r.VertexPointer(g_vArr.size, g_vArr.type, g_vArr.stride, arrayPointer(g_vArr)); }
void applyNormal() { r.NormalPointer(g_nArr.type, g_nArr.stride, arrayPointer(g_nArr)); }
void applyTexCoord() { r.TexCoordPointer(g_tArr.size, g_tArr.type, g_tArr.stride, arrayPointer(g_tArr)); }

// Frees orphaned storage no array points into any more.
void collectOrphans() {
    for (size_t i = 0; i < g_orphans.size();) {
        const unsigned char* data = g_orphans[i].data;
        if (g_vArr.keep == data || g_nArr.keep == data || g_tArr.keep == data) {
            ++i;
            continue;
        }
        egForget(data, g_orphans[i].size);   // (a draw may have kept a copy since the delete)
        std::free(g_orphans[i].data);
        g_orphans[i] = g_orphans.back();
        g_orphans.pop_back();
    }
}

void GLAD_API_PTR w_GenBuffers(GLsizei n, GLuint* names) {
    if (g_bufs.empty()) g_bufs.resize(1);
    for (GLsizei i = 0; i < n; ++i) {
        size_t slot = 1;
        while (slot < g_bufs.size() && g_bufs[slot].used) ++slot;
        if (slot == g_bufs.size()) g_bufs.emplace_back();
        g_bufs[slot].used = true;
        names[i] = (GLuint)slot;
    }
}
void GLAD_API_PTR w_DeleteBuffers(GLsizei n, const GLuint* names) {
    GlMiniGL_Sync();
    for (GLsizei i = 0; i < n; ++i) {
        Buf* b = bufOf(names[i]);
        if (!b) continue;
        cullForget(names[i]);
        litForget(names[i]);
        egForget(b->data, b->size);
        bool referenced = false;
        for (ArrayState* a : {&g_vArr, &g_nArr, &g_tArr})
            if (a->buf == names[i]) {   // MiniGL keeps its pointer: it stays valid, owned by the orphan list
                a->raw = b->data ? (const void*)(b->data + a->off) : nullptr;
                a->keep = b->data;
                a->buf = 0;
                referenced = b->data != nullptr;
            }
        if (referenced) g_orphans.push_back(*b);
        else std::free(b->data);
        *b = Buf{};
        if (g_arrayBuffer == names[i]) g_arrayBuffer = 0;
    }
}
void GLAD_API_PTR w_BindBuffer(GLenum target, GLuint name) {
    GlMiniGL_Sync();
    if (target == GL_ARRAY_BUFFER) g_arrayBuffer = name;   // element arrays are not used
}
void GLAD_API_PTR w_BufferData(GLenum target, GLsizeiptr size, const void* data, GLenum) {
    GlMiniGL_Sync();
    if (target != GL_ARRAY_BUFFER) return;
    Timed timed(g_tBuf);
    Buf* b = bufOf(g_arrayBuffer);
    if (!b || size < 0) return;
    cullForget(g_arrayBuffer);   // new contents: the boxes of its ranges are measured again
    litForget(g_arrayBuffer);
    if (!b->data || b->size != (size_t)size) {
        unsigned char* old = b->data;
        const size_t oldSize = b->size;
        b->data = size ? (unsigned char*)std::malloc((size_t)size) : nullptr;
        b->size = b->data ? (size_t)size : 0;
        // the storage moved: arrays into this buffer follow before the old copy goes
        if (g_vArr.buf == g_arrayBuffer) applyVertex();
        if (g_nArr.buf == g_arrayBuffer) applyNormal();
        if (g_tArr.buf == g_arrayBuffer) applyTexCoord();
        egForget(old, oldSize);   // freed: malloc may hand the address to an array that is not a buffer's
        std::free(old);
    }
    egForget(b->data, b->size);   // (new storage too: malloc may hand back an address with copies still keyed on it)
    if (b->data && b->size) {
        if (data) std::memcpy(b->data, data, b->size);
        else std::memset(b->data, 0, b->size);
    }
}
void GLAD_API_PTR w_GetBufferSubData(GLenum target, GLintptr offset, GLsizeiptr size, void* out) {
    const Buf* b = target == GL_ARRAY_BUFFER ? bufOf(g_arrayBuffer) : nullptr;
    if (!b || !out || offset < 0 || size < 0 || (size_t)offset + (size_t)size > b->size) return;
    std::memcpy(out, b->data + offset, (size_t)size);
}

void GLAD_API_PTR w_VertexPointer(GLint size, GLenum type, GLsizei stride, const void* p) {
    GlMiniGL_Sync();
    g_vArr = ArrayState{g_arrayBuffer, (uintptr_t)p, p, size, type, stride, nullptr};
    applyVertex();
    collectOrphans();
}
void GLAD_API_PTR w_NormalPointer(GLenum type, GLsizei stride, const void* p) {
    GlMiniGL_Sync();
    g_nArr = ArrayState{g_arrayBuffer, (uintptr_t)p, p, 3, type, stride, nullptr};
    applyNormal();
    collectOrphans();
}
void GLAD_API_PTR w_TexCoordPointer(GLint size, GLenum type, GLsizei stride, const void* p) {
    GlMiniGL_Sync();
    g_tArr = ArrayState{g_arrayBuffer, (uintptr_t)p, p, size, type, stride, nullptr};
    applyTexCoord();
    collectOrphans();
}

void freeBuffers() {
    for (Buf& b : g_bufs) std::free(b.data);
    for (Buf& o : g_orphans) std::free(o.data);   // (install and shutdown: no hints, nothing to forget)
    std::vector<Buf>().swap(g_bufs);
    std::vector<Buf>().swap(g_orphans);
    g_arrayBuffer = 0;
    g_vArr = g_nArr = g_tArr = ArrayState{};
}

// ------------------------------------------------------------------------------------------ frustum culling
// Renderer stage 2a (features/bridge-culling): a VBO range's bounding box is kept from its first draw; a later draw
// whose box lies entirely outside one clip plane is dropped before lighting and before MiniGL. Conservative: what GL
// would clip away completely is all that is skipped. CTW_CULL=0 turns it off.
struct Box { float lo[3], hi[3]; bool valid; uint32_t gen; };
struct Culling {
    bool on = true;
    std::unordered_map<uint64_t, Box> boxes;   // (buffer, first, count) -> box; grows when a range is first drawn
    std::vector<uint32_t> gen;                 // per buffer name: bumped when its data changes (a box of an older
                                               // generation is measured again)
    unsigned long drawn = 0, culled = 0;
};
Culling g_cull;

inline bool cullKey(GLuint buf, GLint first, GLsizei count, uint64_t* key) {
    if (buf >= (1u << 16) || first < 0 || first >= (1 << 24) || count <= 0 || count >= (1 << 24)) return false;
    *key = (uint64_t)buf << 48 | (uint64_t)first << 24 | (uint64_t)count;
    return true;
}
void cullForget(GLuint buf) {   // the buffer's data changed or it was deleted: O(1), its boxes become stale
    if (buf >= g_cull.gen.size()) g_cull.gen.resize((size_t)buf + 1, 0);   // grows with glGenBuffers' names (load)
    ++g_cull.gen[buf];
}
inline uint32_t cullGen(GLuint buf) { return buf < g_cull.gen.size() ? g_cull.gen[buf] : 0; }

// True when the draw can be skipped.
float g_cullM[16];            // projection * modelview as of g_cullGen
uint32_t g_cullGen = 0;
bool cullDraw(GLenum mode, GLint first, GLsizei count) {
    // VBO ranges at offset 0 only (the key has no offset or stride; the world's blocks are drawn so), and not the
    // tiny ranges of debug paths (one triangle per draw would fill the cache)
    if (!g_cull.on || g_im.in || !g_vArr.buf || g_vArr.off != 0 || g_vArr.type != GL_FLOAT || g_vArr.size < 3 ||
        count < 12)
        return false;
    if (mode != GL_TRIANGLES && mode != GL_TRIANGLE_STRIP && mode != GL_TRIANGLE_FAN && mode != GL_QUADS) return false;
    uint64_t key;
    if (!cullKey(g_vArr.buf, first, count, &key)) return false;
    auto it = g_cull.boxes.find(key);
    const uint32_t gen = cullGen(g_vArr.buf);
    if (it == g_cull.boxes.end() || it->second.gen != gen) {
        Box b{{0, 0, 0}, {0, 0, 0}, false, gen};
        const unsigned char* p = (const unsigned char*)arrayPointer(g_vArr);
        const Buf* buf = bufOf(g_vArr.buf);
        const size_t stride = g_vArr.stride ? (size_t)g_vArr.stride : (size_t)g_vArr.size * sizeof(float);
        if (p && buf && g_vArr.off + ((size_t)first + (size_t)count - 1) * stride + 3 * sizeof(float) <= buf->size) {
            for (GLsizei i = 0; i < count; ++i) {
                const float* v = (const float*)(p + ((size_t)first + (size_t)i) * stride);
                for (int k = 0; k < 3; ++k) {
                    if (!b.valid || v[k] < b.lo[k]) b.lo[k] = v[k];
                    if (!b.valid || v[k] > b.hi[k]) b.hi[k] = v[k];
                }
                b.valid = true;
            }
        }
        it = g_cull.boxes.insert_or_assign(key, b).first;
    }
    const Box& b = it->second;
    if (!b.valid) return false;
    float* const m = g_cullM;
    if (g_cullGen != g_matrixGen) {   // (the matrices as they were at the last draw: the product kept)
        float mv[16], pr[16];
        r.GetFloatv(GL_MODELVIEW_MATRIX, mv);
        r.GetFloatv(GL_PROJECTION_MATRIX, pr);
        for (int c = 0; c < 4; ++c)   // m = pr * mv, column-major
            for (int rr = 0; rr < 4; ++rr)
                m[c * 4 + rr] = pr[rr] * mv[c * 4] + pr[4 + rr] * mv[c * 4 + 1] + pr[8 + rr] * mv[c * 4 + 2] +
                                pr[12 + rr] * mv[c * 4 + 3];
        g_cullGen = g_matrixGen;
    }
    unsigned outside = 0x3F;   // bit per plane: every corner is outside it so far
    for (int corner = 0; corner < 8 && outside; ++corner) {
        const float x = (corner & 1) ? b.hi[0] : b.lo[0], y = (corner & 2) ? b.hi[1] : b.lo[1],
                    z = (corner & 4) ? b.hi[2] : b.lo[2];
        const float cx = m[0] * x + m[4] * y + m[8] * z + m[12], cy = m[1] * x + m[5] * y + m[9] * z + m[13],
                    cz = m[2] * x + m[6] * y + m[10] * z + m[14], cw = m[3] * x + m[7] * y + m[11] * z + m[15];
        unsigned o = 0;
        if (cx < -cw) o |= 1;
        if (cx > cw) o |= 2;
        if (cy < -cw) o |= 4;
        if (cy > cw) o |= 8;
        if (cz < -cw) o |= 16;
        if (cz > cw) o |= 32;
        outside &= o;
    }
    if (outside) { ++g_cull.culled; return true; }
    ++g_cull.drawn;
    return false;
}

// ------------------------------------------------------------------------------------------ lighting on the CPU
// GL 1.5 section 2.14.1 for what the game uses (features/cpu-lighting): directional lights, the scene ambient, colour
// material, no specular (the material's default specular is 0 and nothing sets it), one-sided. A library that cannot
// light (the Evergreen minigl68k refuses every lit draw) gets the lit colour per vertex with its own lighting off.
// Other configurations (a positional or spot light, two-sided lighting) go to MiniGL unchanged.
constexpr int kLights = 8;
struct LightShadow {
    float eye[4];          // GL_POSITION in eye space (the modelview of its glLightfv)
    float amb[4], dif[4];
    bool spot = false;     // a spot cutoff other than 180 was set
};
struct Lighting {
    bool cpu = false;
    LightShadow light[kLights];
    float sceneAmb[4] = {0.2f, 0.2f, 0.2f, 1.0f};
    bool twoSide = false;
    bool normalArray = false;            // GL_NORMAL_ARRAY enabled (client state shadow)
    std::vector<unsigned char> colors;   // lit RGBA per array index: grows to the largest draw, kept
    // set by litPrepare for one draw
    float nm[9];                         // normal matrix: inverse transpose of the modelview's 3x3, row-major
    float scale;                         // 1, or GL_RESCALE_NORMAL's factor
    bool normalize;
    int count;
    float L[kLights][3], la[kLights][3], ld[kLights][3];
    bool cm;                             // colour material on
    GLenum cmMode;
};
Lighting g_lit;
bool cpuLightingMode() { return g_lit.cpu; }

void litReset() {
    const bool cpu = g_lit.cpu;
    g_lit = Lighting{};
    g_lit.cpu = cpu;
    g_lightOn = g_mglLightOn = false;   // (a new context: lighting off)
    for (int i = 0; i < kLights; ++i) {
        LightShadow& l = g_lit.light[i];
        const float d = i == 0 ? 1.0f : 0.0f;   // GL_LIGHT0's diffuse is white, the others' black
        l.eye[0] = 0; l.eye[1] = 0; l.eye[2] = 1; l.eye[3] = 0;
        l.amb[0] = l.amb[1] = l.amb[2] = 0; l.amb[3] = 1;
        l.dif[0] = l.dif[1] = l.dif[2] = d; l.dif[3] = 1;
    }
    g_lit.colors.reserve(4 * 4096);
}

// GL_LIGHTING on, the lights within the formula: fills the per-draw state and answers true.
bool litPrepare() {
    if (!g_lit.cpu || g_im.in || !lightingOn() || g_lit.twoSide) return false;
    // the inputs as at the last call: its result stands (the per-draw state it filled is untouched since)
    static uint32_t inGen = 0, matGen = 0;
    static bool kept = false;
    if (inGen == g_litInGen && matGen == g_matrixGen) return kept;
    inGen = g_litInGen;
    matGen = g_matrixGen;
    kept = false;
    g_lit.count = 0;
    for (int i = 0; i < kLights; ++i) {
        if (!rIsEnabled(GL_LIGHT0 + i)) continue;
        const LightShadow& l = g_lit.light[i];
        if (l.eye[3] != 0.0f || l.spot) return false;   // positional or spot: not done here
        float x = l.eye[0], y = l.eye[1], z = l.eye[2];
        const float len = std::sqrt(x * x + y * y + z * z);
        if (len > 0) { x /= len; y /= len; z /= len; }
        float* L = g_lit.L[g_lit.count];
        L[0] = x; L[1] = y; L[2] = z;
        for (int k = 0; k < 3; ++k) { g_lit.la[g_lit.count][k] = l.amb[k]; g_lit.ld[g_lit.count][k] = l.dif[k]; }
        ++g_lit.count;
    }
    // the normal matrix of the modelview, kept while the matrices stay (g_matrixGen)
    static uint32_t nmGen = 0;
    static float nmKept[9];
    if (nmGen == g_matrixGen) {
        std::memcpy(g_lit.nm, nmKept, sizeof nmKept);
    } else {
    float m[16];
    r.GetFloatv(GL_MODELVIEW_MATRIX, m);
    // A = the 3x3 (column-major m: A[row][col] = m[col * 4 + row]); the normal matrix is cofactor(A) / det(A).
    const float a00 = m[0], a01 = m[4], a02 = m[8], a10 = m[1], a11 = m[5], a12 = m[9], a20 = m[2], a21 = m[6],
                a22 = m[10];
    const float c00 = a11 * a22 - a12 * a21, c01 = a12 * a20 - a10 * a22, c02 = a10 * a21 - a11 * a20;
    const float c10 = a02 * a21 - a01 * a22, c11 = a00 * a22 - a02 * a20, c12 = a01 * a20 - a00 * a21;
    const float c20 = a01 * a12 - a02 * a11, c21 = a02 * a10 - a00 * a12, c22 = a00 * a11 - a01 * a10;
    const float det = a00 * c00 + a01 * c01 + a02 * c02;
    const float inv = det != 0.0f ? 1.0f / det : 0.0f;
    const float nm[9] = {c00 * inv, c01 * inv, c02 * inv, c10 * inv, c11 * inv, c12 * inv, c20 * inv, c21 * inv,
                         c22 * inv};
    std::memcpy(g_lit.nm, nm, sizeof nm);
    std::memcpy(nmKept, nm, sizeof nm);
    nmGen = g_matrixGen;
    }
    const float* nm = g_lit.nm;
    g_lit.normalize = rIsEnabled(GL_NORMALIZE);
    g_lit.scale = 1.0f;
    if (!g_lit.normalize && rIsEnabled(GL_RESCALE_NORMAL)) {   // 1 / |third row of the inverse|
        const float x = nm[2], y = nm[5], z = nm[8];
        const float l = std::sqrt(x * x + y * y + z * z);
        g_lit.scale = l > 0 ? 1.0f / l : 1.0f;
    }
    g_lit.cm = rIsEnabled(GL_COLOR_MATERIAL);
    g_lit.cmMode = g.cmMode;
    kept = true;
    return true;
}

// The material's ambient and diffuse for a current colour (colour material, else GL's defaults; glMaterial is not
// used by the game and not shadowed).
inline void litMaterial(const float* color, const float*& ca, const float*& cd) {
    static const float kAmb[4] = {0.2f, 0.2f, 0.2f, 1.0f}, kDif[4] = {0.8f, 0.8f, 0.8f, 1.0f};
    const bool both = g_lit.cm && g_lit.cmMode == GL_AMBIENT_AND_DIFFUSE;
    ca = (both || (g_lit.cm && g_lit.cmMode == GL_AMBIENT)) ? color : kAmb;
    cd = (both || (g_lit.cm && g_lit.cmMode == GL_DIFFUSE)) ? color : kDif;
}

inline float clamp01(float v) { return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v; }

void litVertex(const float* n, const float* color, float out[4]) {
    const float* ca;
    const float* cd;
    litMaterial(color, ca, cd);
    const float* M = g_lit.nm;
    float x = M[0] * n[0] + M[1] * n[1] + M[2] * n[2];
    float y = M[3] * n[0] + M[4] * n[1] + M[5] * n[2];
    float z = M[6] * n[0] + M[7] * n[1] + M[8] * n[2];
    if (g_lit.normalize) {
        const float l = std::sqrt(x * x + y * y + z * z);
        if (l > 0) { x /= l; y /= l; z /= l; }
    } else {
        x *= g_lit.scale; y *= g_lit.scale; z *= g_lit.scale;
    }
    float c[3];
    for (int k = 0; k < 3; ++k) c[k] = g_lit.sceneAmb[k] * ca[k];
    for (int i = 0; i < g_lit.count; ++i) {
        const float* L = g_lit.L[i];
        float d = x * L[0] + y * L[1] + z * L[2];
        if (d < 0) d = 0;
        for (int k = 0; k < 3; ++k) c[k] += g_lit.la[i][k] * ca[k] + d * g_lit.ld[i][k] * cd[k];
    }
    out[0] = clamp01(c[0]); out[1] = clamp01(c[1]); out[2] = clamp01(c[2]); out[3] = clamp01(cd[3]);
}

inline unsigned char toByte(float v) { return (unsigned char)(v * 255.0f + 0.5f); }
unsigned char toByteF(float v) { return toByte(clamp01(v)); }

// Lit colours kept per buffer range (features/lit-cache). For a normal matrix M = s * R (a rotation and a uniform
// scale, as the game's modelviews are), the diffuse term of a vertex depends only on n and K = M^T L (divided by s
// under GL_NORMALIZE, times GL_RESCALE_NORMAL's factor else): a camera that turns turns the normals and the light
// together. So a static range is lit once and lit again only when K, the light colours, the scene ambient or the
// material move by more than kLitTol (about 0.4 of a colour step per light).
const float kLitTol = 1e-3f;
const int kLitKey = 3 * 3 * kLights + 3 + 8 + 2;   // K, la, ld per light; scene ambient; ca, cd; count, normalize
// A range's colours are valid while its buffer's generation is the one it was lit at, the normal array has the same
// offset and stride, the key is within kLitTol, and every vertex of it still carries the range's stamp (a range
// that overlaps it and was lit since has written its own: per-vertex stamps, so draws of one buffer with different
// keys, e.g. material colours, do not invalidate each other).
struct LitRange { uint32_t gen = 0xffffffffu, stamp = 0; uintptr_t off = 0; GLsizei stride = 0; float key[kLitKey]; };
uint32_t g_litStamp = 0;
std::unordered_map<uint64_t, LitRange> g_litRanges;
std::vector<std::vector<unsigned char>> g_litStore;   // per buffer name: lit A R G B per vertex index
std::vector<uint32_t> g_litGen;                       // per buffer name: bumped when its data changes
std::vector<std::vector<uint32_t>> g_litOwner;        // per buffer name: the stamp of the range that lit each vertex

void litForget(GLuint buf) {
    if (buf >= g_litGen.size()) g_litGen.resize((size_t)buf + 1, 0);
    ++g_litGen[buf];
    if (buf < g_litStore.size()) std::vector<unsigned char>().swap(g_litStore[buf]);
    if (buf < g_litOwner.size()) std::vector<uint32_t>().swap(g_litOwner[buf]);
}

bool litKeyNear(const float* a, const float* b) {
    for (int k = 0; k < kLitKey; ++k)
        if (std::fabs(a[k] - b[k]) > kLitTol) return false;
    return true;
}

// The key of the current lighting for one draw; false when M is not a rotation times a uniform scale.
bool litKey(const float* color, float* key, float K[kLights][3]) {
    const float* M = g_lit.nm;   // row-major
    float len2[3];
    for (int c = 0; c < 3; ++c) len2[c] = M[c] * M[c] + M[3 + c] * M[3 + c] + M[6 + c] * M[6 + c];
    const float d01 = M[0] * M[1] + M[3] * M[4] + M[6] * M[7], d02 = M[0] * M[2] + M[3] * M[5] + M[6] * M[8];
    const float d12 = M[1] * M[2] + M[4] * M[5] + M[7] * M[8];
    const float tol = 1e-4f * len2[0];
    if (std::fabs(len2[1] - len2[0]) > tol || std::fabs(len2[2] - len2[0]) > tol || std::fabs(d01) > tol ||
        std::fabs(d02) > tol || std::fabs(d12) > tol || len2[0] <= 0.0f)
        return false;
    const float f = g_lit.normalize ? 1.0f / std::sqrt(len2[0]) : g_lit.scale;
    const float* ca;
    const float* cd;
    litMaterial(color, ca, cd);
    int k = 0;
    for (int i = 0; i < kLights; ++i) {
        if (i < g_lit.count) {
            const float* L = g_lit.L[i];   // n_eye . L = (M n) . L = n . (M^T L)
            for (int c = 0; c < 3; ++c) K[i][c] = (M[c] * L[0] + M[3 + c] * L[1] + M[6 + c] * L[2]) * f;
        } else {
            K[i][0] = K[i][1] = K[i][2] = 0.0f;
        }
        for (int c = 0; c < 3; ++c) key[k++] = K[i][c];
        for (int c = 0; c < 3; ++c) key[k++] = i < g_lit.count ? g_lit.la[i][c] : 0.0f;
        for (int c = 0; c < 3; ++c) key[k++] = i < g_lit.count ? g_lit.ld[i][c] : 0.0f;
    }
    for (int c = 0; c < 3; ++c) key[k++] = g_lit.sceneAmb[c];
    for (int c = 0; c < 4; ++c) key[k++] = ca[c];
    for (int c = 0; c < 4; ++c) key[k++] = cd[c];
    key[k++] = (float)g_lit.count;
    key[k++] = g_lit.normalize ? 1.0f : 0.0f;
    return true;
}

// litKey's check and its K for light 0, without the rest of the key: the vertex shader takes one light
// (gpuLitDraw). The same arithmetic as litKey's, so the same K.
bool litK0(float K0[3]) {
    const float* M = g_lit.nm;   // row-major
    float len2[3];
    for (int c = 0; c < 3; ++c) len2[c] = M[c] * M[c] + M[3 + c] * M[3 + c] + M[6 + c] * M[6 + c];
    const float d01 = M[0] * M[1] + M[3] * M[4] + M[6] * M[7], d02 = M[0] * M[2] + M[3] * M[5] + M[6] * M[8];
    const float d12 = M[1] * M[2] + M[4] * M[5] + M[7] * M[8];
    const float tol = 1e-4f * len2[0];
    if (std::fabs(len2[1] - len2[0]) > tol || std::fabs(len2[2] - len2[0]) > tol || std::fabs(d01) > tol ||
        std::fabs(d02) > tol || std::fabs(d12) > tol || len2[0] <= 0.0f)
        return false;
    const float f = g_lit.normalize ? 1.0f / std::sqrt(len2[0]) : g_lit.scale;
    if (g_lit.count) {
        const float* L = g_lit.L[0];
        for (int c = 0; c < 3; ++c) K0[c] = (M[c] * L[0] + M[3 + c] * L[1] + M[6 + c] * L[2]) * f;
    } else {
        K0[0] = K0[1] = K0[2] = 0.0f;
    }
    return true;
}

// litVertex through the key: the same arithmetic with M applied to L instead of n.
void litVertexK(const float* n, const float K[kLights][3], const float* color, unsigned char* o) {
    const float* ca;
    const float* cd;
    litMaterial(color, ca, cd);
    float inv = 1.0f;
    if (g_lit.normalize) {
        const float l = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        inv = l > 0 ? 1.0f / l : 0.0f;
    }
    float c[3];
    for (int k = 0; k < 3; ++k) c[k] = g_lit.sceneAmb[k] * ca[k];
    for (int i = 0; i < g_lit.count; ++i) {
        float d = (n[0] * K[i][0] + n[1] * K[i][1] + n[2] * K[i][2]) * inv;
        if (d < 0) d = 0;
        for (int k = 0; k < 3; ++k) c[k] += g_lit.la[i][k] * ca[k] + d * g_lit.ld[i][k] * cd[k];
    }
    o[0] = toByte(clamp01(cd[3])); o[1] = toByte(clamp01(c[0])); o[2] = toByte(clamp01(c[1])); o[3] = toByte(clamp01(c[2]));
}

unsigned long g_litReused = 0, g_litRelit = 0;   // ranges served from the cache / lit (GlMiniGL_LitStats)

// A lit glDrawArrays: the lit colours of [first, first + count) as a colour array, MiniGL's lighting off for the draw.
// False when the draw is not lit here (the caller draws as usual).
// Lighting in the vertex shader (features/gpu-vertex-work step 1). The driver computes, per vertex,
// rgb = clamp(A + max(n . K, 0) * D), alpha = clamp(cd alpha): litVertexK for one light, with its 1 / |n| under
// GL_NORMALIZE (K.w = 1 asks for it).
bool egDrawBegin(bool lit);   // below, with the Evergreen hints
extern bool g_colorArrayOn;   // below, with the client states
bool g_gpuLitOffered = false;   // the library answered the probe
bool g_gpuLit = false;          // in use
unsigned g_gpuLitDropRun = 0;   // consecutive drops: the driver refuses everything (MGLEgArrays=0 ...)
unsigned long g_gpuLitDraws = 0, g_gpuLitDrops = 0;
// lit draws left on the CPU, by reason: mode, no float normal array, lights or two-sided, modelview not a rotation
unsigned long g_gpuLitWhy[4] = {0, 0, 0, 0};

// A lit draw drawn on the CPU path (litArrays), as w_DrawArrays does.
void cpuLitDraw(GLenum mode, GLint first, GLsizei count);

// A lit glDrawArrays drawn with the light in the vertex shader; false when it is not (the caller lights on the CPU).
bool gpuLitDraw(GLenum mode, GLint first, GLsizei count) {
    if (!g_gpuLit || first < 0 || count <= 0) return false;
    if (!lightingOn()) return false;   // not lit at all
    if (mode != GL_TRIANGLES && mode != GL_TRIANGLE_STRIP && mode != GL_QUADS) { ++g_gpuLitWhy[0]; return false; }
    if (mode == GL_TRIANGLE_STRIP && count > kMglMaxVertices) { ++g_gpuLitWhy[0]; return false; }
    const float* np = (const float*)arrayPointer(g_nArr);
    if (!g_lit.normalArray || !np || g_nArr.type != GL_FLOAT || g_colorArrayOn) { ++g_gpuLitWhy[1]; return false; }
    if (!litPrepare() || g_lit.count > 1) { ++g_gpuLitWhy[2]; return false; }
    float K0[3];
    if (!litK0(K0)) { ++g_gpuLitWhy[3]; return false; }
    const float* ca;
    const float* cd;
    litMaterial(g.color, ca, cd);
    float p[12];
    for (int k = 0; k < 3; ++k) {
        p[k] = g_lit.count ? K0[k] : 0.0f;
        p[4 + k] = g_lit.sceneAmb[k] * ca[k] + (g_lit.count ? g_lit.la[0][k] * ca[k] : 0.0f);
        p[8 + k] = g_lit.count ? g_lit.ld[0][k] * cd[k] : 0.0f;
    }
    p[3] = g_lit.normalize ? 1.0f : 0.0f;
    p[7] = cd[3];
    p[11] = 0.0f;
    // one MiniGL draw per chunk (lists at whole primitives); a chunk the driver refuses is lit on the CPU
    const GLsizei chunk = mode == GL_TRIANGLES ? kMglMaxVertices - 1 : kMglMaxVertices;
    for (GLsizei s = 0; s < count; s += chunk) {
        const GLsizei n = count - s < chunk ? count - s : chunk;
        mglLighting(false);
        egDrawBegin(true);   // the static hint as for any draw; the normal array stays on
        g_mglx.Hint(kEgHintObjectLight, (GLenum)(uintptr_t)p);
        r.DrawArrays(mode, first + s, n);
        g_mglx.Hint(kEgHintObjectLight, 0);
        GLint dropped = 0;
        r.GetIntegerv(kEgQueryObjLightDropped, &dropped);
        if (dropped) {
            ++g_gpuLitDrops;
            if (++g_gpuLitDropRun >= 64) g_gpuLit = false;   // refused every time: stop asking
            cpuLitDraw(mode, first + s, n);
        } else {
            g_gpuLitDropRun = 0;
            ++g_gpuLitDraws;
        }
    }
    return true;
}

bool litArrays(GLint first, GLsizei count) {
    if (first < 0 || count <= 0) return false;
    const float* np = (const float*)arrayPointer(g_nArr);
    const bool perVertex = g_lit.normalArray && np && g_nArr.type == GL_FLOAT;
    // another normal type (or an array whose storage is gone): not lit here, the draw goes to MiniGL as it is
    if (g_lit.normalArray && !perVertex) return false;
    if (!litPrepare()) return false;
    const size_t end = (size_t)first + (size_t)count;
    const size_t step = perVertex ? (g_nArr.stride ? (size_t)g_nArr.stride : 3 * sizeof(float)) : 0;
    unsigned char* out = nullptr;
    float key[kLitKey], K[kLights][3];
    if (perVertex && g_nArr.buf && litKey(g.color, key, K)) {   // a buffer object's range: kept between draws
        const GLuint buf = g_nArr.buf;
        if (buf >= g_litStore.size()) g_litStore.resize((size_t)buf + 1);
        if (buf >= g_litGen.size()) g_litGen.resize((size_t)buf + 1, 0);
        if (buf >= g_litOwner.size()) g_litOwner.resize((size_t)buf + 1);
        std::vector<unsigned char>& store = g_litStore[buf];
        std::vector<uint32_t>& owner = g_litOwner[buf];
        if (store.size() < end * 4) store.resize(end * 4);   // grows at load (new ranges), kept
        if (owner.size() < end) owner.resize(end, 0);
        out = store.data();
        LitRange& lr = g_litRanges[((uint64_t)buf << 48) | ((uint64_t)first << 24) | (uint64_t)count];
        bool same = lr.gen == g_litGen[buf] && lr.stamp && lr.off == g_nArr.off && lr.stride == g_nArr.stride &&
                    litKeyNear(lr.key, key);
        for (size_t i = (size_t)first; same && i < end; ++i) same = owner[i] == lr.stamp;
        if (same) {
            ++g_litReused;
        } else {
            ++g_litRelit;
            Timed timed(g_tLit);
            g_litVerts += end - (size_t)first;
            if (++g_litStamp == 0) ++g_litStamp;   // 0: never lit
            for (size_t i = (size_t)first; i < end; ++i) {
                litVertexK((const float*)((const unsigned char*)np + i * step), K, g.color, out + i * 4);
                owner[i] = g_litStamp;
            }
            lr.gen = g_litGen[buf];
            lr.stamp = g_litStamp;
            lr.off = g_nArr.off;
            lr.stride = g_nArr.stride;
            std::memcpy(lr.key, key, sizeof key);
        }
    } else {
        if (g_lit.colors.size() < end * 4) g_lit.colors.resize(end * 4);
        out = g_lit.colors.data();
        float c[4];
        Timed timed(g_tLit);
        g_litVerts += end - (size_t)first;
        if (!perVertex) litVertex(g.normal, g.color, c);   // one normal for every vertex
        for (size_t i = (size_t)first; i < end; ++i) {
            if (perVertex) litVertex((const float*)((const unsigned char*)np + i * step), g.color, c);
            unsigned char* o = out + i * 4;   // MGL_UBYTE_ARGB: A R G B bytes
            o[0] = toByte(c[3]); o[1] = toByte(c[0]); o[2] = toByte(c[1]); o[3] = toByte(c[2]);
        }
    }
    mglLighting(false);
    // MiniGL's fast vertex fetch (r200_geometry.c FetchArrayVertex) takes packed ARGB colours and no normal array;
    // the generic one reads every component through a call. Lit here, MiniGL needs no normals.
    g_mglx.ColorPointer(4, kMglUbyteArgb, 0, out);
    r.EnableClientState(GL_COLOR_ARRAY);
    if (g_lit.normalArray) r.DisableClientState(GL_NORMAL_ARRAY);
    return true;
}
void litArraysDone() {
    r.DisableClientState(GL_COLOR_ARRAY);
    if (g_lit.normalArray) r.EnableClientState(GL_NORMAL_ARRAY);
    r.Color4f(g.color[0], g.color[1], g.color[2], g.color[3]);   // the colour array leaves the current colour undefined
}

void GLAD_API_PTR w_Lightfv(GLenum light, GLenum pname, const GLfloat* p) {
    GlMiniGL_Sync();
    ++g_litInGen;
    r.Lightfv(light, pname, p);
    if (light < GL_LIGHT0 || light >= GL_LIGHT0 + (GLenum)kLights || !p) return;
    LightShadow& l = g_lit.light[light - GL_LIGHT0];
    switch (pname) {
        case GL_POSITION: {
            float m[16];
            r.GetFloatv(GL_MODELVIEW_MATRIX, m);
            for (int k = 0; k < 4; ++k) l.eye[k] = m[k] * p[0] + m[4 + k] * p[1] + m[8 + k] * p[2] + m[12 + k] * p[3];
            break;
        }
        case GL_AMBIENT: std::memcpy(l.amb, p, sizeof l.amb); break;
        case GL_DIFFUSE: std::memcpy(l.dif, p, sizeof l.dif); break;
        case GL_SPOT_CUTOFF: l.spot = p[0] != 180.0f; break;
        default: break;   // specular: no effect (material specular 0); attenuation: positional lights only
    }
}
void GLAD_API_PTR w_LightModelfv(GLenum pname, const GLfloat* p) {
    GlMiniGL_Sync();
    r.LightModelfv(pname, p);
    if (!p) return;
    if (pname == GL_LIGHT_MODEL_AMBIENT) std::memcpy(g_lit.sceneAmb, p, sizeof g_lit.sceneAmb);
    else if (pname == GL_LIGHT_MODEL_TWO_SIDE) g_lit.twoSide = p[0] != 0.0f;
}
bool g_colorArrayOn = false;   // GL_COLOR_ARRAY as the game set it (lit draws in the shader take none)
bool g_texArrayOn = false;   // GL_TEXTURE_COORD_ARRAY (unit 0; the game uses no other client unit)
bool g_vertArrayOn = false;  // GL_VERTEX_ARRAY

void GLAD_API_PTR w_EnableClientState(GLenum a) {
    GlMiniGL_Sync();
    if (a == GL_NORMAL_ARRAY) g_lit.normalArray = true;
    if (a == GL_TEXTURE_COORD_ARRAY) g_texArrayOn = true;
    if (a == GL_COLOR_ARRAY) g_colorArrayOn = true;
    if (a == GL_VERTEX_ARRAY) g_vertArrayOn = true;
    r.EnableClientState(a);
}
void GLAD_API_PTR w_DisableClientState(GLenum a) {
    GlMiniGL_Sync();
    if (a == GL_NORMAL_ARRAY) g_lit.normalArray = false;
    if (a == GL_TEXTURE_COORD_ARRAY) g_texArrayOn = false;
    if (a == GL_COLOR_ARRAY) g_colorArrayOn = false;
    if (a == GL_VERTEX_ARRAY) g_vertArrayOn = false;
    r.DisableClientState(a);
}

// Evergreen minigl68k (GlMiniGL_SetEvergreenHints): its fast array path (r200_egarrays.c EgArraysDraw) refuses a
// draw with an enabled normal array (or GL lighting, which the bridge does on the CPU there), and under its static
// hint keeps array spans resident in VRAM instead of copying them each draw. A draw whose arrays all live in
// buffer objects is static: the bridge's copies only change in glBufferData / glDeleteBuffers, which make MiniGL
// forget the copies over that storage (egForget: EG_HINT_FORGET_RANGE; an older library forgets every key with
// GL_FASTEST), and the same when storage is freed. Client-memory arrays are rewritten by the game and are never
// static.
bool g_egHints = false;
bool g_egStaticOn = false;
bool g_egForgetRange = false;   // the library forgets one range (EG_HINT_FORGET_RANGE), not only every key

void egForget(const void* p, size_t n) {
    if (!g_egHints || !p || !n) return;
    if (g_egForgetRange) {
        const uint32_t range[2] = {(uint32_t)(uintptr_t)p, (uint32_t)n};   // read by MiniGL during the call
        g_mglx.Hint(kEgHintForgetRange, (GLenum)(uintptr_t)range);
        return;
    }
    g_mglx.Hint(kEgHintStaticArrays, GL_FASTEST);
    g_egStaticOn = false;   // GL_FASTEST also ends the static hint
}

bool egStatic() { return g_egHints && g_vArr.buf && (!g_texArrayOn || g_tArr.buf); }

// Around a draw: the static hint for buffer-object arrays, and no normal array while MiniGL's lighting is off
// (its fast path refuses one; the game uses no texgen, the only other reader of normals). Returns whether the
// normal array was switched off (put back by egDrawDone).
bool egDrawBegin(bool lit) {
    if (!g_egHints) return false;
    const bool st = egStatic();
    if (st != g_egStaticOn) {
        g_mglx.Hint(kEgHintStaticArrays, st ? GL_NICEST : GL_DONT_CARE);
        g_egStaticOn = st;
    }
    if (!lit && g_lit.normalArray && !capEnabled(GL_LIGHTING)) {
        r.DisableClientState(GL_NORMAL_ARRAY);
        return true;
    }
    return false;
}
void egDrawDone(bool normalsOff) {
    if (normalsOff) r.EnableClientState(GL_NORMAL_ARRAY);
}

void drawArraysSplit(GLenum mode, GLint first, GLsizei count);   // below

bool imBatchable(GLenum mode, bool lit) {
    if (!g_egHints || (!lit && capEnabled(GL_LIGHTING))) return false;   // MiniGL's lighting needs its own path
    return mode == GL_TRIANGLES || mode == GL_TRIANGLE_STRIP || mode == GL_TRIANGLE_FAN || mode == GL_QUADS;
}

// The collected block as one draw: the arrays point at it (client memory: never under the static hint), then the
// game's pointers and client states are put back.
void imBatchDraw(GLenum mode) {
    if (g_imBuf.empty()) return;
    if (g_egStaticOn) {
        g_mglx.Hint(kEgHintStaticArrays, GL_DONT_CARE);
        g_egStaticOn = false;
    }
    const unsigned char* base = (const unsigned char*)g_imBuf.data();
    r.VertexPointer(3, GL_FLOAT, sizeof(IVtx), base);
    g_mglx.ColorPointer(4, kMglUbyteArgb, sizeof(IVtx), base + 12);
    r.TexCoordPointer(2, GL_FLOAT, sizeof(IVtx), base + 16);
    if (!g_vertArrayOn) r.EnableClientState(GL_VERTEX_ARRAY);
    r.EnableClientState(GL_COLOR_ARRAY);
    if (!g_texArrayOn) r.EnableClientState(GL_TEXTURE_COORD_ARRAY);
    if (g_lit.normalArray) r.DisableClientState(GL_NORMAL_ARRAY);
    drawArraysSplit(mode, 0, (GLsizei)g_imBuf.size());
    r.DisableClientState(GL_COLOR_ARRAY);
    if (!g_vertArrayOn) r.DisableClientState(GL_VERTEX_ARRAY);
    if (!g_texArrayOn) r.DisableClientState(GL_TEXTURE_COORD_ARRAY);
    if (g_lit.normalArray) r.EnableClientState(GL_NORMAL_ARRAY);
    applyVertex();
    applyTexCoord();
    r.Color4f(g.color[0], g.color[1], g.color[2], g.color[3]);   // the colour array leaves the current colour undefined
}

// ------------------------------------------------------------------------------------------ DrawArrays split
void drawFanChunks(GLint first, GLsizei count) {
    // A fan cannot be a contiguous range once it restarts (the first vertex repeats): feed it through
    // glArrayElement, which MiniGL has for the vertex arrays already set.
    GLenum mode = GL_TRIANGLE_FAN;
    r.Begin(mode);
    g_mglx.ArrayElement(first);
    unsigned n = 1;
    for (GLsizei i = 1; i < count; ++i) {
        if (n >= (unsigned)kMglMaxVertices) {
            r.End();
            r.Begin(mode);
            g_mglx.ArrayElement(first);
            g_mglx.ArrayElement(first + i - 1);
            n = 2;
        }
        g_mglx.ArrayElement(first + i);
        ++n;
    }
    r.End();
}

void drawArraysSplit(GLenum mode, GLint first, GLsizei count);

unsigned long g_drawCalls = 0, g_drawVerts = 0;   // glDrawArrays that reach MiniGL (GlMiniGL_DrawStats)

void GLAD_API_PTR w_DrawArrays(GLenum mode, GLint first, GLsizei count) {
    GlMiniGL_Sync();
    Timed timed(g_tDraw);
    if (cullDraw(mode, first, count)) return;
    ++g_drawCalls;
    g_drawVerts += count > 0 ? (unsigned long)count : 0;
    if (gpuLitDraw(mode, first, count)) return;
    cpuLitDraw(mode, first, count);
}

void cpuLitDraw(GLenum mode, GLint first, GLsizei count) {
    const bool lit = litArrays(first, count);
    if (!lit) unlitDrawLighting();
    const bool normalsOff = egDrawBegin(lit);
    drawArraysSplit(mode, first, count);
    egDrawDone(normalsOff);
    if (lit) litArraysDone();
}

void drawArraysSplit(GLenum mode, GLint first, GLsizei count) {
    if (count <= kMglMaxVertices || first < 0 || g_im.in) {
        r.DrawArrays(mode, first, count);
        return;
    }
    switch (mode) {
        case GL_TRIANGLES: case GL_LINES: case GL_QUADS: case GL_POINTS: {
            const GLsizei chunk = mode == GL_TRIANGLES ? kMglMaxVertices - 1 : kMglMaxVertices;
            const GLsizei unit = mode == GL_TRIANGLES ? 3 : mode == GL_POINTS ? 1 : mode == GL_LINES ? 2 : 4;
            for (GLsizei s = 0; s < count; s += chunk) {
                const GLsizei n = count - s < chunk ? count - s : chunk;
                if (n < unit) break;   // an incomplete tail primitive is dropped, as GL does
                r.DrawArrays(mode, first + s, n);
            }
            return;
        }
        case GL_TRIANGLE_STRIP: case GL_LINE_STRIP: {
            const GLsizei overlap = mode == GL_TRIANGLE_STRIP ? 2 : 1;   // the step stays even for strips
            const GLsizei need = mode == GL_TRIANGLE_STRIP ? 3 : 2;
            for (GLsizei s = 0;;) {
                const GLsizei n = count - s < kMglMaxVertices ? count - s : kMglMaxVertices;
                if (n < need) break;
                r.DrawArrays(mode, first + s, n);
                if (s + n >= count) break;
                s += kMglMaxVertices - overlap;
            }
            return;
        }
        case GL_TRIANGLE_FAN:
            drawFanChunks(first, count);
            return;
        default:   // POLYGON, QUAD_STRIP, LINE_LOOP: not used by the game; MiniGL refuses them
            r.DrawArrays(mode, first, count);
            return;
    }
}

// ------------------------------------------------------------------------------------------ textures
std::vector<unsigned char> g_scratch;   // DXT output / 16-bit conversions; grows at load only, after validation

void ensureScratch(size_t bytes) {
    if (g_scratch.size() < bytes) g_scratch.resize(bytes);
}

// Live names (MiniGL: MAX_TEXTURES 2048, so at most 2047 names; glGenTextures leaves slots untouched when they run
// out). A glBindTexture of an ungenerated name creates it in MiniGL, so it counts as live too.
uint8_t g_live[kMaxTex];
unsigned g_liveCount = 0, g_liveHigh = 0, g_genFailures = 0;

void markLive(GLuint name) {
    if (name == 0 || name >= (GLuint)kMaxTex || g_live[name]) return;
    g_live[name] = 1;
    if (++g_liveCount > g_liveHigh) g_liveHigh = g_liveCount;
}
void markDead(GLuint name) {
    if (name == 0 || name >= (GLuint)kMaxTex || !g_live[name]) return;
    g_live[name] = 0;
    --g_liveCount;
}

uint32_t rd16(const unsigned char* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8); }   // DXT data is LE

struct Texel { unsigned char r, g, b, a; };

Texel expand565(uint32_t c) {
    const unsigned r5 = (c >> 11) & 31, g6 = (c >> 5) & 63, b5 = c & 31;
    return Texel{(unsigned char)((r5 << 3) | (r5 >> 2)), (unsigned char)((g6 << 2) | (g6 >> 4)),
                 (unsigned char)((b5 << 3) | (b5 >> 2)), 255};
}

// The 8-byte colour block: 16 texels. DXT3/5 always use the four-colour mode; DXT1 uses three colours and a
// transparent/black fourth when c0 <= c1.
void decodeColor(const unsigned char* b, bool alwaysFour, bool alphaForTransparent, Texel out[16]) {
    const uint32_t c0 = rd16(b), c1 = rd16(b + 2);
    Texel pal[4];
    pal[0] = expand565(c0);
    pal[1] = expand565(c1);
    if (c0 > c1 || alwaysFour) {
        pal[2] = Texel{(unsigned char)((2 * pal[0].r + pal[1].r) / 3), (unsigned char)((2 * pal[0].g + pal[1].g) / 3),
                       (unsigned char)((2 * pal[0].b + pal[1].b) / 3), 255};
        pal[3] = Texel{(unsigned char)((pal[0].r + 2 * pal[1].r) / 3), (unsigned char)((pal[0].g + 2 * pal[1].g) / 3),
                       (unsigned char)((pal[0].b + 2 * pal[1].b) / 3), 255};
    } else {
        pal[2] = Texel{(unsigned char)((pal[0].r + pal[1].r) / 2), (unsigned char)((pal[0].g + pal[1].g) / 2),
                       (unsigned char)((pal[0].b + pal[1].b) / 2), 255};
        pal[3] = Texel{0, 0, 0, (unsigned char)(alphaForTransparent ? 0 : 255)};
    }
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x) out[y * 4 + x] = pal[(b[4 + y] >> (2 * x)) & 3];
}

void decodeAlpha3(const unsigned char* b, Texel px[16]) {
    for (int y = 0; y < 4; ++y) {
        const uint32_t row = rd16(b + 2 * y);
        for (int x = 0; x < 4; ++x) px[y * 4 + x].a = (unsigned char)(((row >> (4 * x)) & 15) * 17);
    }
}

void decodeAlpha5(const unsigned char* b, Texel px[16]) {
    unsigned a[8];
    a[0] = b[0];
    a[1] = b[1];
    if (a[0] > a[1]) {
        for (unsigned i = 2; i < 8; ++i) a[i] = ((8 - i) * a[0] + (i - 1) * a[1]) / 7;
    } else {
        for (unsigned i = 2; i < 6; ++i) a[i] = ((6 - i) * a[0] + (i - 1) * a[1]) / 5;
        a[6] = 0;
        a[7] = 255;
    }
    uint64_t bits = 0;
    for (int i = 5; i >= 0; --i) bits = (bits << 8) | b[2 + i];
    for (int k = 0; k < 16; ++k) px[k].a = (unsigned char)a[(bits >> (3 * k)) & 7];
}

void put16(unsigned char* out, uint32_t v) {   // big-endian halfword, whatever the host
    out[0] = (unsigned char)(v >> 8);
    out[1] = (unsigned char)v;
}

}  // namespace

size_t GlMiniGL_DxtBytes(unsigned int format, int width, int height) {
    if (format < 0x83F0 || format > 0x83F3 || width <= 0 || height <= 0) return 0;
    const uint64_t blocks = (uint64_t)((width + 3) / 4) * (uint64_t)((height + 3) / 4);
    const uint64_t bytes = blocks * (format <= 0x83F1 ? 8u : 16u);
    return bytes > 0x7FFFFFFFull ? 0 : (size_t)bytes;
}

bool GlMiniGL_DecodeDxt(unsigned int format, int width, int height, const unsigned char* data, int size,
                        unsigned char* out) {
    const size_t need = GlMiniGL_DxtBytes(format, width, height);
    if (!need || !data || !out || size < 0 || (size_t)size < need) return false;
    const int bw = (width + 3) / 4, bh = (height + 3) / 4;
    const int blockBytes = format <= 0x83F1 ? 8 : 16;
    const bool rgb565 = format == 0x83F0;
    for (int by = 0; by < bh; ++by)
        for (int bx = 0; bx < bw; ++bx) {
            const unsigned char* blk = data + ((size_t)by * bw + bx) * blockBytes;
            Texel px[16];
            if (blockBytes == 8) {
                decodeColor(blk, false, !rgb565, px);
            } else {
                decodeColor(blk + 8, true, false, px);
                if (format == 0x83F2) decodeAlpha3(blk, px);
                else decodeAlpha5(blk, px);
            }
            for (int y = 0; y < 4 && by * 4 + y < height; ++y)
                for (int x = 0; x < 4 && bx * 4 + x < width; ++x) {
                    const Texel& t = px[y * 4 + x];
                    // MiniGL's 4444 is A:R:G:B (r200_texture.c ConvertPixel), unlike GL's R:G:B:A
                    const uint32_t v = rgb565 ? (uint32_t)(((t.r >> 3) << 11) | ((t.g >> 2) << 5) | (t.b >> 3))
                                              : (uint32_t)(((t.a >> 4) << 12) | ((t.r >> 4) << 8) | ((t.g >> 4) << 4) | (t.b >> 4));
                    put16(out + ((size_t)(by * 4 + y) * width + (bx * 4 + x)) * 2, v);
                }
        }
    return true;
}

void GlMiniGL_Convert5551ToArgb4444(const unsigned short* in, unsigned short* out, unsigned long count) {
    for (unsigned long i = 0; i < count; ++i) {
        const unsigned v = in[i];
        const unsigned r5 = (v >> 11) & 31, g5 = (v >> 6) & 31, b5 = (v >> 1) & 31, a1 = v & 1;
        out[i] = (unsigned short)(((a1 ? 15u : 0u) << 12) | (((r5 * 15 + 15) / 31) << 8) | (((g5 * 15 + 15) / 31) << 4) |
                                  ((b5 * 15 + 15) / 31));
    }
}

void GlMiniGL_ConvertRgba4444ToArgb4444(const unsigned short* in, unsigned short* out, unsigned long count) {
    for (unsigned long i = 0; i < count; ++i) {
        const unsigned v = in[i];   // R G B A nibbles -> A R G B
        out[i] = (unsigned short)(((v & 15u) << 12) | (v >> 4));
    }
}

namespace {

bool validSize(GLsizei w, GLsizei h) { return w >= 1 && h >= 1 && w <= kMglMaxTextureSize && h <= kMglMaxTextureSize; }

GLint g_unpackAlign = 4;   // GL_UNPACK_ALIGNMENT as the game set it (shadowed: the bridge changes and restores it)

void GLAD_API_PTR w_PixelStorei(GLenum pname, GLint param) {
    GlMiniGL_Sync();
    if (pname == GL_UNPACK_ALIGNMENT) g_unpackAlign = param;
    r.PixelStorei(pname, param);
}

// Maps the GL 16-bit packed types to what MiniGL reads (R5G6B5, A4R4G4B4; 5551 and RGBA4444 are converted into the
// scratch buffer, rows tightly packed: `repacked` is then set and the upload must run with alignment 1). The source
// rows follow the game's GL_UNPACK_ALIGNMENT. False: the upload is invalid (format/type pair, size) and is dropped,
// before anything is grown.
bool prepareUpload(GLsizei w, GLsizei h, GLenum format, GLenum* type, const void** pixels, bool* repacked) {
    *repacked = false;
    switch (*type) {
        case GL_UNSIGNED_SHORT_5_6_5:
            if (format != GL_RGB) return false;
            *type = kMglUnsignedShort565;
            return true;
        case GL_UNSIGNED_SHORT_4_4_4_4: case GL_UNSIGNED_SHORT_5_5_5_1: {
            if (format != GL_RGBA || !validSize(w, h)) return false;
            if (*pixels) {
                const size_t n = (size_t)w * (size_t)h;   // <= 2048 * 2048
                const size_t align = g_unpackAlign >= 1 && g_unpackAlign <= 8 ? (size_t)g_unpackAlign : 4;
                const size_t stride = (((size_t)w * 2 + align - 1) / align) * align;   // source row, bytes (even)
                ensureScratch(n * 2);
                for (GLsizei y = 0; y < h; ++y) {
                    const unsigned short* row = (const unsigned short*)((const unsigned char*)*pixels + (size_t)y * stride);
                    unsigned short* dst = (unsigned short*)g_scratch.data() + (size_t)y * (size_t)w;
                    if (*type == GL_UNSIGNED_SHORT_5_5_5_1) GlMiniGL_Convert5551ToArgb4444(row, dst, (unsigned long)w);
                    else GlMiniGL_ConvertRgba4444ToArgb4444(row, dst, (unsigned long)w);
                }
                *pixels = g_scratch.data();
                *repacked = true;
            }
            *type = kMglUnsignedShortArgb4444;
            return true;
        }
        default:
            return true;
    }
}

void noteSize(GLint level, GLsizei w, GLsizei h) {
    if (level != 0) return;
    if (TexInfo* t = texOf(g.bound[g.unit])) {
        t->w = (uint16_t)w;
        t->h = (uint16_t)h;
    }
}

// Texture size cap. MiniGL keeps every texture twice, a 32-bit copy with a full mip chain in fast RAM and a P96
// bitmap that spills into fast RAM when the card's window is full: a 2048x2048 texture costs 22 MB in each. On the
// A4000 the game's 31 textures took 109 MB per copy and fast RAM ran out (features/texture-cap/plan.md). A texture
// whose level 0 is larger than the cap is halved (2x2 box) until it fits; the game keeps seeing its own size and
// its UVs are normalised, so only the resolution changes. CTW_TEXMAX sets the cap (0: off).
int g_texMax = 1024;

int shiftFor(GLsizei w, GLsizei h) {
    int s = 0;
    if (g_texMax <= 0) return 0;
    while (((w >> s) > g_texMax || (h >> s) > g_texMax) && (w >> s) > 1 && (h >> s) > 1) ++s;
    return s;
}

// Bytes per pixel of an upload after prepareUpload, and whether it is a packed 16-bit pixel (0: not supported).
int pixelBytes(GLenum format, GLenum type, bool* p565, bool* p4444) {
    *p565 = type == kMglUnsignedShort565;
    *p4444 = type == kMglUnsignedShortArgb4444;
    if (*p565 || *p4444) return 2;
    if (type != GL_UNSIGNED_BYTE) return 0;
    switch (format) {
        case GL_RGBA: return 4;
        case GL_RGB: return 3;
        case GL_LUMINANCE_ALPHA: return 2;
        case GL_LUMINANCE: case GL_ALPHA: return 1;
        default: return 0;
    }
}

unsigned avg4(unsigned a, unsigned b, unsigned c, unsigned d, unsigned shift, unsigned mask) {
    return ((((a >> shift) & mask) + ((b >> shift) & mask) + ((c >> shift) & mask) + ((d >> shift) & mask) + 2) / 4)
           << shift;
}

// Halves w x h pixels (rows `stride` bytes apart) into dst, tightly packed: (w/2) x (h/2), at least 1 x 1.
void halve(const unsigned char* src, size_t stride, int w, int h, int bpp, bool p565, bool p4444, unsigned char* dst) {
    const int nw = w > 1 ? w / 2 : 1, nh = h > 1 ? h / 2 : 1;
    for (int y = 0; y < nh; ++y) {
        const unsigned char* r0 = src + (size_t)(y * 2) * stride;
        const unsigned char* r1 = h > 1 ? r0 + stride : r0;
        for (int x = 0; x < nw; ++x) {
            const int x0 = x * 2, x1 = w > 1 ? x0 + 1 : x0;
            unsigned char* o = dst + ((size_t)y * nw + x) * bpp;
            if (p565 || p4444) {
                const unsigned a = ((const unsigned short*)r0)[x0], b = ((const unsigned short*)r0)[x1];
                const unsigned c = ((const unsigned short*)r1)[x0], d = ((const unsigned short*)r1)[x1];
                unsigned v;
                if (p565) v = avg4(a, b, c, d, 11, 31) | avg4(a, b, c, d, 5, 63) | avg4(a, b, c, d, 0, 31);
                else v = avg4(a, b, c, d, 12, 15) | avg4(a, b, c, d, 8, 15) | avg4(a, b, c, d, 4, 15) | avg4(a, b, c, d, 0, 15);
                *(unsigned short*)o = (unsigned short)v;
            } else {
                for (int k = 0; k < bpp; ++k)
                    o[k] = (unsigned char)((r0[x0 * bpp + k] + r0[x1 * bpp + k] + r1[x0 * bpp + k] + r1[x1 * bpp + k] + 2) / 4);
            }
        }
    }
}

std::vector<unsigned char> g_down[2];   // halving passes; grow at load only

// `shift` halvings of the upload; returns the pixels to send (tightly packed when it halved: *tight is set) and
// updates w and h. Null pixels stay null (an allocation-only upload); an unsupported format is sent as it is.
const void* shrink(const void* px, GLsizei* w, GLsizei* h, int shift, GLenum format, GLenum type, bool* tight) {
    bool p565, p4444;
    const int bpp = pixelBytes(format, type, &p565, &p4444);
    if (!shift || !bpp) return px;
    const size_t align = *tight ? 1 : (g_unpackAlign >= 1 && g_unpackAlign <= 8 ? (size_t)g_unpackAlign : 4);
    size_t stride = ((size_t)*w * bpp + align - 1) / align * align;
    const unsigned char* src = (const unsigned char*)px;
    for (int i = 0; i < shift; ++i) {
        const int nw = *w > 1 ? *w / 2 : 1, nh = *h > 1 ? *h / 2 : 1;
        if (src) {
            std::vector<unsigned char>& out = g_down[i & 1];
            if (out.size() < (size_t)nw * nh * bpp) out.resize((size_t)nw * nh * bpp);
            halve(src, stride, *w, *h, bpp, p565, p4444, out.data());
            src = out.data();
        }
        *w = nw;
        *h = nh;
        stride = (size_t)nw * bpp;
    }
    *tight = true;
    return src;
}

// Sends one level to MiniGL with the bound texture's cap applied. Level 0 decides the halving and is halved; the
// game's level L >= shift already has the size of MiniGL's level L - shift; levels in between are dropped (level 0's
// halving and MiniGL's own mips cover them).
void uploadLevel(GLenum target, GLint level, GLint ifmt, GLsizei w, GLsizei h, GLint border, GLenum format, GLenum type,
                 const void* pixels, bool tight) {
    TexInfo* t = texOf(g.bound[g.unit]);
    if (t && level == 0) t->shift = (uint8_t)shiftFor(w, h);
    const int shift = t ? t->shift : 0;
    if (level > 0 && level < shift) return;
    const void* px = level == 0 ? shrink(pixels, &w, &h, shift, format, type, &tight) : pixels;
    if (tight) r.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
    r.TexImage2D(target, level == 0 ? 0 : level - shift, ifmt, w, h, border, format, type, px);
    if (tight) r.PixelStorei(GL_UNPACK_ALIGNMENT, g_unpackAlign);
}

void GLAD_API_PTR w_TexImage2D(GLenum target, GLint level, GLint ifmt, GLsizei w, GLsizei h, GLint border,
                               GLenum format, GLenum type, const void* pixels) {
    Timed timed(g_tTex);
    bool repacked;
    if (!prepareUpload(w, h, format, &type, &pixels, &repacked)) return;
    uploadLevel(target, level, ifmt, w, h, border, format, type, pixels, repacked);
    if (validSize(w, h) && border == 0) noteSize(level, w, h);   // only what MiniGL accepted; the game's size
}
void GLAD_API_PTR w_TexSubImage2D(GLenum target, GLint level, GLint x, GLint y, GLsizei w, GLsizei h, GLenum format,
                                  GLenum type, const void* pixels) {
    bool repacked;
    if (!prepareUpload(w, h, format, &type, &pixels, &repacked)) return;
    const TexInfo* t = texOf(g.bound[g.unit]);
    const int shift = t ? t->shift : 0;
    if (level > 0 && level < shift) return;   // as uploadLevel: only level 0 is halved
    const void* px = level == 0 ? shrink(pixels, &w, &h, shift, format, type, &repacked) : pixels;
    if (level == 0) x >>= shift, y >>= shift;
    if (repacked) r.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
    r.TexSubImage2D(target, level == 0 ? 0 : level - shift, x, y, w, h, format, type, px);
    if (repacked) r.PixelStorei(GL_UNPACK_ALIGNMENT, g_unpackAlign);
}
void GLAD_API_PTR w_CompressedTexImage2D(GLenum target, GLint level, GLenum format, GLsizei w, GLsizei h, GLint border,
                                         GLsizei size, const void* data) {
    Timed timed(g_tTex);
    // validate before anything grows: format, size, the data MiniGL cannot take
    if (!data || border != 0 || !validSize(w, h)) return;
    const size_t need = GlMiniGL_DxtBytes(format, w, h);
    if (!need || size < 0 || (size_t)size < need) return;
    ensureScratch((size_t)w * (size_t)h * 2);
    if (!GlMiniGL_DecodeDxt(format, w, h, (const unsigned char*)data, size, g_scratch.data())) return;
    const bool rgb = format == 0x83F0;
    // the decoded halfword rows are tightly packed; the game's alignment returns after
    uploadLevel(target, level, rgb ? GL_RGB : GL_RGBA, w, h, border, rgb ? GL_RGB : GL_RGBA,
                rgb ? kMglUnsignedShort565 : kMglUnsignedShortArgb4444, g_scratch.data(), true);
    noteSize(level, w, h);
}

void GLAD_API_PTR w_GenTextures(GLsizei n, GLuint* names) {
    GlMiniGL_Sync();
    if (n <= 0 || !names) {
        r.GenTextures(n, names);
        return;
    }
    for (GLsizei i = 0; i < n; ++i) names[i] = 0;   // MiniGL leaves slots untouched when its names run out
    r.GenTextures(n, names);
    for (GLsizei i = 0; i < n; ++i) {
        if (!names[i]) {
            ++g_genFailures;
            continue;
        }
        texReset(names[i]);
        markLive(names[i]);
    }
}
void GLAD_API_PTR w_DeleteTextures(GLsizei n, const GLuint* names) {
    GlMiniGL_Sync();
    for (GLsizei i = 0; i < n; ++i) {
        texReset(names[i]);
        markDead(names[i]);
        for (GLuint& b : g.bound)
            if (b == names[i]) b = 0;
        if (g_have.bound == names[i]) g_have.bound = 0;   // (MiniGL unbinds a deleted texture itself)
    }
    r.DeleteTextures(n, names);
}
void GLAD_API_PTR w_BindTexture(GLenum target, GLuint name) {
    g.bound[g.unit] = name;
    markLive(name);
    if (g_merge && g.unit == 0 && target == GL_TEXTURE_2D) return;   // deferred (applyDeferred)
    r.BindTexture(target, name);
}
void GLAD_API_PTR w_ActiveTexture(GLenum unit) {
    GlMiniGL_Sync();
    const GLenum u = unit - kGlTexture0;
    if (u < (GLenum)kUnits) {
        g.unit = (int)u;
        if ((int)u >= g_units) g_units = (int)u + 1;
    }
    g_mglx.ActiveTextureARB(unit);
}
void GLAD_API_PTR w_TexParameteri(GLenum target, GLenum pname, GLint param) {
    GlMiniGL_Sync();
    if (TexInfo* t = texOf(g.bound[g.unit])) {
        switch (pname) {
            case GL_TEXTURE_MIN_FILTER: t->minF = (uint16_t)param; break;
            case GL_TEXTURE_MAG_FILTER: t->magF = (uint16_t)param; break;
            case GL_TEXTURE_WRAP_S: t->wrapS = (uint16_t)param; break;
            case GL_TEXTURE_WRAP_T: t->wrapT = (uint16_t)param; break;
            default: break;
        }
    }
    if (pname == GL_TEXTURE_MAX_LEVEL) return;   // MiniGL has no such parameter and keeps what it uploads
    if ((pname == GL_TEXTURE_WRAP_S || pname == GL_TEXTURE_WRAP_T) && param == GL_CLAMP_TO_EDGE) param = GL_CLAMP;
    r.TexParameteri(target, pname, param);
}
void GLAD_API_PTR w_TexEnvi(GLenum target, GLenum pname, GLint param) {
    if (target == GL_TEXTURE_ENV && pname == GL_TEXTURE_ENV_MODE) {
        g.texEnv[g.unit] = (GLenum)param;
        g.known |= kTexEnv0 << g.unit;
        if (g_merge && g.unit == 0) return;   // deferred (applyDeferred)
    }
    r.TexEnvi(target, pname, param);
}
void GLAD_API_PTR w_GetTexLevelParameteriv(GLenum, GLint level, GLenum pname, GLint* out) {
    GlMiniGL_Sync();   // (the texture bound in MiniGL: the deferred binding first)
    const TexInfo* t = texOf(g.bound[g.unit]);
    switch (pname) {
        case GL_TEXTURE_WIDTH: *out = t && level == 0 ? t->w : 0; break;
        case GL_TEXTURE_HEIGHT: *out = t && level == 0 ? t->h : 0; break;
        case GL_TEXTURE_INTERNAL_FORMAT: *out = GL_RGBA; break;
        default: *out = 0; break;
    }
}
void GLAD_API_PTR w_GetTexParameteriv(GLenum, GLenum pname, GLint* out) {
    GlMiniGL_Sync();   // (the texture bound in MiniGL: the deferred binding first)
    const TexInfo* t = texOf(g.bound[g.unit]);
    switch (pname) {
        case GL_TEXTURE_MIN_FILTER: *out = t ? t->minF : GL_NEAREST_MIPMAP_LINEAR; break;
        case GL_TEXTURE_MAG_FILTER: *out = t ? t->magF : GL_LINEAR; break;
        case GL_TEXTURE_WRAP_S: *out = t ? t->wrapS : GL_REPEAT; break;
        case GL_TEXTURE_WRAP_T: *out = t ? t->wrapT : GL_REPEAT; break;
        default: *out = 0; break;
    }
}
// Reading a texture back is the export tool's; MiniGL has no read-back. Zeros, sized from the upload.
void GLAD_API_PTR w_GetTexImage(GLenum, GLint level, GLenum format, GLenum type, void* out) {
    GlMiniGL_Sync();   // (the texture bound in MiniGL: the deferred binding first)
    const TexInfo* t = texOf(g.bound[g.unit]);
    if (!t || !out || level != 0 || type != GL_UNSIGNED_BYTE) return;
    const size_t comps = format == GL_RGBA ? 4 : format == GL_RGB ? 3 : format == GL_LUMINANCE_ALPHA ? 2 : 1;
    std::memset(out, 0, (size_t)t->w * t->h * comps);
}

// ------------------------------------------------------------------------------------------ state shadows
void GLAD_API_PTR w_BlendFunc(GLenum s, GLenum d) {
    g.blendSrc = s; g.blendDst = d; g.known |= kBlend;
    if (g_merge && !g.maskOff) return;   // deferred (applyDeferred)
    if (!g.maskOff) r.BlendFunc(s, d);
}
void GLAD_API_PTR w_AlphaFunc(GLenum f, GLfloat ref) {
    GlMiniGL_Sync();
    g.alphaFunc = f; g.alphaRef = ref; g.known |= kAlpha;
    r.AlphaFunc(f, ref);
}
void GLAD_API_PTR w_DepthFunc(GLenum f) {
    GlMiniGL_Sync();
    g.depthFunc = f; g.known |= kDepthFunc;
    r.DepthFunc(f);
}
// MiniGL's unit 0 must be active for the texture items: every unit switch (setUnit, glActiveTexture) syncs first,
// and the deferred texture items only change while unit 0 is the game's.
bool deferredClean() {
    const Applied& h = g_have;
    return h.tex2d == g_want.tex2d && h.cull == g_want.cull && h.alpha == g_want.alpha && h.depth == g_want.depth &&
           (g.maskOff || (h.blend == g.blendOn && h.src == g.blendSrc && h.dst == g.blendDst)) &&
           h.bound == g.bound[0] && h.env == g.texEnv[0] && h.depthMask == g.depthMask;
}
void applyDeferred() {
    if (!g_merge) return;
    Applied& h = g_have;
    auto cap = [](bool& have, bool want, GLenum c) {
        if (have == want) return;
        have = want;
        if (want) r.Enable(c); else r.Disable(c);
    };
    const int unit = g.unit;
    if (unit != 0 && (h.tex2d != g_want.tex2d || h.bound != g.bound[0] || h.env != g.texEnv[0]))
        g_mglx.ActiveTextureARB(kGlTexture0);   // (not expected: the switches sync first)
    cap(h.tex2d, g_want.tex2d, GL_TEXTURE_2D);
    if (h.bound != g.bound[0]) { h.bound = g.bound[0]; r.BindTexture(GL_TEXTURE_2D, h.bound); }
    if (h.env != g.texEnv[0]) { h.env = g.texEnv[0]; r.TexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, (GLint)h.env); }
    if (unit != 0) g_mglx.ActiveTextureARB(kGlTexture0 + (GLenum)unit);
    cap(h.cull, g_want.cull, GL_CULL_FACE);
    cap(h.alpha, g_want.alpha, GL_ALPHA_TEST);
    cap(h.depth, g_want.depth, GL_DEPTH_TEST);
    if (!g.maskOff) {
        cap(h.blend, g.blendOn, GL_BLEND);
        if (h.src != g.blendSrc || h.dst != g.blendDst) {
            h.src = g.blendSrc; h.dst = g.blendDst;
            r.BlendFunc(h.src, h.dst);
        }
    }
    if (h.depthMask != g.depthMask) { h.depthMask = g.depthMask; r.DepthMask(h.depthMask); }
}
void GLAD_API_PTR w_DepthMask(GLboolean m) {
    g.depthMask = m; g.known |= kDepthMask;
    if (g_merge) return;   // deferred (applyDeferred)
    r.DepthMask(m);
}
void GLAD_API_PTR w_Viewport(GLint x, GLint y, GLsizei w, GLsizei h) {
    GlMiniGL_Sync();
    g.viewport[0] = x; g.viewport[1] = y; g.viewport[2] = w; g.viewport[3] = h; g.known |= kViewport;
    r.Viewport(x, y, w, h);
}
void GLAD_API_PTR w_Scissor(GLint x, GLint y, GLsizei w, GLsizei h) {
    GlMiniGL_Sync();
    g.scissor[0] = x; g.scissor[1] = y; g.scissor[2] = w; g.scissor[3] = h; g.known |= kScissor;
    r.Scissor(x, y, w, h);
}
void GLAD_API_PTR w_CullFace(GLenum m) {
    GlMiniGL_Sync();
    g.cullMode = m; g.known |= kCull;
    r.CullFace(m);
}
void GLAD_API_PTR w_PolygonMode(GLenum face, GLenum mode) {
    GlMiniGL_Sync();
    g.polygonMode = mode; g.known |= kPolygon;
    r.PolygonMode(face, mode);
}
void GLAD_API_PTR w_ColorMaterial(GLenum face, GLenum mode) {
    GlMiniGL_Sync();
    g.cmFace = face; g.cmMode = mode; g.known |= kColorMat;
    ++g_litInGen;
    r.ColorMaterial(face, mode);
}
void GLAD_API_PTR w_ClearColor(GLfloat a, GLfloat b, GLfloat c, GLfloat d) {
    GlMiniGL_Sync();
    g.clearColor[0] = a; g.clearColor[1] = b; g.clearColor[2] = c; g.clearColor[3] = d; g.known |= kClear;
    r.ClearColor(a, b, c, d);
}
void GLAD_API_PTR w_MatrixMode(GLenum m) {
    GlMiniGL_Sync();
    g.matrixMode = m;
    r.MatrixMode(m);
}
// MiniGL has no stencil buffer: its glClear refuses the bit (GL_INVALID_OPERATION, nothing cleared).
void GLAD_API_PTR w_Clear(GLbitfield mask) {
    GlMiniGL_Sync();
    mask &= ~(GLbitfield)GL_STENCIL_BUFFER_BIT;
    if (mask) r.Clear(mask);
}
// MiniGL always writes all four channels and refuses any other mask. All FALSE is emulated with blending that keeps
// the framebuffer (src * 0 + dst * 1) so depth is still written; the game's blend state stays in the shadow and is
// put back at the unmask. A partial mask cannot be honoured: it counts as an unmask and is dropped.
void GLAD_API_PTR w_ColorMask(GLboolean cr, GLboolean cg, GLboolean cb, GLboolean ca) {
    GlMiniGL_Sync();
    if (!cr && !cg && !cb && !ca) {
        if (!g.maskOff) {
            g.maskOff = true;
            r.Enable(GL_BLEND);
            r.BlendFunc(GL_ZERO, GL_ONE);
            g_have.blend = true; g_have.src = GL_ZERO; g_have.dst = GL_ONE;
        }
        return;
    }
    if (g.maskOff) {
        g.maskOff = false;
        if (g.blendOn) r.Enable(GL_BLEND);
        else r.Disable(GL_BLEND);
        r.BlendFunc(g.blendSrc, g.blendDst);
        g_have.blend = g.blendOn; g_have.src = g.blendSrc; g_have.dst = g.blendDst;
    }
    if (cr && cg && cb && ca) r.ColorMask(cr, cg, cb, ca);
}
void GLAD_API_PTR w_LightModeli(GLenum pname, GLint param) {
    GlMiniGL_Sync();
    if (pname == GL_LIGHT_MODEL_TWO_SIDE) g_lit.twoSide = param != 0;
    g_mglx.LightModelf(pname, (GLfloat)param);
}

// glGet*: the queries MiniGL cannot answer come from the shadow.
void GLAD_API_PTR w_GetIntegerv(GLenum pname, GLint* out) {
    GlMiniGL_Sync();
    switch (pname) {
        case GL_VIEWPORT:
            if (!(g.known & kViewport)) {
                GLfloat f[4];   // the backend refuses GL_VIEWPORT in glGetIntegerv (INVALID_ENUM) but answers glGetFloatv
                r.GetFloatv(GL_VIEWPORT, f);
                for (int i = 0; i < 4; ++i) g.viewport[i] = (GLint)f[i];
                g.known |= kViewport;
            }
            std::memcpy(out, g.viewport, sizeof g.viewport);
            return;
        case GL_MATRIX_MODE: *out = (GLint)g.matrixMode; return;
        case GL_TEXTURE_BINDING_2D: *out = (GLint)g.bound[g.unit]; return;
        case GL_ACTIVE_TEXTURE: *out = (GLint)kGlTexture0 + g.unit; return;
        case GL_ARRAY_BUFFER_BINDING: *out = (GLint)g_arrayBuffer; return;
        case GL_CURRENT_PROGRAM: case GL_DRAW_FRAMEBUFFER_BINDING: case GL_READ_FRAMEBUFFER_BINDING: *out = 0; return;
        default: r.GetIntegerv(pname, out); return;
    }
}

// MiniGL keeps the current colour as packed 8-bit: the game reads back what it set (font.cpp scales by it).
void GLAD_API_PTR w_GetFloatv(GLenum pname, GLfloat* out) {
    if (pname == GL_CURRENT_COLOR) std::memcpy(out, g.color, sizeof g.color);
    else r.GetFloatv(pname, out);
}

// ------------------------------------------------------------------------------------------ attribute stack
// Per texture unit: GL_TEXTURE_2D, GL_TEXTURE_GEN_S, GL_TEXTURE_GEN_T (MiniGL keeps them per unit).
constexpr int kUnitCapCount = 3;
const GLenum kUnitCaps[kUnitCapCount] = {GL_TEXTURE_2D, GL_TEXTURE_GEN_S, GL_TEXTURE_GEN_T};

struct Saved {
    State st;
    uint32_t mask;
    uint32_t capsSaved, capsOn;
    uint8_t unitCaps[kUnits];   // bit i: kUnitCaps[i] enabled on that unit
};
Saved g_stack[kMaxAttribDepth];
int g_depth = 0;
int g_overflow = 0;   // pushes beyond the stack: their pops are swallowed so the stack stays paired

// Selects the texture unit in MiniGL and the shadow together.
void setUnit(int u) {
    if (u == g.unit) return;
    GlMiniGL_Sync();   // (the deferred unit-0 items while unit 0 is MiniGL's)
    g.unit = u;
    g_mglx.ActiveTextureARB(kGlTexture0 + (GLenum)u);
}

void GLAD_API_PTR w_PushAttrib(GLbitfield mask) {
    GlMiniGL_Sync();
    if (g_depth >= kMaxAttribDepth) {   // GL_STACK_OVERFLOW: the push is dropped and counted, its pop swallowed
        ++g_overflow;
        return;
    }
    Saved& s = g_stack[g_depth++];
    s.st = g;
    s.mask = mask;
    s.capsSaved = s.capsOn = 0;
    std::memset(s.unitCaps, 0, sizeof s.unitCaps);
    for (int i = 0; i < kNumCaps; ++i)
        if (mask & (GL_ENABLE_BIT | kCaps[i].groups)) {
            s.capsSaved |= 1u << i;
            if (capEnabled(kCaps[i].cap)) s.capsOn |= 1u << i;
        }
    if (mask & (GL_ENABLE_BIT | GL_TEXTURE_BIT)) {
        const int start = g.unit;
        for (int u = 0; u < g_units; ++u) {
            setUnit(u);
            for (int c = 0; c < kUnitCapCount; ++c)
                if (r.IsEnabled(kUnitCaps[c])) s.unitCaps[u] |= (uint8_t)(1u << c);
        }
        setUnit(start);
    }
}

void GLAD_API_PTR w_PopAttrib() {
    GlMiniGL_Sync();
    ++g_litInGen;   // (the shadow's colour material mode may come back with the state)
    if (g_overflow > 0) {
        --g_overflow;
        return;
    }
    if (g_depth <= 0) return;
    const Saved& s = g_stack[--g_depth];
    const State& o = s.st;
    const uint32_t m = s.mask;
    if (m & (GL_ENABLE_BIT | GL_TEXTURE_BIT)) {
        const int start = g.unit;
        for (int u = 0; u < g_units; ++u) {
            const bool textureBit = (m & GL_TEXTURE_BIT) != 0;
            if (textureBit && (g.bound[u] != o.bound[u] || ((o.known & (kTexEnv0 << u)) && g.texEnv[u] != o.texEnv[u]))) {
                setUnit(u);   // MiniGL's unit and the shadow's move together, so the slot written is this unit's
                if (g.bound[u] != o.bound[u]) {
                    // a name deleted since the push is not brought back (binding creates it in MiniGL)
                    const GLuint name = o.bound[u] && o.bound[u] < (GLuint)kMaxTex && !g_live[o.bound[u]] ? 0 : o.bound[u];
                    g.bound[u] = name;
                    if (!(g_merge && u == 0)) r.BindTexture(GL_TEXTURE_2D, name);   // (unit 0's: deferred)
                }
                if ((o.known & (kTexEnv0 << u)) && g.texEnv[u] != o.texEnv[u]) w_TexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, (GLint)o.texEnv[u]);
            }
            for (int c = 0; c < kUnitCapCount; ++c) {
                setUnit(u);
                const bool want = (s.unitCaps[u] >> c) & 1u;
                if (g_merge && u == 0 && kUnitCaps[c] == GL_TEXTURE_2D) { g_want.tex2d = want; continue; }   // deferred
                if ((r.IsEnabled(kUnitCaps[c]) != 0) != want) {
                    if (want) r.Enable(kUnitCaps[c]);
                    else r.Disable(kUnitCaps[c]);
                }
            }
        }
        setUnit((m & GL_TEXTURE_BIT) ? o.unit : start);
    }
    for (int i = 0; i < kNumCaps; ++i)
        if (s.capsSaved & (1u << i)) {
            const bool want = (s.capsOn >> i) & 1u;
            if (capEnabled(kCaps[i].cap) != want) {
                if (want) w_Enable(kCaps[i].cap);
                else w_Disable(kCaps[i].cap);
            }
        }
    if (m & GL_CURRENT_BIT) {
        w_Color4f(o.color[0], o.color[1], o.color[2], o.color[3]);
        w_TexCoord2f(o.tc[0], o.tc[1]);
        w_Normal3fv(o.normal);
    }
    if ((m & GL_COLOR_BUFFER_BIT) && (o.known & kBlend)) w_BlendFunc(o.blendSrc, o.blendDst);
    if ((m & GL_COLOR_BUFFER_BIT) && (o.known & kAlpha)) w_AlphaFunc(o.alphaFunc, o.alphaRef);
    if ((m & GL_COLOR_BUFFER_BIT) && o.maskOff != g.maskOff) {
        const GLboolean on = o.maskOff ? GL_FALSE : GL_TRUE;
        w_ColorMask(on, on, on, on);
    }
    if ((m & GL_COLOR_BUFFER_BIT) && (o.known & kClear))
        w_ClearColor(o.clearColor[0], o.clearColor[1], o.clearColor[2], o.clearColor[3]);
    if ((m & GL_DEPTH_BUFFER_BIT) && (o.known & kDepthFunc)) w_DepthFunc(o.depthFunc);
    if ((m & GL_DEPTH_BUFFER_BIT) && (o.known & kDepthMask)) w_DepthMask(o.depthMask);
    if ((m & GL_VIEWPORT_BIT) && (o.known & kViewport))
        w_Viewport(o.viewport[0], o.viewport[1], o.viewport[2], o.viewport[3]);
    if ((m & GL_SCISSOR_BIT) && (o.known & kScissor)) w_Scissor(o.scissor[0], o.scissor[1], o.scissor[2], o.scissor[3]);
    if ((m & GL_POLYGON_BIT) && (o.known & kCull)) w_CullFace(o.cullMode);
    if ((m & GL_POLYGON_BIT) && (o.known & kPolygon)) w_PolygonMode(GL_FRONT_AND_BACK, o.polygonMode);
    if ((m & GL_LIGHTING_BIT) && (o.known & kColorMat)) w_ColorMaterial(o.cmFace, o.cmMode);
    if ((m & GL_TRANSFORM_BIT) && g.matrixMode != o.matrixMode) w_MatrixMode(o.matrixMode);
    // Not saved (the game does not depend on it): light parameters, texture object parameters, fog parameters,
    // colour mask, stencil state (no stencil buffer).
}

// ------------------------------------------------------------------------------------------ shaders, framebuffers
// As the null GL: they "fail", so postfx.cpp draws without post effects.
GLuint g_nextObject = 1;
GLuint GLAD_API_PTR w_CreateProgram() { return g_nextObject++; }
GLuint GLAD_API_PTR w_CreateShader(GLenum) { return g_nextObject++; }
void GLAD_API_PTR w_GenFramebuffers(GLsizei n, GLuint* names) {
    for (GLsizei i = 0; i < n; ++i) names[i] = g_nextObject++;
}
void GLAD_API_PTR w_GetShaderiv(GLuint, GLenum, GLint* out) { *out = GL_FALSE; }
void GLAD_API_PTR w_GetProgramiv(GLuint, GLenum, GLint* out) { *out = GL_FALSE; }
void GLAD_API_PTR w_GetShaderInfoLog(GLuint, GLsizei size, GLsizei* length, GLchar* log) {
    if (length) *length = 0;
    if (log && size > 0) log[0] = 0;
}
GLenum GLAD_API_PTR w_CheckFramebufferStatus(GLenum) { return 0; }

}  // namespace

namespace {
// What PushAttrib may save before the game has set anything: MiniGL's own values where it answers (viewport, scissor
// box, current colour and normal, clear colour, alpha reference, depth write mask), the GL defaults for the rest
// (MiniGL's context starts in the GL default state), so a push right after the install saves known values.
void seedState() {
    g_capKnown = 0;   // (MiniGL's caps read again when asked)
    ++g_litInGen;
    ++g_matrixGen;    // (and its matrices)
    GLfloat f[4];
    r.GetFloatv(GL_VIEWPORT, f);
    for (int i = 0; i < 4; ++i) g.viewport[i] = (GLint)f[i];
    r.GetFloatv(GL_SCISSOR_BOX, f);
    for (int i = 0; i < 4; ++i) g.scissor[i] = (GLint)f[i];
    r.GetFloatv(GL_CURRENT_COLOR, g.color);
    g.argbOk = false;
    r.GetFloatv(GL_CURRENT_NORMAL, g.normal);
    r.GetFloatv(GL_COLOR_CLEAR_VALUE, g.clearColor);
    r.GetFloatv(GL_ALPHA_TEST_REF, f);
    g.alphaRef = f[0];
    g.blendOn = r.IsEnabled(GL_BLEND) != 0;
    r.GetIntegerv(GL_UNPACK_ALIGNMENT, &g_unpackAlign);
    g.depthMask = r.IsEnabled(GL_DEPTH_WRITEMASK) ? GL_TRUE : GL_FALSE;   // the backend answers it through IsEnabled
    g.known = kBlend | kAlpha | kDepthFunc | kDepthMask | kViewport | kScissor | kCull | kPolygon | kColorMat | kClear |
              (kTexEnv0 << 0) | (kTexEnv0 << 1);
}
}  // namespace

void GlMiniGL_Shutdown() {
    GlMiniGL_Sync();   // a held-back block is drawn
    freeBuffers();
    std::vector<unsigned char>().swap(g_scratch);
    std::vector<unsigned char>().swap(g_lit.colors);
    g_cull = Culling{};
    GlNull_InstallDefaults();   // GL calls after this reach harmless stubs, not the closed library
}

void GlMiniGL_SetCpuLighting(bool on) {   // the game's GL_LIGHTING moves between the shadow and MiniGL's own
    if (on == g_lit.cpu) return;
    ++g_litInGen;
    if (on) {
        g_lightOn = g_mglLightOn = r.IsEnabled(GL_LIGHTING) != 0;
        g_lit.cpu = true;
    } else {
        mglLighting(g_lightOn);
        g_lit.cpu = false;
    }
}
void GlMiniGL_SetCulling(bool on) { g_cull.on = on; }
void GlMiniGL_SetBlockMerging(bool on) {   // the deferred state is MiniGL's current one either way
    GlMiniGL_Sync();
    if (on && !g_merge) {
        g_want.tex2d = g_have.tex2d = r.IsEnabled(GL_TEXTURE_2D) != 0;   // (unit 0: MiniGL's active unit here)
        g_want.cull = g_have.cull = r.IsEnabled(GL_CULL_FACE) != 0;
        g_want.alpha = g_have.alpha = r.IsEnabled(GL_ALPHA_TEST) != 0;
        g_want.depth = g_have.depth = r.IsEnabled(GL_DEPTH_TEST) != 0;
        g_have.blend = r.IsEnabled(GL_BLEND) != 0;
        g_have.src = g.maskOff ? GL_ZERO : g.blendSrc; g_have.dst = g.maskOff ? GL_ONE : g.blendDst;
        g_have.bound = g.bound[0]; g_have.env = g.texEnv[0]; g_have.depthMask = g.depthMask;
    }
    g_merge = on;
}
unsigned long GlMiniGL_MergedBlocks() { const unsigned long n = g_blocksMerged; g_blocksMerged = 0; return n; }
void GlMiniGL_SetTiming(bool on) { g_timing = on; }
void GlMiniGL_SetTextureCap(int texels) { g_texMax = texels; }
void GlMiniGL_TimeStats(double* tex, double* buf, double* draw, double* im, double* imDraw, unsigned long* batched) {
    *tex = g_tTex; *buf = g_tBuf; *draw = g_tDraw; *im = g_tIm; *imDraw = g_tImDraw; *batched = g_imBatched;
    g_tTex = g_tBuf = g_tDraw = g_tIm = g_tImDraw = 0;
    g_imBatched = 0;
}
void GlMiniGL_LitStats(unsigned long* reused, unsigned long* relit) {
    *reused = g_litReused;
    *relit = g_litRelit;
    g_litReused = g_litRelit = 0;
}
unsigned long GlMiniGL_ImLitVertices() { const unsigned long n = g_imLitVerts; g_imLitVerts = 0; return n; }
void GlMiniGL_LitSeconds(double* seconds, unsigned long* verts) {
    *seconds = g_tLit;
    *verts = g_litVerts;
    g_tLit = 0;
    g_litVerts = 0;
}
void GlMiniGL_SetEvergreenHints(bool on) {
    g_egHints = on;
    g_egStaticOn = false;
    if (on) g_mglx.Hint(kEgHintDynamicColors, GL_NICEST);   // the CPU-lit colours are rewritten every draw
    // the probe: an older library leaves an unknown glGetIntegerv name's output untouched
    g_egForgetRange = false;
    if (on) {
        GLint understood = 0;
        r.GetIntegerv(kEgHintForgetRange, &understood);
        g_egForgetRange = understood == 1;
    }
    g_gpuLitOffered = false;
    if (on) {
        GLint dropped = -1;
        r.GetIntegerv(kEgQueryObjLightDropped, &dropped);
        g_gpuLitOffered = dropped >= 0;
    }
    g_gpuLit = g_gpuLitOffered;
    g_gpuLitDropRun = 0;
}
void GlMiniGL_SetGpuLighting(bool on) { g_gpuLit = on && g_gpuLitOffered; g_gpuLitDropRun = 0; }
bool GlMiniGL_GpuLighting() { return g_gpuLit; }
void GlMiniGL_GpuLitStats(unsigned long* drawn, unsigned long* dropped, unsigned long why[4]) {
    *drawn = g_gpuLitDraws;
    *dropped = g_gpuLitDrops;
    g_gpuLitDraws = g_gpuLitDrops = 0;
    for (int i = 0; i < 4; ++i) { why[i] = g_gpuLitWhy[i]; g_gpuLitWhy[i] = 0; }
}
void GlMiniGL_SiteStats(FILE* out, double now) {
    for (int k = 0; k < 8; ++k) {   // the 8 most expensive sites, as offsets from w_Begin (resolve with nm)
        int best = -1;
        for (int i = 0; i < kSites; ++i)
            if (g_sites[i].pc && g_sites[i].sec > 0 && (best < 0 || g_sites[i].sec > g_sites[best].sec)) best = i;
        if (best < 0) break;
        Site& st = g_sites[best];
        std::fprintf(out, "[%.0f s] glBegin site w_Begin%+ld: %.2f s, %lu blocks, %lu vertices\n", now,
                     (long)(st.pc - (uintptr_t)&w_Begin), st.sec, st.blocks, st.verts);
        st.sec = -st.sec;   // printed: skipped by the next rounds, cleared below
    }
    for (Site& st : g_sites) { st.blocks = st.verts = 0; st.sec = 0; }
}
void GlMiniGL_DrawStats(unsigned long* calls, unsigned long* verts, unsigned long* imBlocks, unsigned long* imVerts) {
    *calls = g_drawCalls;
    *verts = g_drawVerts;
    *imBlocks = g_imBlocks;
    *imVerts = g_imVerts;
    g_drawCalls = g_drawVerts = g_imBlocks = g_imVerts = 0;
}
void GlMiniGL_CullStats(unsigned long* drawn, unsigned long* culled) { *drawn = g_cull.drawn; *culled = g_cull.culled; }
bool GlMiniGL_CpuLighting() { return g_lit.cpu; }

unsigned GlMiniGL_LiveTextures() { return g_liveCount; }
void GlMiniGL_TextureStats(unsigned* live, unsigned* highWater, unsigned* genFailures) {
    if (live) *live = g_liveCount;
    if (highWater) *highWater = g_liveHigh;
    if (genFailures) *genFailures = g_genFailures;
}

// What MiniGL holds in fast RAM for the live textures: it keeps a 32-bit copy of each with its full mip chain
// (r200_texture.c TextureStorageBytes / FullMipLevelCount), whatever format the game uploaded.
unsigned long GlMiniGL_TextureBytes(unsigned* largestW, unsigned* largestH) {
    unsigned long total = 0, largest = 0;
    for (GLuint n = 1; n < (GLuint)kMaxTex; ++n) {
        if (!g_live[n] || !g_tex[n].w || !g_tex[n].h) continue;
        unsigned long w = g_tex[n].w >> g_tex[n].shift, h = g_tex[n].h >> g_tex[n].shift, bytes = 0;
        if (!w) w = 1;
        if (!h) h = 1;
        const unsigned long w0 = w, h0 = h;   // what MiniGL holds
        const unsigned long align = !(w & (w - 1)) && !(h & (h - 1)) ? 31 : 63;
        for (;;) {
            bytes += ((w * 4 + align) & ~align) * h;
            if (w == 1 && h == 1) break;
            if (w > 1) w >>= 1;
            if (h > 1) h >>= 1;
        }
        total += bytes;
        if (bytes > largest) {
            largest = bytes;
            if (largestW) *largestW = (unsigned)w0;
            if (largestH) *largestH = (unsigned)h0;
        }
    }
    return total;
}

void GlMiniGL_Install() {
    GlNull_InstallDefaults();
    GlMiniGL_InstallThunks();

#define CAP(name) r.name = glad_gl##name;
    CAP(Begin) CAP(End) CAP(Vertex2f) CAP(Vertex3f) CAP(Vertex3fv) CAP(Color3f) CAP(Color3ub) CAP(Color4f)
    CAP(Color4ub) CAP(Color4ubv) CAP(TexCoord2f) CAP(TexCoord2fv) CAP(Normal3fv) CAP(DrawArrays)
    CAP(VertexPointer) CAP(NormalPointer) CAP(TexCoordPointer) CAP(GenTextures) CAP(DeleteTextures)
    CAP(BindTexture) CAP(TexImage2D) CAP(TexSubImage2D) CAP(TexParameteri) CAP(TexEnvi) CAP(PixelStorei)
    CAP(Enable) CAP(Disable) CAP(IsEnabled) CAP(BlendFunc) CAP(AlphaFunc) CAP(DepthFunc) CAP(DepthMask)
    CAP(Viewport) CAP(Scissor) CAP(CullFace) CAP(PolygonMode) CAP(ColorMaterial) CAP(ClearColor) CAP(Clear)
    CAP(ColorMask) CAP(MatrixMode) CAP(GetIntegerv) CAP(GetFloatv) CAP(EnableClientState) CAP(DisableClientState)
    CAP(Lightfv) CAP(LightModelfv)
#undef CAP

    freeBuffers();
    g = State{};
    g_im = Immediate{};
    g_depth = 0;
    g_overflow = 0;
    g_units = 1;
    std::memset(g_live, 0, sizeof g_live);
    g_liveCount = g_liveHigh = g_genFailures = 0;
    for (GLuint i = 1; i < (GLuint)kMaxTex; ++i) texReset(i);
    g_bufs.reserve(1024);
    g_orphans.reserve(32);
    g_scratch.reserve(256 * 256 * 2);
    seedState();
    litReset();
    g_merge = g_pending = g_syncing = false;   // (GlMiniGL_SetBlockMerging after the context)
    g_have = Applied{};
    g_want = Wanted{};
    g_cull = Culling{};
    g_cull.boxes.reserve(4096);
    if (const char* e = getenv("CTW_CULL")) g_cull.on = std::strcmp(e, "0") != 0;
    g_texMax = 1024;
    if (const char* e = getenv("CTW_TEXMAX")) g_texMax = std::atoi(e);
    g_egHints = g_egStaticOn = g_texArrayOn = g_vertArrayOn = g_imBatch = false;   // the host turns the hints on for the Evergreen library
    g_litRanges.clear();
    g_litStore.clear();
    g_litGen.clear();
    g_litOwner.clear();

    glad_glBegin = w_Begin;
    glad_glEnd = w_End;
    glad_glVertex2f = w_Vertex2f;
    glad_glVertex3f = w_Vertex3f;
    glad_glVertex3fv = w_Vertex3fv;
    glad_glVertex2s = w_Vertex2s;
    glad_glColor3f = w_Color3f;
    glad_glColor3ub = w_Color3ub;
    glad_glColor4f = w_Color4f;
    glad_glColor4ub = w_Color4ub;
    glad_glColor4ubv = w_Color4ubv;
    glad_glTexCoord2f = w_TexCoord2f;
    glad_glTexCoord2fv = w_TexCoord2fv;
    glad_glNormal3fv = w_Normal3fv;
    glad_glDrawArrays = w_DrawArrays;
    glad_glGenBuffers = w_GenBuffers;
    glad_glDeleteBuffers = w_DeleteBuffers;
    glad_glBindBuffer = w_BindBuffer;
    glad_glBufferData = w_BufferData;
    glad_glGetBufferSubData = w_GetBufferSubData;
    glad_glVertexPointer = w_VertexPointer;
    glad_glNormalPointer = w_NormalPointer;
    glad_glTexCoordPointer = w_TexCoordPointer;
    glad_glTexImage2D = w_TexImage2D;
    glad_glTexSubImage2D = w_TexSubImage2D;
    glad_glCompressedTexImage2D = w_CompressedTexImage2D;
    glad_glGenTextures = w_GenTextures;
    glad_glDeleteTextures = w_DeleteTextures;
    glad_glBindTexture = w_BindTexture;
    glad_glActiveTexture = w_ActiveTexture;
    glad_glTexParameteri = w_TexParameteri;
    glad_glTexEnvi = w_TexEnvi;
    glad_glGetTexLevelParameteriv = w_GetTexLevelParameteriv;
    glad_glGetTexParameteriv = w_GetTexParameteriv;
    glad_glGetTexImage = w_GetTexImage;
    glad_glEnable = w_Enable;
    glad_glDisable = w_Disable;
    glad_glIsEnabled = w_IsEnabled;
    glad_glBlendFunc = w_BlendFunc;
    glad_glAlphaFunc = w_AlphaFunc;
    glad_glDepthFunc = w_DepthFunc;
    glad_glDepthMask = w_DepthMask;
    glad_glViewport = w_Viewport;
    glad_glScissor = w_Scissor;
    glad_glCullFace = w_CullFace;
    glad_glPolygonMode = w_PolygonMode;
    glad_glColorMaterial = w_ColorMaterial;
    glad_glClearColor = w_ClearColor;
    glad_glMatrixMode = w_MatrixMode;
    glad_glClear = w_Clear;
    glad_glColorMask = w_ColorMask;
    glad_glLightModeli = w_LightModeli;
    glad_glLightfv = w_Lightfv;
    glad_glLightModelfv = w_LightModelfv;
    glad_glEnableClientState = w_EnableClientState;
    glad_glDisableClientState = w_DisableClientState;
    glad_glGetIntegerv = w_GetIntegerv;
    glad_glGetFloatv = w_GetFloatv;
    glad_glPixelStorei = w_PixelStorei;
    glad_glPushAttrib = w_PushAttrib;
    glad_glPopAttrib = w_PopAttrib;
    glad_glCreateProgram = w_CreateProgram;
    glad_glCreateShader = w_CreateShader;
    glad_glGenFramebuffers = w_GenFramebuffers;
    glad_glGetShaderiv = w_GetShaderiv;
    glad_glGetProgramiv = w_GetProgramiv;
    glad_glGetShaderInfoLog = w_GetShaderInfoLog;
    glad_glCheckFramebufferStatus = w_CheckFramebufferStatus;
    // Stencil, DrawPixels, RasterPos, PixelZoom, the other shader and framebuffer calls, glBindFramebuffer: the null
    // GL's do-nothing stubs stay.
}
