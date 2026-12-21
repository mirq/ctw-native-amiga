/* A recording stand-in for minigl68k's dispatch table (gl_bridge_fake.c). Plain C types only: the C++ test cannot
 * include MiniGL's headers, which clash with glad's. The fake enforces MiniGL's own limits (4096 vertices per
 * Begin/End block and per glDrawArrays) and counts violations in fk_errors. */
#ifndef AMIGA_TESTS_GL_BRIDGE_FAKE_H
#define AMIGA_TESTS_GL_BRIDGE_FAKE_H

#ifdef __cplusplus
extern "C" {
#endif

enum { FK_BEGIN = 1, FK_END, FK_VERTEX, FK_DRAW, FK_ELEM };

/* Small on purpose: the test runs under vamos with its default memory. A vertex event carries the position and the
 * colour/texcoord current when it was submitted, so the test can check attributes (replayed vertices included). */
typedef struct {
    short op;
    long a, b, c;     /* BEGIN: a=mode b=GL_LIGHTING on; DRAW: a=mode b=first c=count; ELEM: a=index */
    float f[6];       /* VERTEX: x y z, colour red, s, t; DRAW: GL_LIGHTING on, colour array on, its RGBA at first */
} FkEvent;

enum { FK_LOG_CAP = 10400, FK_CAPS = 32, FK_UNITS = 2 };
extern FkEvent fk_log[FK_LOG_CAP];
extern int fk_n;
extern int fk_errors;     /* calls the backend would refuse: Begin/End blocks or draws over its limit, ... */
extern int fk_badcap;     /* MGLSetState / GLIsEnabled with a cap MiniGL does not know (stencil) */
/* The backend's limit is 8192 vertices (backend_r200/library MAX_VERTICES; classic_68k has 4096). The bridge keeps to
 * the smaller: the fake records the largest block and draw it was given so the test can hold the bridge to 4096. */
enum { FK_BACKEND_MAX_VERTICES = 8192 };
extern int fk_maxBlock, fk_maxDraw;

typedef struct {
    unsigned capOn[FK_CAPS];
    unsigned capId[FK_CAPS];
    unsigned unitCap[FK_UNITS][3];   /* per unit: GL_TEXTURE_2D, GL_TEXTURE_GEN_S, GL_TEXTURE_GEN_T */
    unsigned blendSrc, blendDst, alphaFunc, depthFunc, depthMask, cullMode, matrixMode, activeUnit;
    float alphaRef;
    float color[4], normal[3], tc[2];
    int attrCalls;   /* glColor / glTexCoord / glNormal calls that reached the fake */
    unsigned bound[FK_UNITS];
    unsigned texEnv[FK_UNITS];
    int viewport[4], scissor[4];
    int clearCalls;
    unsigned lastClearMask;
    int colorMaskCalls;
    float lightModel[2];   /* pname, param of the last glLightModelf */
    const void *vptr, *nptr, *tptr;
    unsigned nextTex;
    int unpackAlign;
    unsigned texLimit;     /* names MiniGL hands out (2047); glGenTextures leaves the slots alone beyond it */
    float mv[16];          /* GL_MODELVIEW_MATRIX the fake answers (column-major; identity after fk_reset) */
    float pr[16];          /* GL_PROJECTION_MATRIX, likewise */
    const void *cptr;      /* glColorPointer */
    int csize; unsigned ctype; int cstride;
    int colorArray;        /* GL_COLOR_ARRAY enabled */
    int normalArray;       /* GL_NORMAL_ARRAY enabled */
    int normalArrayAtDraw; /* ... at the last glDrawArrays */
    int hintCalls, staticArrays, dynamicColors, forgets, staticAtLastHint, staticAtDraw;   /* Evergreen hints */
    int lightfvCalls, lightModelfvCalls;
    int lightingCalls;     /* glEnable / glDisable of GL_LIGHTING that reached the fake */
    /* EG_HINT_OBJECT_LIGHT (lighting in the vertex shader): offered (answers the query), on, its 12 floats; at the
     * last drawn draw; draws to refuse while on (dropped, counted for EG_QUERY_OBJLIGHT_DROPPED) */
    int objOffered, objOn, objOnAtDraw, objRefuseNext, objDropped;
    float obj[12], objAtDraw[12];
    /* EG_HINT_FORGET_RANGE: offered (answers the query), the calls and the last range */
    int rangeOffered, rangeForgets;
    int isEnabledCalls;    /* glIsEnabled calls that reached the fake */
    int mvReads;           /* glGetFloatv(GL_MODELVIEW_MATRIX) calls that reached the fake */
    unsigned long rangeStart, rangeBytes;
    int vstride;           /* glVertexPointer's stride */
    float drawX[16];       /* the first vertices' x at the last glDrawArrays (float positions) */
} FkState;
extern FkState fk;
int fk_capOn(GLenum cap);

/* The last glTexImage2D the fake saw */
typedef struct {
    int calls;
    int level, internalformat, width, height;
    unsigned format, type;
    int hadPixels;
    int align;                /* GL_UNPACK_ALIGNMENT while the data was read */
    int pixBytes;             /* bytes copied: the size the format and type imply, at most sizeof pix */
    unsigned char pix[512];
    int subCalls, subLevel, subX, subY, subW, subH;   /* the last glTexSubImage2D */
    unsigned char subPix[16];
} FkUpload;
extern FkUpload fk_up;

int fk_cap(unsigned cap);   /* MiniGL's own state of a (non-unit) cap */
void fk_install(void);   /* makes MiniGLDispatch point at the fake table */
void fk_reset(void);     /* clears the log, the counters and the state */

#ifdef __cplusplus
}
#endif
#endif
