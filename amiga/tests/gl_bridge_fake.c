/* A recording stand-in for minigl68k's dispatch table, for tests/gl_bridge_test.cpp. See gl_bridge_fake.h. */
#include <libraries/minigl_dispatch.h>
#include <string.h>
#include "gl_bridge_fake.h"

#ifndef GL_STENCIL_BUFFER_BIT   /* the R200 minigl.h has no stencil; GL 1.1 value */
#define GL_STENCIL_BUFFER_BIT 0x00000400
#endif

FkEvent fk_log[FK_LOG_CAP];
int fk_n;
int fk_errors;
int fk_badcap;
int fk_maxBlock, fk_maxDraw;
FkState fk;
FkUpload fk_up;

static MGLDispatchTable g_table;
static GLcontext g_ctx;
static int g_inside;
static int g_count;

static FkEvent *ev(int op, long a, long b, long c)
{
    static FkEvent dummy;
    FkEvent *e;
    if (fk_n >= FK_LOG_CAP) { fk_errors++; return &dummy; }
    e = &fk_log[fk_n++];
    memset(e, 0, sizeof *e);
    e->op = (short)op; e->a = a; e->b = b; e->c = c;
    return e;
}

static int unit_cap_index(GLenum cap)
{
    return cap == GL_TEXTURE_2D ? 0 : cap == GL_TEXTURE_GEN_S ? 1 : cap == GL_TEXTURE_GEN_T ? 2 : -1;
}

/* the caps MiniGL's glIsEnabled answers (backend_r200/library r200_state.c Lib_glIsEnabled) */
static int known_cap(GLenum cap)
{
    switch (cap) {
    case GL_DEPTH_TEST: case GL_TEXTURE_2D: case GL_FOG: case GL_BLEND: case GL_ALPHA_TEST: case GL_SCISSOR_TEST:
    case GL_CULL_FACE: case GL_TEXTURE_GEN_S: case GL_TEXTURE_GEN_T: case GL_POLYGON_OFFSET_FILL: case GL_LIGHTING:
    case GL_NORMALIZE: case GL_COLOR_MATERIAL: case GL_RESCALE_NORMAL: case GL_DEPTH_WRITEMASK:
        return 1;
    default:
        return cap >= GL_LIGHT0 && cap < GL_LIGHT0 + 8;
    }
}

static int cap_slot(GLenum cap)
{
    int i;
    for (i = 0; i < FK_CAPS; i++)
        if (fk.capId[i] == cap) return i;
    for (i = 0; i < FK_CAPS; i++)
        if (!fk.capId[i]) { fk.capId[i] = cap; return i; }
    return 0;
}

int fk_capOn(GLenum cap) { return fk.capOn[cap_slot(cap)]; }   /* MiniGL's state of a non-unit cap */

static void f_SetState(GLcontext c, GLenum cap, GLboolean on)
{
    int u = unit_cap_index(cap);
    (void)c;
    if (!known_cap(cap) || cap == GL_DEPTH_WRITEMASK) { fk_badcap++; return; }
    if (cap == GL_LIGHTING) fk.lightingCalls++;
    if (u >= 0) fk.unitCap[fk.activeUnit & 1][u] = on ? 1 : 0;
    else fk.capOn[cap_slot(cap)] = on ? 1 : 0;
}
static GLboolean f_IsEnabled(GLcontext c, GLenum cap)
{
    int u = unit_cap_index(cap);
    (void)c;
    fk.isEnabledCalls++;
    if (!known_cap(cap)) { fk_badcap++; return 0; }
    if (cap == GL_DEPTH_WRITEMASK) return fk.depthMask;
    if (u >= 0) return fk.unitCap[fk.activeUnit & 1][u];
    return fk.capOn[cap_slot(cap)];
}
static void f_Begin(GLcontext c, GLenum mode)
{
    (void)c;
    if (g_inside) fk_errors++;
    g_inside = 1; g_count = 0;
    ev(FK_BEGIN, (long)mode, (long)fk.capOn[cap_slot(GL_LIGHTING)], 0);
}
static void f_End(GLcontext c)
{
    (void)c;
    if (!g_inside) fk_errors++;
    g_inside = 0;
    if (g_count > fk_maxBlock) fk_maxBlock = g_count;
    ev(FK_END, 0, 0, 0);
}
static void f_Vertex4f(GLcontext c, GLfloat x, GLfloat y, GLfloat z, GLfloat w)
{
    FkEvent *e;
    (void)c; (void)w;
    if (!g_inside || g_count >= FK_BACKEND_MAX_VERTICES) { fk_errors++; return; }   /* AddVertex: GL_OUT_OF_MEMORY */
    g_count++;
    e = ev(FK_VERTEX, 0, 0, 0);
    e->f[0] = x; e->f[1] = y; e->f[2] = z; e->f[3] = fk.color[0]; e->f[4] = fk.tc[0]; e->f[5] = fk.tc[1];
}
static void f_ArrayElement(GLcontext c, GLint i)
{
    (void)c;
    if (!g_inside || g_count >= FK_BACKEND_MAX_VERTICES) { fk_errors++; return; }
    g_count++;
    ev(FK_ELEM, i, 0, 0);
}
static void f_DrawArrays(GLcontext c, GLenum mode, GLint first, GLsizei count)
{
    (void)c;
    if (g_inside || first < 0 || count < 0 || count > FK_BACKEND_MAX_VERTICES) { fk_errors++; return; }
    FkEvent *e;
    if (fk.objOn && fk.objRefuseNext > 0) {   /* the driver refused it: not drawn, counted */
        fk.objRefuseNext--;
        fk.objDropped++;
        return;
    }
    if (count > fk_maxDraw) fk_maxDraw = count;
    fk.objOnAtDraw = fk.objOn;
    memcpy(fk.objAtDraw, fk.obj, sizeof fk.obj);
    e = ev(FK_DRAW, (long)mode, first, count);
    if ((unsigned long)fk.vptr > 0x10000UL) {   /* client memory, not a buffer offset */
        int k;
        for (k = 0; k < 16 && k < count; ++k)
            fk.drawX[k] = *(const float *)((const unsigned char *)fk.vptr + (long)(first + k) * (fk.vstride ? fk.vstride : 12));
    }
    e->f[0] = (float)fk.capOn[cap_slot(GL_LIGHTING)];
    e->f[1] = (float)fk.colorArray;
    fk.normalArrayAtDraw = fk.normalArray;
    fk.staticAtDraw = fk.staticArrays;
    if (fk.colorArray && fk.cptr && (fk.ctype == GL_UNSIGNED_BYTE || fk.ctype == MGL_UBYTE_ARGB) && fk.csize == 4) {
        const unsigned char *p = (const unsigned char *)fk.cptr + (long)first * (fk.cstride ? fk.cstride : 4);
        int i;
        for (i = 0; i < 4; i++)   /* MGL_UBYTE_ARGB: A R G B, recorded as RGBA */
            e->f[2 + i] = (fk.ctype == MGL_UBYTE_ARGB ? p[(i + 1) & 3] : p[i]) / 255.0f;
    }
}
static void f_Color4f(GLcontext c, GLfloat r, GLfloat g, GLfloat b, GLfloat a)
{
    (void)c;
    fk.color[0] = r; fk.color[1] = g; fk.color[2] = b; fk.color[3] = a;
    ++fk.attrCalls;
}
static void f_Color4ub(GLcontext c, GLubyte r, GLubyte g, GLubyte b, GLubyte a)
{
    f_Color4f(c, r / 255.0f, g / 255.0f, b / 255.0f, a / 255.0f);
}
static void f_Color4ubv(GLcontext c, GLubyte *v) { f_Color4ub(c, v[0], v[1], v[2], v[3]); }
static void f_TexCoord2f(GLcontext c, GLfloat s, GLfloat t)
{
    (void)c;
    fk.tc[0] = s; fk.tc[1] = t;
    ++fk.attrCalls;
}
static void f_TexCoord2fv(GLcontext c, GLfloat *v) { f_TexCoord2f(c, v[0], v[1]); }
static void f_Normal3fv(GLcontext c, GLfloat *v)
{
    (void)c;
    fk.normal[0] = v[0]; fk.normal[1] = v[1]; fk.normal[2] = v[2];
    ++fk.attrCalls;
}
static void f_VertexPointer(GLcontext c, GLint s, GLenum t, GLsizei st, const GLvoid *p) { (void)c; (void)s; (void)t; fk.vptr = p; fk.vstride = st; }
static void f_NormalPointer(GLcontext c, GLenum t, GLsizei st, const GLvoid *p) { (void)c; (void)t; (void)st; fk.nptr = p; }
static void f_ColorPointer(GLcontext c, GLint s, GLenum t, GLsizei st, const GLvoid *p)
{
    (void)c; fk.csize = s; fk.ctype = t; fk.cstride = st; fk.cptr = p;
}
static void f_EnableClientState(GLcontext c, GLenum a)
{
    (void)c;
    if (a == GL_COLOR_ARRAY) fk.colorArray = 1;
    if (a == GL_NORMAL_ARRAY) fk.normalArray = 1;
}
static void f_DisableClientState(GLcontext c, GLenum a)
{
    (void)c;
    if (a == GL_COLOR_ARRAY) fk.colorArray = 0;
    if (a == GL_NORMAL_ARRAY) fk.normalArray = 0;
}
static void f_Lightfv(GLcontext c, GLenum l, GLenum p, const GLfloat *v) { (void)c; (void)l; (void)p; (void)v; fk.lightfvCalls++; }
static void f_LightModelfv(GLcontext c, GLenum p, const GLfloat *v) { (void)c; (void)p; (void)v; fk.lightModelfvCalls++; }
static void f_TexCoordPointer(GLcontext c, GLint s, GLenum t, GLsizei st, const GLvoid *p) { (void)c; (void)s; (void)t; (void)st; fk.tptr = p; }
static void f_GenTextures(GLcontext c, GLsizei n, GLuint *names)
{
    GLsizei i;
    (void)c;
    for (i = 0; i < n; i++) {
        if (fk.nextTex >= fk.texLimit) break;   /* names run out: the remaining slots are left untouched */
        names[i] = ++fk.nextTex;
    }
}
static void f_DeleteTextures(GLcontext c, GLsizei n, const GLuint *names) { (void)c; (void)n; (void)names; }
static void f_BindTexture(GLcontext c, GLenum target, GLuint name)
{
    (void)c; (void)target;
    fk.bound[fk.activeUnit & 1] = name;
}
static void f_ActiveTexture(GLcontext c, GLenum unit)
{
    (void)c;
    fk.activeUnit = unit - GL_TEXTURE0;
}
static void f_TexImage2D(GLcontext c, GLenum target, GLint level, GLint ifmt, GLsizei w, GLsizei h, GLint border,
                         GLenum format, GLenum type, const GLvoid *pixels)
{
    unsigned bpp = (type == MGL_UNSIGNED_SHORT_5_6_5 || type == MGL_UNSIGNED_SHORT_4_4_4_4) ? 2
                 : type != GL_UNSIGNED_BYTE ? 0
                 : format == GL_RGBA ? 4 : format == GL_RGB ? 3 : format == GL_LUMINANCE_ALPHA ? 2 : 1;
    unsigned n = (unsigned)w * (unsigned)h * bpp;
    (void)c; (void)target; (void)border;
    fk_up.calls++;
    fk_up.level = level; fk_up.internalformat = ifmt; fk_up.width = w; fk_up.height = h;
    fk_up.align = fk.unpackAlign;
    fk_up.format = format; fk_up.type = type; fk_up.hadPixels = pixels != 0;
    if (pixels) {
        if (n > sizeof fk_up.pix) n = sizeof fk_up.pix;   /* never past what the caller's data holds */
        memcpy(fk_up.pix, pixels, n);
        fk_up.pixBytes = (int)n;
    }
}
static void f_TexSubImage2D(GLcontext c, GLenum t, GLint l, GLint x, GLint y, GLsizei w, GLsizei h, GLenum f, GLenum ty, const GLvoid *p)
{
    (void)c; (void)t; (void)f; (void)ty;
    fk_up.subCalls++;
    fk_up.subLevel = l; fk_up.subX = x; fk_up.subY = y; fk_up.subW = w; fk_up.subH = h;
    if (p) memcpy(fk_up.subPix, p, 2);   /* the tests send at least one 16-bit pixel */
}
static void f_TexParameteri(GLcontext c, GLenum t, GLenum p, GLint v)
{
    (void)c; (void)t;
    /* MiniGL refuses GL_CLAMP_TO_EDGE and GL_TEXTURE_MAX_LEVEL */
    if (p == GL_TEXTURE_WRAP_S || p == GL_TEXTURE_WRAP_T) { if (v != GL_REPEAT && v != GL_CLAMP) fk_errors++; }
    else if (p != GL_TEXTURE_MIN_FILTER && p != GL_TEXTURE_MAG_FILTER) fk_errors++;
}
static void f_TexEnvi(GLcontext c, GLenum t, GLenum p, GLint v)
{
    (void)c; (void)t; (void)p;
    fk.texEnv[fk.activeUnit & 1] = (unsigned)v;
}
static void f_Hint(GLcontext c, GLenum t, GLenum m)
{
    (void)c;
    fk.hintCalls++;
    if (t == 0x52474c01UL) fk.staticArrays = m == GL_NICEST;   /* Evergreen's static array hint */
    if (t == 0x52474c01UL && m == GL_FASTEST) fk.forgets++;
    if (t == 0x52474c05UL) fk.dynamicColors = m == GL_NICEST;
    if (t == 0x52474c0cUL && fk.rangeOffered && m) {   /* EG_HINT_FORGET_RANGE: m points to {start, bytes} */
        const unsigned int *range = (const unsigned int *)(unsigned long)m;
        fk.rangeForgets++;
        fk.rangeStart = range[0];
        fk.rangeBytes = range[1];
    }
    if (t == 0x52474c06UL && fk.objOffered) {   /* EG_HINT_OBJECT_LIGHT: m is a pointer (32-bit under vamos) */
        fk.objOn = m != 0;
        if (m) memcpy(fk.obj, (const void *)(unsigned long)m, sizeof fk.obj);
    }
    fk.staticAtLastHint = fk.staticArrays;
}
static void f_PixelStorei(GLcontext c, GLenum p, GLint v)
{
    (void)c;
    if (p == GL_UNPACK_ALIGNMENT) fk.unpackAlign = v;
}
static void f_BlendFunc(GLcontext c, GLenum s, GLenum d) { (void)c; fk.blendSrc = s; fk.blendDst = d; }
static void f_AlphaFunc(GLcontext c, GLenum f, GLclampf r) { (void)c; fk.alphaFunc = f; fk.alphaRef = r; }
static void f_DepthFunc(GLcontext c, GLenum f) { (void)c; fk.depthFunc = f; }
static void f_DepthMask(GLcontext c, GLboolean m) { (void)c; fk.depthMask = m; }
static void f_Viewport(GLcontext c, GLint x, GLint y, GLsizei w, GLsizei h)
{
    (void)c;
    fk.viewport[0] = x; fk.viewport[1] = y; fk.viewport[2] = w; fk.viewport[3] = h;
}
static void f_Scissor(GLcontext c, GLint x, GLint y, GLsizei w, GLsizei h)
{
    (void)c;
    fk.scissor[0] = x; fk.scissor[1] = y; fk.scissor[2] = w; fk.scissor[3] = h;
}
static void f_CullFace(GLcontext c, GLenum m) { (void)c; fk.cullMode = m; }
static void f_PolygonMode(GLcontext c, GLenum f, GLenum m) { (void)c; (void)f; (void)m; }
static void f_ColorMaterial(GLcontext c, GLenum f, GLenum m) { (void)c; (void)f; (void)m; }
static void f_ClearColor(GLcontext c, GLclampf r, GLclampf g, GLclampf b, GLclampf a) { (void)c; (void)r; (void)g; (void)b; (void)a; }
static void f_Clear(GLcontext c, GLbitfield mask)
{
    (void)c;
    if (mask & GL_STENCIL_BUFFER_BIT) { fk_errors++; return; }   /* GL_INVALID_OPERATION */
    fk.clearCalls++;
    fk.lastClearMask = mask;
}
static void f_ColorMask(GLcontext c, GLboolean r, GLboolean g, GLboolean b, GLboolean a)
{
    (void)c;
    if (!(r && g && b && a)) fk_errors++;   /* refused */
    fk.colorMaskCalls++;
}
static void f_MatrixMode(GLcontext c, GLenum m) { (void)c; fk.matrixMode = m; }
static void f_Translatef(GLcontext c, GLfloat x, GLfloat y, GLfloat z) { (void)c; (void)x; (void)y; (void)z; }
static void f_GetIntegerv(GLcontext c, GLenum pname, GLint *out)
{
    (void)c;
    /* the backend answers GL_VIEWPORT through glGetFloatv only: glGetIntegerv raises GL_INVALID_ENUM */
    if (pname == GL_VIEWPORT) { fk_errors++; out[0] = out[1] = out[2] = out[3] = 0; }
    else if (pname == GL_UNPACK_ALIGNMENT) *out = fk.unpackAlign;
    else if (pname == 0x52474c0cUL) {   /* EG_HINT_FORGET_RANGE understood: an older library leaves *out untouched */
        if (fk.rangeOffered) *out = 1;
    }
    else if (pname == 0x52474c07UL) {   /* EG_QUERY_OBJLIGHT_DROPPED: an older library leaves *out untouched */
        if (fk.objOffered) { *out = fk.objDropped; fk.objDropped = 0; }
    }
    else *out = 0;
}
static void f_GetFloatv(GLcontext c, GLenum pname, GLfloat *out)
{
    int i;
    (void)c;
    if (pname == GL_MODELVIEW_MATRIX) fk.mvReads++;
    switch (pname) {
    case GL_VIEWPORT: for (i = 0; i < 4; i++) out[i] = (float)fk.viewport[i]; break;
    case GL_SCISSOR_BOX: for (i = 0; i < 4; i++) out[i] = (float)fk.scissor[i]; break;
    case GL_CURRENT_COLOR: for (i = 0; i < 4; i++) out[i] = (float)(int)(fk.color[i] * 255.0f + 0.5f) / 255.0f; break; /* packed 8-bit */
    case GL_CURRENT_NORMAL: for (i = 0; i < 3; i++) out[i] = fk.normal[i]; break;
    case GL_COLOR_CLEAR_VALUE: for (i = 0; i < 4; i++) out[i] = 0.0f; break;
    case GL_ALPHA_TEST_REF: out[0] = fk.alphaRef; break;
    case GL_MODELVIEW_MATRIX: for (i = 0; i < 16; i++) out[i] = fk.mv[i]; break;
    case GL_PROJECTION_MATRIX: for (i = 0; i < 16; i++) out[i] = fk.pr[i]; break;
    default: out[0] = 0.0f; fk_errors++; break;
    }
}
static void f_LightModelf(GLcontext c, GLenum pname, GLfloat param)
{
    (void)c;
    fk.lightModel[0] = (float)pname; fk.lightModel[1] = param;
}

void fk_reset(void)
{
    memset(&fk, 0, sizeof fk);
    memset(&fk_up, 0, sizeof fk_up);
    fk.activeUnit = 0;
    fk.matrixMode = GL_MODELVIEW;
    fk.viewport[2] = 640; fk.viewport[3] = 480;
    fk.scissor[2] = 640; fk.scissor[3] = 480;
    fk.color[0] = fk.color[1] = fk.color[2] = fk.color[3] = 1.0f;
    fk.normal[2] = 1.0f;
    fk.depthMask = 1;
    fk.texLimit = 2047;
    fk.unpackAlign = 4;
    fk.mv[0] = fk.mv[5] = fk.mv[10] = fk.mv[15] = 1.0f;
    fk.pr[0] = fk.pr[5] = fk.pr[10] = fk.pr[15] = 1.0f;
    fk_n = 0; fk_errors = 0; fk_badcap = 0; fk_maxBlock = 0; fk_maxDraw = 0;
    g_inside = 0; g_count = 0;
}

void fk_install(void)
{
    memset(&g_table, 0, sizeof g_table);
    g_table.abiVersion = MINIGL_DISPATCH_ABI_VERSION;
    g_table.structSize = sizeof g_table;
    g_table.currentContext = &g_ctx;
    g_table.MGLSetState = f_SetState;
    g_table.GLIsEnabled = f_IsEnabled;
    g_table.GLBegin = f_Begin;
    g_table.GLEnd = f_End;
    g_table.GLVertex4f = f_Vertex4f;
    g_table.GLArrayElement = f_ArrayElement;
    g_table.GLDrawArrays = f_DrawArrays;
    g_table.GLColor4f = f_Color4f;
    g_table.GLColor4ub = f_Color4ub;
    g_table.GLColor4ubv = f_Color4ubv;
    g_table.GLTexCoord2f = f_TexCoord2f;
    g_table.GLTexCoord2fv = f_TexCoord2fv;
    g_table.GLNormal3fv = f_Normal3fv;
    g_table.GLVertexPointer = f_VertexPointer;
    g_table.GLNormalPointer = f_NormalPointer;
    g_table.GLTexCoordPointer = f_TexCoordPointer;
    g_table.GLGenTextures = f_GenTextures;
    g_table.GLDeleteTextures = f_DeleteTextures;
    g_table.GLBindTexture = f_BindTexture;
    g_table.GLActiveTextureARB = f_ActiveTexture;
    g_table.GLTexImage2D = f_TexImage2D;
    g_table.GLTexSubImage2D = f_TexSubImage2D;
    g_table.GLTexParameteri = f_TexParameteri;
    g_table.GLTexEnvi = f_TexEnvi;
    g_table.GLPixelStorei = f_PixelStorei;
    g_table.GLHint = f_Hint;
    g_table.GLBlendFunc = f_BlendFunc;
    g_table.GLAlphaFunc = f_AlphaFunc;
    g_table.GLDepthFunc = f_DepthFunc;
    g_table.GLDepthMask = f_DepthMask;
    g_table.GLViewport = f_Viewport;
    g_table.GLScissor = f_Scissor;
    g_table.GLCullFace = f_CullFace;
    g_table.GLPolygonMode = f_PolygonMode;
    g_table.GLColorMaterial = f_ColorMaterial;
    g_table.GLClearColor = f_ClearColor;
    g_table.GLClear = f_Clear;
    g_table.GLColorMask = f_ColorMask;
    g_table.GLMatrixMode = f_MatrixMode;
    g_table.GLTranslatef = f_Translatef;
    g_table.GLGetIntegerv = f_GetIntegerv;
    g_table.GLGetFloatv = f_GetFloatv;
    g_table.GLLightModelf = f_LightModelf;
    g_table.GLColorPointer = f_ColorPointer;
    g_table.GLEnableClientState = f_EnableClientState;
    g_table.GLDisableClientState = f_DisableClientState;
    g_table.GLLightfv = f_Lightfv;
    g_table.GLLightModelfv = f_LightModelfv;
    MiniGLDispatch = &g_table;
    fk_reset();
}

const MGLDispatchTable *MiniGLDispatch;

int fk_cap(unsigned cap)   /* the fake's own state of a cap (what MiniGL would answer), not the bridge's view */
{
    return (int)fk.capOn[cap_slot(cap)];
}
