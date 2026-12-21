// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// Test of amiga/src/gl_minigl_emul.cpp over a recording stand-in for minigl68k's dispatch table (gl_bridge_fake.c,
// which enforces MiniGL's 4096-vertex limits). The real thunks (generated C, compiled against MiniGL's headers) sit
// between the two, so the whole bridge runs: glad pointer -> emulation -> thunk -> dispatch table -> fake.
// Built for the m68k and run under vamos (make test); needs no game data and no hardware.
#include <glad/gl.h>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>
#include "gl_bridge_fake.h"
#include "gl_minigl_emul.h"

namespace {
int g_fail = 0;
int g_checks = 0;
void check(bool ok, const char* what, long a = 0, long b = 0) {
    ++g_checks;
    if (!ok) {
        ++g_fail;
        std::printf("FAIL %s (%ld, %ld)\n", what, a, b);
    }
}
#define CHECK(c) check((c), #c)
#define CHECK2(c, a, b) check((c), #c, (long)(a), (long)(b))

// the fake keeps no matrices: a test that sets its matrices tells the bridge, as every matrix call's thunk does
extern "C" void MglBridge_TouchMatrix(void);

void fresh() {
    fk_install();
    GlMiniGL_Install();
    GlMiniGL_SetCulling(false);   // the tests below draw VBO data anywhere; culling has its own test
}

struct Block { long mode; std::vector<long> idx; };
// Begin ... End blocks from the log. A vertex is identified by its x (vertex events) or its index (ArrayElement).
std::vector<Block> blocks() {
    std::vector<Block> out;
    for (int i = 0; i < fk_n; ++i) {
        const FkEvent& e = fk_log[i];
        if (e.op == FK_BEGIN) out.push_back(Block{e.a, {}});
        else if (e.op == FK_VERTEX) out.back().idx.push_back((long)e.f[0]);
        else if (e.op == FK_ELEM) out.back().idx.push_back(e.a);
    }
    return out;
}

using Tri = std::array<long, 3>;
void stripTris(const std::vector<long>& v, std::vector<Tri>& out) {
    for (size_t j = 0; j + 2 < v.size(); ++j)
        out.push_back((j & 1) ? Tri{v[j + 1], v[j], v[j + 2]} : Tri{v[j], v[j + 1], v[j + 2]});
}
void fanTris(const std::vector<long>& v, std::vector<Tri>& out) {
    for (size_t j = 1; j + 1 < v.size(); ++j) out.push_back(Tri{v[0], v[j], v[j + 1]});
}
std::vector<long> iota(long first, long n) {
    std::vector<long> v;
    for (long i = 0; i < n; ++i) v.push_back(first + i);
    return v;
}

// ---------------------------------------------------------------------------------------------- DrawArrays
void testDrawTriangles() {
    fresh();
    glDrawArrays(GL_TRIANGLES, 5, 10002);
    long next = 5, total = 0;
    bool ordered = true, sized = true;
    for (int i = 0; i < fk_n; ++i) {
        const FkEvent& e = fk_log[i];
        if (e.op != FK_DRAW) continue;
        sized = sized && e.c <= kMglMaxVertices && e.c % 3 == 0 && e.a == GL_TRIANGLES;
        ordered = ordered && e.b == next;
        next += e.c;
        total += e.c;
    }
    CHECK(sized);
    CHECK(ordered);
    CHECK2(total == 10002, total, 0);
    CHECK2(fk_errors == 0, fk_errors, 0);
    CHECK2(fk_maxDraw <= kMglMaxVertices, fk_maxDraw, 0);   // the bridge holds to 4096, not the backend's 8192
    // A count MiniGL takes is passed on untouched
    fk_reset();
    glDrawArrays(GL_TRIANGLES, 0, 4096);
    CHECK(fk_n == 1 && fk_log[0].c == 4096 && fk_errors == 0);
}

void testDrawStrip() {
    fresh();
    glDrawArrays(GL_TRIANGLE_STRIP, 3, 9000);
    std::vector<Tri> got, want;
    bool sized = true;
    for (int i = 0; i < fk_n; ++i) {
        const FkEvent& e = fk_log[i];
        if (e.op != FK_DRAW) continue;
        sized = sized && e.c <= kMglMaxVertices && e.a == GL_TRIANGLE_STRIP;
        stripTris(iota(e.b, e.c), got);
    }
    stripTris(iota(3, 9000), want);
    CHECK(sized);
    CHECK2(got.size() == want.size(), got.size(), want.size());
    CHECK(got == want);   // same triangles, same order, same winding
    CHECK2(fk_errors == 0, fk_errors, 0);

    fk_reset();
    glDrawArrays(GL_LINE_STRIP, 0, 9000);
    std::vector<std::array<long, 2>> segs, wantSegs;
    for (int i = 0; i < fk_n; ++i)
        if (fk_log[i].op == FK_DRAW) {
            CHECK(fk_log[i].c <= kMglMaxVertices);
            for (long k = 0; k + 1 < fk_log[i].c; ++k) segs.push_back({fk_log[i].b + k, fk_log[i].b + k + 1});
        }
    for (long k = 0; k + 1 < 9000; ++k) wantSegs.push_back({k, k + 1});
    CHECK(segs == wantSegs);   // every segment once, in order
    CHECK2(fk_errors == 0, fk_errors, 0);
}

void testDrawQuadsAndFan() {
    fresh();
    glDrawArrays(GL_QUADS, 0, 9000);
    long total = 0;
    bool aligned = true;
    for (int i = 0; i < fk_n; ++i)
        if (fk_log[i].op == FK_DRAW) {
            aligned = aligned && fk_log[i].c % 4 == 0 && fk_log[i].b == total;
            total += fk_log[i].c;
        }
    CHECK(aligned);
    CHECK2(total == 9000, total, 0);

    fk_reset();
    glDrawArrays(GL_TRIANGLE_FAN, 10, 9000);
    std::vector<Tri> got, want;
    for (const Block& b : blocks()) {
        CHECK(b.idx.size() <= 4096);
        fanTris(b.idx, got);
    }
    fanTris(iota(10, 9000), want);
    CHECK(got == want);
    CHECK2(fk_errors == 0, fk_errors, 0);
}

// ---------------------------------------------------------------------------------------------- Begin / End
void sendVertices(long n, bool attributes) {
    for (long i = 0; i < n; ++i) {
        if (attributes) {
            glColor4f((float)i / 16384.0f, 0.5f, 0.25f, 1.0f);
            glTexCoord2f((float)i, (float)(i + 1));
        }
        glVertex3f((float)i, 0.0f, 0.0f);
    }
}

void testBeginQuads() {
    fresh();
    glBegin(GL_QUADS);
    sendVertices(5000, false);
    glEnd();
    const std::vector<Block> b = blocks();
    CHECK2(b.size() == 2, b.size(), 0);
    std::vector<long> all;
    bool ok = true;
    for (const Block& k : b) {
        ok = ok && k.idx.size() <= 4096 && k.idx.size() % 4 == 0 && k.mode == GL_QUADS;
        all.insert(all.end(), k.idx.begin(), k.idx.end());
    }
    CHECK(ok);
    CHECK(all == iota(0, 5000));
    CHECK2(fk_errors == 0, fk_errors, 0);
    CHECK2(fk_maxBlock <= kMglMaxVertices, fk_maxBlock, 0);
}

void testBeginTriangles() {
    fresh();
    glBegin(GL_TRIANGLES);
    sendVertices(10002, false);
    glEnd();
    std::vector<long> all;
    bool ok = true;
    for (const Block& k : blocks()) {
        ok = ok && k.idx.size() <= 4095 && k.idx.size() % 3 == 0;
        all.insert(all.end(), k.idx.begin(), k.idx.end());
    }
    CHECK(ok);
    CHECK(all == iota(0, 10002));
    CHECK2(fk_errors == 0, fk_errors, 0);
}

// Every vertex event carries the colour and texture coordinate current when it was submitted: the ones the game set
// for that vertex, replays included.
bool attributesMatch() {
    for (int i = 0; i < fk_n; ++i) {
        const FkEvent& e = fk_log[i];
        if (e.op != FK_VERTEX) continue;
        if (e.f[4] != e.f[0] || e.f[5] != e.f[0] + 1.0f) return false;
        if (e.f[3] != e.f[0] / 16384.0f) return false;
    }
    return true;
}

void testBeginStrips() {
    fresh();
    glBegin(GL_TRIANGLE_STRIP);
    sendVertices(9000, true);
    glEnd();
    std::vector<Tri> got, want;
    for (const Block& k : blocks()) {
        CHECK(k.idx.size() <= 4096);
        stripTris(k.idx, got);
    }
    stripTris(iota(0, 9000), want);
    CHECK2(got.size() == want.size(), got.size(), want.size());
    CHECK(got == want);
    CHECK(attributesMatch());
    CHECK2(fk_errors == 0, fk_errors, 0);
    CHECK2(fk_maxBlock <= kMglMaxVertices, fk_maxBlock, 0);

    // the current colour the game set last is what MiniGL holds after the End
    const float lastR = 8999.0f / 16384.0f;
    CHECK(fk.color[0] == lastR);
}

void testBeginFanAndLineStrip() {
    fresh();
    glBegin(GL_TRIANGLE_FAN);
    sendVertices(9000, true);
    glEnd();
    std::vector<Tri> got, want;
    for (const Block& k : blocks()) fanTris(k.idx, got);
    fanTris(iota(0, 9000), want);
    CHECK(got == want);
    CHECK(attributesMatch());
    CHECK2(fk_errors == 0, fk_errors, 0);

    fk_reset();
    glBegin(GL_LINE_STRIP);
    sendVertices(9000, true);
    glEnd();
    std::vector<std::array<long, 2>> segs, wantSegs;
    for (const Block& k : blocks())
        for (size_t j = 0; j + 1 < k.idx.size(); ++j) segs.push_back({k.idx[j], k.idx[j + 1]});
    for (long j = 0; j + 1 < 9000; ++j) wantSegs.push_back({j, j + 1});
    CHECK(segs == wantSegs);
    CHECK(attributesMatch());
    CHECK2(fk_errors == 0, fk_errors, 0);

    fk_reset();
    glBegin(GL_LINES);
    sendVertices(5000, false);
    glEnd();
    CHECK2(fk_errors == 0, fk_errors, 0);
    // a block that fits is not split
    fk_reset();
    glBegin(GL_TRIANGLES);
    sendVertices(300, false);
    glEnd();
    CHECK2(blocks().size() == 1, blocks().size(), 0);
}

void testVertex2s() {
    fresh();
    glBegin(GL_TRIANGLES);
    glVertex2s(3, 4);
    glVertex2f(5.0f, 6.0f);
    glEnd();
    CHECK(fk_n == 4 && fk_log[1].op == FK_VERTEX && fk_log[1].f[0] == 3 && fk_log[1].f[1] == 4 && fk_log[2].f[1] == 6);
}

// ---------------------------------------------------------------------------------------------- VBOs
void testVbo() {
    fresh();
    GLuint b[2] = {};
    glGenBuffers(2, b);
    CHECK(b[0] && b[1] && b[0] != b[1]);
    unsigned char src[72], src2[144];
    for (int i = 0; i < 72; ++i) src[i] = (unsigned char)(i + 1);
    for (int i = 0; i < 144; ++i) src2[i] = (unsigned char)(200 - i);
    glBindBuffer(GL_ARRAY_BUFFER, b[0]);
    glBufferData(GL_ARRAY_BUFFER, 72, src, GL_STATIC_DRAW);
    glVertexPointer(3, GL_FLOAT, 36, (void*)0);
    glNormalPointer(GL_FLOAT, 36, (void*)12);
    glTexCoordPointer(2, GL_FLOAT, 36, (void*)24);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    CHECK(fk.vptr && std::memcmp(fk.vptr, src, 72) == 0);
    CHECK(fk.nptr && std::memcmp(fk.nptr, src + 12, 60) == 0);
    CHECK(fk.tptr && std::memcmp(fk.tptr, src + 24, 48) == 0);
    CHECK(fk.vptr != src);   // a copy in the emulation's own memory

    // another size: the storage moves and MiniGL's pointers follow at once, before any draw
    glBindBuffer(GL_ARRAY_BUFFER, b[0]);
    glBufferData(GL_ARRAY_BUFFER, 144, src2, GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    CHECK(fk.vptr && std::memcmp(fk.vptr, src2, 144) == 0);
    CHECK(fk.nptr && std::memcmp(fk.nptr, src2 + 12, 132) == 0);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    CHECK(fk.vptr && std::memcmp(fk.vptr, src2, 144) == 0);

    // deleted while MiniGL still points into it: the storage stays valid until the array points elsewhere
    const void* keptV = fk.vptr;
    const void* keptN = fk.nptr;
    unsigned char copy[144];
    std::memcpy(copy, keptV, sizeof copy);
    glDeleteBuffers(1, &b[0]);
    GLuint again = 0;
    glGenBuffers(1, &again);
    CHECK(again == b[0]);   // names are reused
    unsigned char other[40];
    std::memset(other, 0x77, sizeof other);
    glBindBuffer(GL_ARRAY_BUFFER, again);
    glBufferData(GL_ARRAY_BUFFER, 40, other, GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    CHECK(fk.vptr == keptV && fk.nptr == keptN);          // untouched by the reuse
    CHECK(std::memcmp(keptV, copy, sizeof copy) == 0);     // and still holding the old contents
    glDrawArrays(GL_TRIANGLES, 0, 3);
    CHECK(fk.vptr == keptV && fk_errors == 0);
    glBindBuffer(GL_ARRAY_BUFFER, again);   // an array pointed at the reused name sees the new buffer
    glVertexPointer(3, GL_FLOAT, 0, (void*)8);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    CHECK(fk.vptr && ((const unsigned char*)fk.vptr)[0] == 0x77);
    glNormalPointer(GL_FLOAT, 0, copy);   // the old storage is no longer referenced: it is released (no crash)
    glTexCoordPointer(2, GL_FLOAT, 0, copy);

    // a client array again
    float client[9] = {};
    glVertexPointer(3, GL_FLOAT, 0, client);
    CHECK(fk.vptr == client);

    unsigned char back[10] = {};
    glBindBuffer(GL_ARRAY_BUFFER, again);
    glGetBufferSubData(GL_ARRAY_BUFFER, 4, 10, back);
    CHECK(back[0] == 0x77 && back[9] == 0x77);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glDeleteBuffers(2, b);   // b[0] was already freed under the same name; b[1] never filled
    GlMiniGL_Shutdown();     // everything the bridge owns goes
    fresh();                 // and the bridge installs again
    GLuint n1 = 0;
    glGenBuffers(1, &n1);
    CHECK(n1 == 1);
}

// ---------------------------------------------------------------------------------------------- attributes
void testPushPop() {
    fresh();
    GLuint t[2] = {};
    glGenTextures(2, t);
    glEnable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_TEXTURE_2D);
    glEnable(GL_STENCIL_TEST);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glAlphaFunc(GL_GREATER, 0.5f);
    glColor4f(0.1f, 0.2f, 0.3f, 0.4f);
    glBindTexture(GL_TEXTURE_2D, t[0]);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_FALSE);
    glViewport(10, 20, 300, 200);
    glPushAttrib(GL_ALL_ATTRIB_BITS);

    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_STENCIL_TEST);
    glBlendFunc(GL_ONE, GL_ONE);
    glAlphaFunc(GL_ALWAYS, 0.0f);
    glColor4f(1, 1, 1, 1);
    glBindTexture(GL_TEXTURE_2D, t[1]);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    glDepthFunc(GL_ALWAYS);
    glDepthMask(GL_TRUE);
    glViewport(0, 0, 640, 480);
    glPopAttrib();

    CHECK(glIsEnabled(GL_BLEND) && !glIsEnabled(GL_DEPTH_TEST) && glIsEnabled(GL_TEXTURE_2D));
    CHECK(glIsEnabled(GL_STENCIL_TEST));
    CHECK2(fk_badcap == 0, fk_badcap, 0);   // the stencil cap never reached MiniGL
    CHECK(fk.blendSrc == GL_SRC_ALPHA && fk.blendDst == GL_ONE_MINUS_SRC_ALPHA);
    CHECK(fk.alphaFunc == GL_GREATER && fk.alphaRef == 0.5f);
    CHECK(fk.color[0] == 0.1f && fk.color[3] == 0.4f);
    CHECK2(fk.bound[0] == t[0], fk.bound[0], t[0]);
    CHECK(fk.texEnv[0] == GL_REPLACE);
    CHECK(fk.depthFunc == GL_LEQUAL && fk.depthMask == GL_FALSE);
    CHECK(fk.viewport[0] == 10 && fk.viewport[1] == 20 && fk.viewport[2] == 300 && fk.viewport[3] == 200);
    GLint vp[4];
    glGetIntegerv(GL_VIEWPORT, vp);
    CHECK(vp[2] == 300);
    GLint tb = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &tb);
    CHECK(tb == (GLint)t[0]);

    // only the groups named in the mask come back, and pushes nest
    glPushAttrib(GL_ENABLE_BIT);
    glDisable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ZERO);
    glPushAttrib(GL_COLOR_BUFFER_BIT | GL_CURRENT_BIT);
    glEnable(GL_DEPTH_TEST);
    glBlendFunc(GL_DST_COLOR, GL_ZERO);
    glColor4f(0.9f, 0.9f, 0.9f, 0.9f);
    glPopAttrib();   // colour buffer + current: blend func and colour back to ONE/ZERO and 0.1, the enable stays
    CHECK(fk.blendSrc == GL_ONE && fk.color[0] == 0.1f);
    CHECK(glIsEnabled(GL_DEPTH_TEST));
    glPopAttrib();   // enable bit: blend back on, depth test off; blend func untouched
    CHECK(glIsEnabled(GL_BLEND) && !glIsEnabled(GL_DEPTH_TEST));
    CHECK(fk.blendSrc == GL_ONE && fk.blendDst == GL_ZERO);
    glPopAttrib();   // underflow: ignored
    CHECK2(fk_errors == 0, fk_errors, 0);
}

void testTextures() {
    fresh();
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    GLint w = -1, h = -1;
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
    CHECK(w == 0);
    static unsigned char px[64 * 32 * 4];   // static: vamos's default stack is small
    std::memset(px, 0, sizeof px);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 64, 32, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &h);
    CHECK2(w == 64 && h == 32, w, h);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);   // MiniGL: GL_CLAMP only
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);               // MiniGL: refused, so dropped
    GLint v = 0;
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, &v);
    CHECK(v == GL_LINEAR);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, &v);
    CHECK(v == GL_CLAMP_TO_EDGE);
    CHECK2(fk_errors == 0, fk_errors, 0);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 8, 8, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);   // re-specified
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
    CHECK(w == 8);
    std::memset(px, 0xAA, sizeof px);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
    CHECK(px[0] == 0 && px[8 * 8 * 4 - 1] == 0 && px[8 * 8 * 4] == 0xAA);
    glDeleteTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, 0);
    GLuint t2 = 0;
    glGenTextures(1, &t2);
    glBindTexture(GL_TEXTURE_2D, t2);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
    CHECK2(w == 0, w, t2);   // a reused name starts empty

    glActiveTexture(GL_TEXTURE1);
    GLint a = 0;
    glGetIntegerv(GL_ACTIVE_TEXTURE, &a);
    CHECK2(a == (GLint)GL_TEXTURE1 && fk.activeUnit == 1, a, fk.activeUnit);
    glBindTexture(GL_TEXTURE_2D, 77);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &a);
    CHECK(a == 77);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &a);
    CHECK2(a == (GLint)t2, a, t2);
}

// 16-bit texels as the m68k reads them (big-endian halfwords)
unsigned be16(const unsigned char* p) { return ((unsigned)p[0] << 8) | p[1]; }

// The backend's own unpacking (backend_r200/library/r200_texture.c ConvertPixel), ported: what MiniGL makes of a
// 16-bit upload. RGBA out.
void unpack565(unsigned v, int rgba[4]) {
    rgba[0] = (int)(((v >> 11) & 31) * 255 / 31);
    rgba[1] = (int)(((v >> 5) & 63) * 255 / 63);
    rgba[2] = (int)((v & 31) * 255 / 31);
    rgba[3] = 255;
}
void unpack4444(unsigned v, int rgba[4]) {   // R200 hardware is ARGB4444
    rgba[3] = (int)(((v >> 12) & 15) * 17);
    rgba[0] = (int)(((v >> 8) & 15) * 17);
    rgba[1] = (int)(((v >> 4) & 15) * 17);
    rgba[2] = (int)((v & 15) * 17);
}
bool rgbaIs(const int c[4], int r, int g, int b, int a) { return c[0] == r && c[1] == g && c[2] == b && c[3] == a; }
// the uploaded texel k, as MiniGL reads it
void uploaded4444(int k, int rgba[4]) { unpack4444(be16(fk_up.pix + 2 * k), rgba); }

void testDxt() {
    fresh();
    // DXT1: c0 = red 0xF800, c1 = green 0x07E0, c0 > c1: four colours. Row 0 picks 0,1,2,3; rows 1..3 pick 1.
    const unsigned char dxt1[8] = {0x00, 0xF8, 0xE0, 0x07, 0xE4, 0x55, 0x55, 0x55};
    unsigned char out[32];
    CHECK(GlMiniGL_DecodeDxt(0x83F0, 4, 4, dxt1, 8, out));
    CHECK2(be16(out + 0) == 0xF800, be16(out + 0), 0);   // colour 0: red
    CHECK2(be16(out + 2) == 0x07E0, be16(out + 2), 0);   // colour 1: green
    CHECK2(be16(out + 4) == 0xAAA0, be16(out + 4), 0);   // (2*red + green) / 3 = (170, 85, 0)
    CHECK2(be16(out + 6) == 0x5540, be16(out + 6), 0);   // (red + 2*green) / 3 = (85, 170, 0)
    CHECK2(be16(out + 8) == 0x07E0, be16(out + 8), 0);   // row 1: all colour 1
    CHECK(!GlMiniGL_DecodeDxt(0x83F0, 4, 4, dxt1, 7, out));   // short data
    CHECK(!GlMiniGL_DecodeDxt(0x1908, 4, 4, dxt1, 8, out));   // not a DXT token
    int c[4];
    unpack565(be16(out), c);
    CHECK(rgbaIs(c, 255, 0, 0, 255));   // MiniGL reads it as opaque red

    // through glCompressedTexImage2D: uploaded as RGB565 halfwords
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glCompressedTexImage2D(GL_TEXTURE_2D, 0, 0x83F0, 4, 4, 0, 8, dxt1);
    CHECK2(fk_up.calls == 1 && fk_up.type == kMglUnsignedShort565 && fk_up.format == GL_RGB, fk_up.calls, fk_up.type);
    CHECK(fk_up.width == 4 && fk_up.height == 4 && be16(fk_up.pix + 4) == 0xAAA0 && fk_up.pixBytes == 32);
    GLint w = 0;
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
    CHECK(w == 4);
    glCompressedTexImage2D(GL_TEXTURE_2D, 0, 0x83F0, 4, 4, 0, 4, dxt1);   // too small: nothing uploaded
    CHECK(fk_up.calls == 1);

    // DXT1 with one-bit alpha (0x83F1), c0 <= c1: three colours and transparent black. black..white, row 0: 3,2,0,1
    const unsigned char dxt1a[8] = {0x00, 0x00, 0xFF, 0xFF, 0x4B, 0x00, 0x00, 0x00};
    CHECK(GlMiniGL_DecodeDxt(0x83F1, 4, 4, dxt1a, 8, out));
    CHECK2(be16(out + 0) == 0x0000, be16(out + 0), 0);   // transparent black
    CHECK2(be16(out + 2) == 0xF777, be16(out + 2), 0);   // (0 + 255) / 2 = 127 -> 7, opaque: A=F R=7 G=7 B=7
    CHECK2(be16(out + 4) == 0xF000, be16(out + 4), 0);   // black, opaque
    CHECK2(be16(out + 6) == 0xFFFF, be16(out + 6), 0);   // white, opaque
    glCompressedTexImage2D(GL_TEXTURE_2D, 0, 0x83F1, 4, 4, 0, 8, dxt1a);
    CHECK(fk_up.type == kMglUnsignedShortArgb4444 && fk_up.format == GL_RGBA);
    uploaded4444(0, c); CHECK(rgbaIs(c, 0, 0, 0, 0));
    uploaded4444(1, c); CHECK(rgbaIs(c, 119, 119, 119, 255));
    uploaded4444(3, c); CHECK(rgbaIs(c, 255, 255, 255, 255));

    // DXT3: explicit 4-bit alpha, colour block white (always four-colour mode). Row 0 alpha nibbles 0,1,2,3.
    unsigned char dxt3[16] = {0x10, 0x32, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF, 0, 0, 0, 0};
    CHECK(GlMiniGL_DecodeDxt(0x83F2, 4, 4, dxt3, 16, out));
    for (int x = 0; x < 4; ++x) CHECK2(be16(out + 2 * x) == (((unsigned)x << 12) | 0x0FFF), be16(out + 2 * x), x);
    CHECK(GlMiniGL_DxtBytes(0x83F2, 4, 4) == 16);
    CHECK(!GlMiniGL_DecodeDxt(0x83F2, 4, 4, dxt3, 8, out));   // dxtbin.cpp supplies w*h/2 bytes for DXT3: refused

    // DXT5: alpha 255 and 0 (eight-alpha mode), 3-bit index k % 8 for texel k; colour white
    unsigned char dxt5[16] = {255, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF, 0, 0, 0, 0};
    unsigned long long bits = 0;
    for (int k = 0; k < 16; ++k) bits |= (unsigned long long)(k % 8) << (3 * k);
    for (int i = 0; i < 6; ++i) dxt5[2 + i] = (unsigned char)(bits >> (8 * i));
    static const unsigned want[8] = {15, 0, 13, 11, 9, 6, 4, 2};   // (255, 0, 218, 182, 145, 109, 72, 36) >> 4
    CHECK(GlMiniGL_DecodeDxt(0x83F3, 4, 4, dxt5, 16, out));
    bool ok = true;
    for (int k = 0; k < 16; ++k) ok = ok && be16(out + 2 * k) == ((want[k % 8] << 12) | 0x0FFF);
    CHECK(ok);
    glCompressedTexImage2D(GL_TEXTURE_2D, 0, 0x83F3, 4, 4, 0, 16, dxt5);
    uploaded4444(0, c); CHECK(rgbaIs(c, 255, 255, 255, 255));
    uploaded4444(2, c); CHECK(rgbaIs(c, 255, 255, 255, 13 * 17));
    // six-alpha mode: a0 <= a1, indices 6 and 7 are 0 and 255
    dxt5[0] = 0; dxt5[1] = 255;
    CHECK(GlMiniGL_DecodeDxt(0x83F3, 4, 4, dxt5, 16, out));
    CHECK2((be16(out + 12) >> 12) == 0 && (be16(out + 14) >> 12) == 15, be16(out + 12), be16(out + 14));

    // a size that is no multiple of 4: only the texels inside are written
    unsigned char odd[2 * 3 * 2 + 4];
    std::memset(odd, 0x5A, sizeof odd);
    CHECK(GlMiniGL_DecodeDxt(0x83F0, 2, 3, dxt1, 8, odd));
    CHECK(odd[12] == 0x5A && odd[15] == 0x5A);   // nothing written past 2*3 halfwords
    CHECK2(be16(odd + 2) == 0x07E0 && be16(odd + 4) == 0x07E0, be16(odd + 2), be16(odd + 4));
}

void testUploadFormats() {
    fresh();
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    int c[4];
    // 5551: opaque red, opaque green, white, and a transparent texel
    unsigned short in[4] = {0xF801, 0x07C1, 0xFFFF, 0x07C0};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 4, 1, 0, GL_RGBA, GL_UNSIGNED_SHORT_5_5_5_1, in);
    CHECK2(fk_up.type == kMglUnsignedShortArgb4444 && fk_up.width == 4, fk_up.type, fk_up.width);
    uploaded4444(0, c); CHECK(rgbaIs(c, 255, 0, 0, 255));
    uploaded4444(1, c); CHECK(rgbaIs(c, 0, 255, 0, 255));
    uploaded4444(2, c); CHECK(rgbaIs(c, 255, 255, 255, 255));
    uploaded4444(3, c); CHECK(rgbaIs(c, 0, 255, 0, 0));
    CHECK(in[0] == 0xF801);   // the caller's data is untouched
    unsigned short conv[2];
    GlMiniGL_Convert5551ToArgb4444(in, conv, 2);
    CHECK2(conv[0] == 0xFF00 && conv[1] == 0xF0F0, conv[0], conv[1]);

    // GL's RGBA4444 (R in the top nibble) is rotated into MiniGL's ARGB: opaque red 0xF00F stays opaque red
    unsigned short rgba[4] = {0xF00F, 0x0F0F, 0x00FF, 0x1234};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 4, 1, 0, GL_RGBA, GL_UNSIGNED_SHORT_4_4_4_4, rgba);
    CHECK(fk_up.type == kMglUnsignedShortArgb4444);
    uploaded4444(0, c); CHECK(rgbaIs(c, 255, 0, 0, 255));
    uploaded4444(1, c); CHECK(rgbaIs(c, 0, 255, 0, 255));
    uploaded4444(2, c); CHECK(rgbaIs(c, 0, 0, 255, 255));
    uploaded4444(3, c); CHECK(rgbaIs(c, 1 * 17, 2 * 17, 3 * 17, 4 * 17));
    CHECK(rgba[0] == 0xF00F);

    // 565 is MiniGL's own layout
    unsigned short p[4] = {0xF800, 0x07E0, 0x001F, 0xFFFF};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 2, 2, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, p);
    CHECK(fk_up.type == kMglUnsignedShort565 && be16(fk_up.pix) == 0xF800);
    unpack565(be16(fk_up.pix), c); CHECK(rgbaIs(c, 255, 0, 0, 255));
    unpack565(be16(fk_up.pix + 2), c); CHECK(rgbaIs(c, 0, 255, 0, 255));
    // bytes stay bytes
    unsigned char b[16] = {};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, b);
    CHECK(fk_up.type == GL_UNSIGNED_BYTE && fk_up.pixBytes == 16);

    // invalid uploads are dropped before anything is converted or published
    const int calls = fk_up.calls;
    GLint w = 0;
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
    CHECK(w == 2);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 4096, 4096, 0, GL_RGBA, GL_UNSIGNED_SHORT_5_5_5_1, in);   // over 2048
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 0, 4, 0, GL_RGBA, GL_UNSIGNED_SHORT_4_4_4_4, in);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 2, 2, 0, GL_RGB, GL_UNSIGNED_SHORT_5_5_5_1, in);          // type needs RGBA
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 2, 2, 0, GL_RGBA, GL_UNSIGNED_SHORT_5_6_5, in);          // 565 needs RGB
    CHECK(fk_up.calls == calls);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
    CHECK(w == 2);
    glCompressedTexImage2D(GL_TEXTURE_2D, 0, 0x83F1, 4096, 4096, 0, 8, in);   // over 2048, data too short
    glCompressedTexImage2D(GL_TEXTURE_2D, 0, 0x83F1, 8, 8, 0, 8, in);         // 4 blocks need 32 bytes
    CHECK(fk_up.calls == calls);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
    CHECK(w == 2);
    CHECK2(fk_errors == 0, fk_errors, 0);
}

void testTextureNames() {
    fresh();
    fk.texLimit = 5;   // MiniGL runs out after 5 names
    GLuint names[8];
    for (GLuint& n : names) n = 123;
    glGenTextures(8, names);
    CHECK2(names[4] == 5 && names[5] == 0 && names[7] == 0, names[4], names[5]);   // slots MiniGL left alone read 0
    unsigned live = 0, high = 0, fails = 0;
    GlMiniGL_TextureStats(&live, &high, &fails);
    CHECK2(live == 5 && high == 5 && fails == 3, live, fails);
    glDeleteTextures(2, names);
    CHECK2(GlMiniGL_LiveTextures() == 3, GlMiniGL_LiveTextures(), 0);
    glBindTexture(GL_TEXTURE_2D, 100);   // binding creates the name in MiniGL
    GlMiniGL_TextureStats(&live, &high, &fails);
    CHECK2(live == 4 && high == 5, live, high);
    glBindTexture(GL_TEXTURE_2D, 100);
    CHECK(GlMiniGL_LiveTextures() == 4);
    glDeleteTextures(1, names + 2);
    glDeleteTextures(1, names + 2);   // twice: counted once
    CHECK(GlMiniGL_LiveTextures() == 3);
}

// PushAttrib right after the install saves MiniGL's own values, not blanks
void testPushAtInstall() {
    fresh();
    glPushAttrib(GL_ALL_ATTRIB_BITS);
    glViewport(1, 2, 3, 4);
    glScissor(5, 6, 7, 8);
    glBlendFunc(GL_DST_COLOR, GL_ONE);
    glAlphaFunc(GL_LESS, 0.7f);
    glColor4f(0.5f, 0.5f, 0.5f, 0.5f);
    glDepthMask(GL_FALSE);
    glDepthFunc(GL_ALWAYS);
    glCullFace(GL_FRONT);
    glActiveTexture(GL_TEXTURE1);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    glActiveTexture(GL_TEXTURE0);
    glPopAttrib();
    CHECK(fk.viewport[0] == 0 && fk.viewport[2] == 640 && fk.viewport[3] == 480);
    CHECK(fk.scissor[0] == 0 && fk.scissor[2] == 640);
    CHECK(fk.blendSrc == GL_ONE && fk.blendDst == GL_ZERO);
    CHECK(fk.alphaFunc == GL_ALWAYS && fk.alphaRef == 0.0f);
    CHECK(fk.color[0] == 1.0f && fk.color[3] == 1.0f);
    CHECK(fk.depthMask == GL_TRUE && fk.depthFunc == GL_LESS && fk.cullMode == GL_BACK);
    CHECK(fk.texEnv[1] == GL_MODULATE && fk.activeUnit == 0);
    CHECK2(fk_errors == 0 && fk_badcap == 0, fk_errors, fk_badcap);
}

// Two units: nested pushes that switch units restore the right unit's binding, environment and enable, in MiniGL and
// in the shadow glGetIntegerv answers from.
void testPushUnits() {
    fresh();
    GLuint t[2] = {};
    glGenTextures(2, t);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, t[0]);
    glEnable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, t[1]);
    glEnable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, 0x2101 /* GL_DECAL */);
    glPushAttrib(GL_TEXTURE_BIT | GL_ENABLE_BIT);   // active unit 1

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, t[1]);
    glDisable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    glPushAttrib(GL_TEXTURE_BIT);   // nested, active unit 0
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, 0);
    glDisable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    glPopAttrib();   // back to unit 0, unit 1 as at the nested push
    CHECK2(fk.activeUnit == 0, fk.activeUnit, 0);
    CHECK2(fk.bound[1] == t[1] && fk.bound[0] == t[1], fk.bound[1], fk.bound[0]);
    CHECK(fk.texEnv[1] == 0x2101 && fk.texEnv[0] == GL_MODULATE);
    GLint a = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &a);
    CHECK2(a == (GLint)t[1], a, t[1]);   // the shadow of unit 0
    glPopAttrib();   // the outer: unit 0 bound t0, enabled, REPLACE; unit 1 enabled; active unit 1
    CHECK2(fk.activeUnit == 1, fk.activeUnit, 1);
    CHECK2(fk.bound[0] == t[0] && fk.bound[1] == t[1], fk.bound[0], fk.bound[1]);
    CHECK(fk.texEnv[0] == GL_REPLACE && fk.texEnv[1] == 0x2101);
    CHECK(fk.unitCap[0][0] == 1 && fk.unitCap[1][0] == 1);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &a);
    CHECK(a == (GLint)GL_TEXTURE1);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &a);
    CHECK2(a == (GLint)t[1], a, t[1]);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &a);
    CHECK2(a == (GLint)t[0], a, t[0]);
    CHECK2(fk_errors == 0 && fk_badcap == 0, fk_errors, fk_badcap);
}


// glColorMask(all FALSE) is emulated with blending; the game's blend state is what it set, at every point
void testColorMask() {
    fresh();
    glEnable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    CHECK(fk.colorMaskCalls == 0);
    CHECK(fk_cap(GL_BLEND) == 1 && fk.blendSrc == GL_ZERO && fk.blendDst == GL_ONE);   // depth written, colour kept
    CHECK(!glIsEnabled(GL_BLEND));   // the game still sees its own blend state
    glEnable(GL_BLEND);              // changed while masked: recorded, not applied
    glBlendFunc(GL_ONE, GL_ONE);
    CHECK(glIsEnabled(GL_BLEND) && fk.blendSrc == GL_ZERO && fk.blendDst == GL_ONE);
    glDisable(GL_BLEND);
    CHECK(!glIsEnabled(GL_BLEND) && fk_cap(GL_BLEND) == 1);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);   // unmask: the game's state returns
    CHECK(fk.colorMaskCalls == 1 && fk_cap(GL_BLEND) == 0 && fk.blendSrc == GL_ONE && fk.blendDst == GL_ONE);
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    glEnable(GL_BLEND);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    CHECK(fk_cap(GL_BLEND) == 1 && glIsEnabled(GL_BLEND));
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);   // twice: nothing changes
    glColorMask(GL_TRUE, GL_FALSE, GL_TRUE, GL_TRUE);      // a partial mask cannot be honoured: an unmask, dropped
    CHECK(fk.colorMaskCalls == 2 && fk_cap(GL_BLEND) == 1 && fk.blendSrc == GL_ONE);   // the partial one is not forwarded

    // the attribute stack keeps the game's view and the mask
    glDisable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glPushAttrib(GL_COLOR_BUFFER_BIT | GL_ENABLE_BIT);   // unmasked
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_DST_COLOR, GL_ZERO);
    glPopAttrib();
    CHECK(!glIsEnabled(GL_BLEND) && fk_cap(GL_BLEND) == 0);
    CHECK(fk.blendSrc == GL_SRC_ALPHA && fk.blendDst == GL_ONE_MINUS_SRC_ALPHA);
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    glEnable(GL_BLEND);
    glPushAttrib(GL_COLOR_BUFFER_BIT | GL_ENABLE_BIT);   // masked, game blend on
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDisable(GL_BLEND);
    glPopAttrib();                                       // masked again, the game's blend on again
    CHECK(glIsEnabled(GL_BLEND) && fk_cap(GL_BLEND) == 1 && fk.blendSrc == GL_ZERO && fk.blendDst == GL_ONE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    CHECK(fk_cap(GL_BLEND) == 1 && fk.blendSrc == GL_SRC_ALPHA);
    CHECK2(fk_errors == 0 && fk_badcap == 0, fk_errors, fk_badcap);
}

void testUnpackAlignment() {
    fresh();
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    // compressed: uploaded with alignment 1, then the game's 4 is back
    const unsigned char dxt1[8] = {0x00, 0xF8, 0xE0, 0x07, 0xE4, 0x55, 0x55, 0x55};
    glCompressedTexImage2D(GL_TEXTURE_2D, 0, 0x83F0, 4, 4, 0, 8, dxt1);
    CHECK2(fk_up.align == 1 && fk.unpackAlign == 4, fk_up.align, fk.unpackAlign);
    // 5551, 3 texels wide, alignment 4: source rows are 8 bytes (two padding bytes), the upload is packed
    unsigned short in[8] = {0xF801, 0x07C1, 0xFFFF, 0xDEAD, 0x07C0, 0xF801, 0x07C1, 0xBEEF};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 3, 2, 0, GL_RGBA, GL_UNSIGNED_SHORT_5_5_5_1, in);
    CHECK2(fk_up.align == 1 && fk.unpackAlign == 4, fk_up.align, fk.unpackAlign);
    int c[4];
    uploaded4444(2, c); CHECK(rgbaIs(c, 255, 255, 255, 255));
    uploaded4444(3, c); CHECK(rgbaIs(c, 0, 255, 0, 0));    // row 1 starts at texel 3, the padding skipped
    uploaded4444(4, c); CHECK(rgbaIs(c, 255, 0, 0, 255));
    uploaded4444(5, c); CHECK(rgbaIs(c, 0, 255, 0, 255));
    // alignment 1: rows are packed in the source
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    unsigned short packed[6] = {0xF801, 0x07C1, 0xFFFF, 0x07C0, 0xF801, 0x07C1};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 3, 2, 0, GL_RGBA, GL_UNSIGNED_SHORT_5_5_5_1, packed);
    uploaded4444(3, c); CHECK(rgbaIs(c, 0, 255, 0, 0));
    CHECK(fk.unpackAlign == 1);
    // 565 and bytes pass through with the game's setting untouched
    glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
    unsigned short p[4] = {0xF800, 0x07E0, 0x001F, 0xFFFF};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 2, 2, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, p);
    CHECK(fk_up.align == 2);
    CHECK2(fk_errors == 0, fk_errors, 0);
}

void testQueriesAndShutdown() {
    fresh();
    glColor4f(0.1f, 0.2f, 0.3f, 0.4f);
    GLfloat col[4];
    glGetFloatv(GL_CURRENT_COLOR, col);   // MiniGL's own answer is packed 8-bit; the game gets what it set
    CHECK(col[0] == 0.1f && col[1] == 0.2f && col[2] == 0.3f && col[3] == 0.4f);
    GLint vp[4];
    glGetIntegerv(GL_VIEWPORT, vp);       // never through the backend's glGetIntegerv, which refuses it
    CHECK(vp[2] == 640 && fk_errors == 0);
    glViewport(3, 4, 50, 60);
    glGetIntegerv(GL_VIEWPORT, vp);
    CHECK(vp[0] == 3 && vp[3] == 60 && fk_errors == 0);

    // pushes past the stack depth: the dropped ones' pops are swallowed
    glEnable(GL_BLEND);
    for (int i = 0; i < 16; ++i) glPushAttrib(GL_ENABLE_BIT);   // all with blend on
    glDisable(GL_BLEND);
    glPushAttrib(GL_ENABLE_BIT);   // 17th: dropped
    glPopAttrib();                 // its pop: nothing restored
    CHECK(!glIsEnabled(GL_BLEND));
    glPopAttrib();                 // the 16th
    CHECK(glIsEnabled(GL_BLEND));
    for (int i = 0; i < 15; ++i) glPopAttrib();

    // a name deleted while it was bound at a push is not recreated by the pop
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glPushAttrib(GL_TEXTURE_BIT);
    glDeleteTextures(1, &t);
    const unsigned live = GlMiniGL_LiveTextures();
    glPopAttrib();
    GLint b = -1;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &b);
    CHECK2(b == 0 && GlMiniGL_LiveTextures() == live, b, GlMiniGL_LiveTextures());

    // after the shutdown the GL pointers are harmless stubs, not calls into the closed library
    const int n = fk_n;
    GlMiniGL_Shutdown();
    glBegin(GL_TRIANGLES);
    glVertex3f(1, 2, 3);
    glEnd();
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    CHECK2(fk_n == n && fk.clearCalls == 0, fk_n, n);
}

void testMisc() {
    fresh();
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    CHECK(fk.clearCalls == 1 && fk.lastClearMask == (GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT));
    glClear(GL_STENCIL_BUFFER_BIT);
    CHECK(fk.clearCalls == 1);
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    CHECK(fk.colorMaskCalls == 0);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    CHECK(fk.colorMaskCalls == 1);
    glLightModeli(GL_LIGHT_MODEL_TWO_SIDE, GL_FALSE);
    CHECK(fk.lightModel[0] == (float)GL_LIGHT_MODEL_TWO_SIDE && fk.lightModel[1] == 0.0f);
    glStencilFunc(GL_ALWAYS, 1, 0xFF);
    glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
    glStencilMask(0xFF);
    glClearStencil(0);
    glEnable(GL_STENCIL_TEST);
    CHECK(fk_badcap == 0 && fk_errors == 0);
    GLint vp[4];
    glGetIntegerv(GL_VIEWPORT, vp);   // never set: MiniGL's own
    CHECK(vp[2] == 640 && vp[3] == 480);
    glMatrixMode(GL_PROJECTION);
    GLint mm = 0;
    glGetIntegerv(GL_MATRIX_MODE, &mm);
    CHECK(mm == GL_PROJECTION);
    GLint prog = 5, fbo = 5;
    glGetIntegerv(GL_CURRENT_PROGRAM, &prog);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fbo);
    CHECK(prog == 0 && fbo == 0);
    // shaders fail, framebuffers are never complete: the post effects stay off
    GLuint sh = glCreateShader(GL_FRAGMENT_SHADER);
    GLint status = 1;
    glGetShaderiv(sh, GL_COMPILE_STATUS, &status);
    CHECK(sh != 0 && status == GL_FALSE);
    glGetProgramiv(glCreateProgram(), GL_LINK_STATUS, &status);
    CHECK(status == GL_FALSE);
    CHECK(glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE);
}
}  // namespace

// ---------------------------------------------------------------------------------------------- lighting on the CPU
// GL's lighting for one directional light, colour material (ambient and diffuse), scene ambient; worked by hand.
bool near(float a, float b) { return a > b - 1.5f / 255.0f && a < b + 1.5f / 255.0f; }
const FkEvent* lastDraw() {
    for (int i = fk_n - 1; i >= 0; --i)
        if (fk_log[i].op == FK_DRAW) return &fk_log[i];
    return nullptr;
}
void litSetup(bool normalize) {
    fresh();
    GlMiniGL_SetCpuLighting(true);
    const float pos[4] = {0, 0, 1, 0}, dif[4] = {0.5f, 0.6f, 0.7f, 1}, zero[4] = {0, 0, 0, 1};
    const float amb[4] = {0.2f, 0.2f, 0.2f, 1};
    glLightfv(GL_LIGHT0, GL_POSITION, pos);
    glLightfv(GL_LIGHT0, GL_AMBIENT, zero);
    glLightfv(GL_LIGHT0, GL_DIFFUSE, dif);
    glLightModelfv(GL_LIGHT_MODEL_AMBIENT, amb);
    glColorMaterial(GL_FRONT_AND_BACK, GL_AMBIENT_AND_DIFFUSE);
    glEnable(GL_LIGHT0);
    glEnable(GL_COLOR_MATERIAL);
    if (normalize) glEnable(GL_NORMALIZE);
    glEnable(GL_LIGHTING);
    glColor4f(1.0f, 0.5f, 0.25f, 0.8f);
}

void testCpuLighting() {
    static const float pts[9] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
    static const float normals[9] = {0, 0, 2, 1, 0, 0, 0, 0, -1};   // N.L = 1 (after NORMALIZE), 0, < 0
    litSetup(true);
    CHECK(fk.lightfvCalls == 3 && fk.lightModelfvCalls == 1);   // passed on to MiniGL as well
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_NORMAL_ARRAY);
    glVertexPointer(3, GL_FLOAT, 0, pts);
    glNormalPointer(GL_FLOAT, 0, normals);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    const FkEvent* d = lastDraw();
    CHECK(d && d->f[0] == 0.0f);   // MiniGL's lighting off for the draw
    CHECK(d && d->f[1] == 1.0f);   // with a colour array
    CHECK(fk.ctype == kMglUbyteArgb && fk.normalArrayAtDraw == 0);   // MiniGL's fast fetch: ARGB, no normal array
    CHECK(fk.normalArray == 1);    // the game's normal array is back after the draw
    volatile float four = 4.0f;
    if (std::sqrt((float)four) == 2.0f)   // vamos executes the 68060's FSQRT as a move: GL_NORMALIZE is checked on hardware
        CHECK(d && near(d->f[2], 0.7f) && near(d->f[3], 0.4f) && near(d->f[4], 0.225f) && near(d->f[5], 0.8f));
    else
        std::printf("gl_bridge_test: sqrt is broken here (vamos): the GL_NORMALIZE colour is not checked\n");
    CHECK(d && near(d->f[5], 0.8f));   // alpha: the diffuse alpha, no square root involved
    const unsigned char* c = (const unsigned char*)fk.cptr;
    // MGL_UBYTE_ARGB bytes
    CHECK2(c && c[4] == 204 && c[5] == 51 && c[6] == 26 && c[7] == 13, c ? c[4] : -1, c ? c[6] : -1);   // N.L 0: ambient only
    CHECK(c && c[9] == 51 && c[10] == 26 && c[11] == 13);   // N.L < 0 counts as 0
    CHECK(fk_cap(GL_LIGHTING) == 0 && fk.colorArray == 0);   // MiniGL's lighting stays off (no toggle per draw)
    CHECK(fk.color[0] == 1.0f && fk.color[1] == 0.5f && fk.color[2] == 0.25f && fk.color[3] == 0.8f);
    CHECK(glIsEnabled(GL_LIGHTING));
    const void* first = fk.cptr;
    const int toggles = fk.lightingCalls;
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    CHECK(fk.cptr == first);   // the colour storage is kept, not reallocated per draw
    CHECK2(fk.lightingCalls == toggles, fk.lightingCalls, toggles);   // no lighting toggle around each lit draw
    {   // after a lit draw: one the bridge cannot light reaches MiniGL lit, then the game's lighting off: unlit
        const float positional[4] = {0, 0, 1, 1}, directional[4] = {0, 0, 1, 0};
        glLightfv(GL_LIGHT0, GL_POSITION, positional);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        const FkEvent* p = lastDraw();
        CHECK(p && p->f[0] == 1.0f);
        glLightfv(GL_LIGHT0, GL_POSITION, directional);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        p = lastDraw();
        CHECK(p && p->f[0] == 0.0f && p->f[1] == 1.0f);   // the bridge's again: MiniGL's lighting off, colours
        glDisable(GL_LIGHTING);
        CHECK(fk_cap(GL_LIGHTING) == 0 && !glIsEnabled(GL_LIGHTING));
        glEnable(GL_LIGHTING);
        CHECK(glIsEnabled(GL_LIGHTING));
    }
    CHECK(fk_errors == 0 && fk_badcap == 0);

    // without GL_NORMALIZE the unit-less normal (0,0,2) gives N.L = 2: clamped to 1
    litSetup(false);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_NORMAL_ARRAY);
    glVertexPointer(3, GL_FLOAT, 0, pts);
    glNormalPointer(GL_FLOAT, 0, normals);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    d = lastDraw();
    CHECK(d && near(d->f[2], 1.0f) && near(d->f[3], 0.1f + 2 * 0.3f) && near(d->f[4], 0.05f + 2 * 0.175f));

    // the light's position goes through the modelview of its glLightfv, the normal through the draw's
    litSetup(true);
    const float rotY90[16] = {0, 0, -1, 0, 0, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 1};   // (0,0,1) -> (1,0,0)
    const float pos[4] = {0, 0, 1, 0};
    std::memcpy(fk.mv, rotY90, sizeof fk.mv); MglBridge_TouchMatrix();
    glLightfv(GL_LIGHT0, GL_POSITION, pos);   // L = (1,0,0) in eye space
    static const float nz[3] = {0, 0, 1};
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_NORMAL_ARRAY);
    glVertexPointer(3, GL_FLOAT, 0, pts);
    glNormalPointer(GL_FLOAT, 0, nz);
    glDrawArrays(GL_POINTS, 0, 1);   // the draw's modelview turns (0,0,1) into (1,0,0): N.L = 1
    d = lastDraw();
    CHECK(d && near(d->f[2], 0.7f));
    const float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    std::memcpy(fk.mv, identity, sizeof fk.mv); MglBridge_TouchMatrix();
    glDrawArrays(GL_POINTS, 0, 1);   // now (0,0,1) . (1,0,0) = 0: ambient only
    d = lastDraw();
    CHECK(d && near(d->f[2], 0.2f));

    // Begin/End: MiniGL's lighting off for the block, a lit colour per vertex, both put back at End
    litSetup(true);
    const float n[3] = {0, 0, 1}, side[3] = {1, 0, 0};
    const int before = fk_n;
    glBegin(GL_TRIANGLES);
    glNormal3fv(n);
    glVertex3f(1, 0, 0);
    glNormal3fv(side);
    glVertex3f(2, 0, 0);
    glColor4f(0.0f, 1.0f, 1.0f, 1.0f);   // colour material follows a colour set inside the block
    glNormal3fv(n);
    glVertex3f(3, 0, 0);
    glEnd();
    std::vector<float> reds;
    long beginLighting = -1;
    for (int i = before; i < fk_n; ++i) {
        if (fk_log[i].op == FK_BEGIN) beginLighting = fk_log[i].b;
        if (fk_log[i].op == FK_VERTEX) reds.push_back(fk_log[i].f[3]);
    }
    CHECK(beginLighting == 0);
    CHECK2(reds.size() == 3 && near(reds[0], 0.7f) && near(reds[1], 0.2f) && near(reds[2], 0.0f), (long)reds.size(), 0);
    CHECK(fk_cap(GL_LIGHTING) == 0 && glIsEnabled(GL_LIGHTING) && fk.color[0] == 0.0f && fk.color[1] == 1.0f);

    // a positional light, and the bridge's lighting off: the draw goes to MiniGL lit, as before
    litSetup(true);
    const float positional[4] = {0, 0, 1, 1};
    glLightfv(GL_LIGHT0, GL_POSITION, positional);
    glEnableClientState(GL_VERTEX_ARRAY);
    glVertexPointer(3, GL_FLOAT, 0, pts);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    d = lastDraw();
    CHECK(d && d->f[0] == 1.0f && d->f[1] == 0.0f);
    litSetup(true);
    GlMiniGL_SetCpuLighting(false);
    glEnableClientState(GL_VERTEX_ARRAY);
    glVertexPointer(3, GL_FLOAT, 0, pts);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    d = lastDraw();
    CHECK(d && d->f[0] == 1.0f && d->f[1] == 0.0f);
    // lighting disabled by the game: nothing to do
    litSetup(true);
    glDisable(GL_LIGHTING);
    glEnableClientState(GL_VERTEX_ARRAY);
    glVertexPointer(3, GL_FLOAT, 0, pts);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    d = lastDraw();
    CHECK(d && d->f[0] == 0.0f && d->f[1] == 0.0f);
    GlMiniGL_SetCpuLighting(false);
}

// ---------------------------------------------------------------------------------------------- frustum culling
int drawsLogged() {
    int n = 0;
    for (int i = 0; i < fk_n; ++i) n += fk_log[i].op == FK_DRAW;
    return n;
}
void testCulling() {
    fresh();
    GlMiniGL_SetCulling(true);
    // identity projection and modelview: the view is the cube [-1,1]^3
    // four ranges of 12 vertices (the bridge does not cull ranges under 12): each a triangle repeated 4 times
    static const float tri[4][9] = {
        {-0.5f, -0.5f, 0, 0.5f, -0.5f, 0, 0, 0.5f, 0},   // range 0: inside
        {3, 0, 0, 4, 0, 0, 3.5f, 1, 0},                  // range 1: right of the view
        {0, 0, -5, 0.5f, 0, -5, 0, 0.5f, -6},            // range 2: beyond the far plane
        {-2, 0, 0, 2, 0, 0, 0, 0.5f, 0},                 // range 3: crosses the view (no corner inside)
    };
    static float v[4 * 36];
    for (int rg = 0; rg < 4; ++rg)
        for (int k = 0; k < 4; ++k) std::memcpy(&v[rg * 36 + k * 9], tri[rg], sizeof tri[rg]);
    GLuint vbo;
    glGenBuffers(1, &vbo);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof v, v, GL_STATIC_DRAW);
    glEnableClientState(GL_VERTEX_ARRAY);
    glVertexPointer(3, GL_FLOAT, 0, (void*)0);
    int before = drawsLogged();
    glDrawArrays(GL_TRIANGLES, 0, 12);
    CHECK(drawsLogged() == before + 1);
    glDrawArrays(GL_TRIANGLES, 12, 12);
    glDrawArrays(GL_TRIANGLES, 24, 12);
    CHECK2(drawsLogged() == before + 1, drawsLogged() - before, 0);   // both outside one plane: dropped
    glDrawArrays(GL_TRIANGLES, 36, 12);
    CHECK(drawsLogged() == before + 2);   // straddles the view: drawn
    glDrawArrays(GL_TRIANGLES, 12, 12);     // again, from the kept box: still dropped
    CHECK(drawsLogged() == before + 2);
    unsigned long drawn, culled;
    GlMiniGL_CullStats(&drawn, &culled);
    CHECK2(drawn == 2 && culled == 3, (long)drawn, (long)culled);

    // the modelview moves the outside range into view
    const float shift[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -3.5f, 0, 0, 1};
    std::memcpy(fk.mv, shift, sizeof fk.mv); MglBridge_TouchMatrix();
    glDrawArrays(GL_TRIANGLES, 12, 12);
    CHECK(drawsLogged() == before + 3);
    const float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    std::memcpy(fk.mv, identity, sizeof fk.mv); MglBridge_TouchMatrix();

    // new data in the buffer: the kept boxes are dropped and measured again
    float moved[sizeof v / sizeof v[0]];
    std::memcpy(moved, v, sizeof v);
    for (int k = 0; k < 4; ++k) std::memcpy(&moved[36 + k * 9], tri[0], sizeof tri[0]);   // range 1 now inside
    // (same size: glBufferData with the same size must still drop the kept boxes)
    glBufferData(GL_ARRAY_BUFFER, sizeof moved, moved, GL_STATIC_DRAW);
    glVertexPointer(3, GL_FLOAT, 0, (void*)0);
    glDrawArrays(GL_TRIANGLES, 12, 12);
    CHECK(drawsLogged() == before + 4);

    // client memory (no VBO) and culling off: never dropped
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glVertexPointer(3, GL_FLOAT, 0, v);
    glDrawArrays(GL_TRIANGLES, 12, 12);
    CHECK(drawsLogged() == before + 5);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof v, v, GL_STATIC_DRAW);
    glVertexPointer(3, GL_FLOAT, 0, (void*)0);
    GlMiniGL_SetCulling(false);
    glDrawArrays(GL_TRIANGLES, 12, 12);
    CHECK(drawsLogged() == before + 6);
    GlMiniGL_SetCulling(true);

    // a deleted buffer whose name comes back with other data: measured anew
    glDeleteBuffers(1, &vbo);
    GLuint again;
    glGenBuffers(1, &again);
    glBindBuffer(GL_ARRAY_BUFFER, again);
    glBufferData(GL_ARRAY_BUFFER, sizeof moved, moved, GL_STATIC_DRAW);
    glVertexPointer(3, GL_FLOAT, 0, (void*)0);
    glDrawArrays(GL_TRIANGLES, 12, 12);   // inside in the new data
    CHECK2(again == vbo && drawsLogged() == before + 7, (long)again, drawsLogged() - before);

    // perspective: a range behind the eye (clip w < 0) is dropped, one in front is drawn
    const float persp[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, -1.02f, -1, 0, 0, -0.2f, 0};   // near 0.1, far 10
    std::memcpy(fk.pr, persp, sizeof fk.pr); MglBridge_TouchMatrix();
    const float back[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 5, 1};    // object 5 units behind the eye
    const float front[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, -5, 1};  // 5 units in front
    std::memcpy(fk.mv, back, sizeof fk.mv); MglBridge_TouchMatrix();
    glDrawArrays(GL_TRIANGLES, 0, 12);
    CHECK(drawsLogged() == before + 7);
    std::memcpy(fk.mv, front, sizeof fk.mv); MglBridge_TouchMatrix();
    glDrawArrays(GL_TRIANGLES, 0, 12);
    CHECK(drawsLogged() == before + 8);
    // the matrices unchanged since: the culling's product is kept, not read again (features/minigl-rework step 5)
    const int reads = fk.mvReads;
    glDrawArrays(GL_TRIANGLES, 0, 12);
    CHECK(drawsLogged() == before + 9);
    CHECK2(fk.mvReads == reads, fk.mvReads, reads);
    std::memcpy(fk.mv, back, sizeof fk.mv); MglBridge_TouchMatrix();
    glDrawArrays(GL_TRIANGLES, 0, 12);   // a matrix call since: read again, and behind the eye now
    CHECK(drawsLogged() == before + 9);
    CHECK2(fk.mvReads == reads + 1, fk.mvReads, reads);
    const float id16[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    std::memcpy(fk.mv, id16, sizeof fk.mv); MglBridge_TouchMatrix();
    std::memcpy(fk.pr, id16, sizeof fk.pr); MglBridge_TouchMatrix();

    // ranges under 12 vertices are never tested
    glDrawArrays(GL_TRIANGLES, 12, 3);
    CHECK(drawsLogged() == before + 10);
    CHECK(fk_errors == 0);
    GlMiniGL_SetCulling(false);
}

// The texture size cap: a level 0 above it is halved (2x2 box) before MiniGL sees it, the game still reads its own
// size, mip levels and sub-images follow, and the memory count uses the size MiniGL holds.
void testTextureCap() {
    fresh();
    GlMiniGL_SetTextureCap(2);
    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    const unsigned short px[16] = {0xF800, 0xF800, 0x001F, 0x001F,
                                   0xF800, 0x0000, 0x001F, 0x001F,
                                   0x07E0, 0x07E0, 0xFFFF, 0xFFFF,
                                   0x07E0, 0x07E0, 0xFFFF, 0x0000};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 4, 4, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, px);
    CHECK2(fk_up.width == 2 && fk_up.height == 2 && fk_up.level == 0, fk_up.width, fk_up.level);
    CHECK2(fk_up.align == 1, fk_up.align, 0);   // the halved rows are tightly packed
    unsigned short out[4];
    std::memcpy(out, fk_up.pix, sizeof out);
    // red: (31+31+31+0+2)/4 = 23; the second row: green 63, and (23, 47, 23) where one texel is black
    CHECK2(out[0] == 0xB800 && out[1] == 0x001F, out[0], out[1]);
    CHECK2(out[2] == 0x07E0 && out[3] == 0xBDF7, out[2], out[3]);
    CHECK2(fk.unpackAlign == 4, fk.unpackAlign, 0);   // the game's alignment is back
    GLint w = 0;
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
    CHECK2(w == 4, w, 0);   // the game keeps its own size
    // MiniGL holds 2x2 + 1x1 at 32 bits, rows padded to 32 bytes
    CHECK2(GlMiniGL_TextureBytes(nullptr, nullptr) == 96, GlMiniGL_TextureBytes(nullptr, nullptr), 96);
    // the game's level 1 (2x2) is MiniGL's level 0 as it is; level 2 its level 1
    const unsigned short l1[4] = {1, 2, 3, 4};
    glTexImage2D(GL_TEXTURE_2D, 1, GL_RGB, 2, 2, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, l1);
    CHECK2(fk_up.level == 0 && fk_up.width == 2 && ((const unsigned short*)fk_up.pix)[3] == 4, fk_up.level, fk_up.width);
    glTexImage2D(GL_TEXTURE_2D, 2, GL_RGB, 1, 1, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, l1);
    CHECK2(fk_up.level == 1 && fk_up.width == 1, fk_up.level, fk_up.width);
    // a sub-image of level 0 at (2, 0), 2x2: MiniGL's (1, 0), 1x1, averaged
    const unsigned short sub[4] = {0x001F, 0x001F, 0x001F, 0x0000};
    glTexSubImage2D(GL_TEXTURE_2D, 0, 2, 0, 2, 2, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, sub);
    unsigned short s0;
    std::memcpy(&s0, fk_up.subPix, 2);
    CHECK2(fk_up.subX == 1 && fk_up.subY == 0 && fk_up.subW == 1 && fk_up.subH == 1, fk_up.subX, fk_up.subW);
    CHECK2(s0 == 0x0017 && fk_up.subLevel == 0, s0, fk_up.subLevel);   // blue (31*3+0+2)/4 = 23
    // 8-bit components: each byte averaged; a 4444 upload: each nibble
    const unsigned char rgba[16] = {0, 10, 20, 255, 4, 10, 20, 255, 8, 10, 20, 0, 12, 10, 21, 0};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    CHECK2(fk_up.width == 2, fk_up.width, 0);   // 2 is within the cap
    GlMiniGL_SetTextureCap(1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    CHECK2(fk_up.width == 1 && fk_up.pix[0] == 6 && fk_up.pix[1] == 10, fk_up.width, fk_up.pix[0]);
    CHECK2(fk_up.pix[2] == 20 && fk_up.pix[3] == 128, fk_up.pix[2], fk_up.pix[3]);   // (20*3+21+2)/4, (510+2)/4
    // off: the upload goes as it is
    GlMiniGL_SetTextureCap(0);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 4, 4, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, px);
    CHECK2(fk_up.width == 4 && fk_up.align == 4, fk_up.width, fk_up.align);
    glDeleteTextures(1, &tex);
    GlMiniGL_SetTextureCap(1024);
}

// Evergreen's array hints: a buffer-object draw runs under the static hint with no normal array while MiniGL's
// lighting is off (put back after); a client-memory draw never under it; new buffer data makes MiniGL forget.
void testEvergreenHints() {
    fresh();
    GlMiniGL_SetEvergreenHints(true);
    CHECK(fk.dynamicColors == 1);
    static const float v[36] = {0};
    static float client[36];
    GLuint b = 0;
    glGenBuffers(1, &b);
    glBindBuffer(GL_ARRAY_BUFFER, b);
    const int forgets = fk.forgets;
    glBufferData(GL_ARRAY_BUFFER, sizeof v, v, GL_STATIC_DRAW);
    CHECK2(fk.forgets == forgets + 1, fk.forgets, forgets);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_NORMAL_ARRAY);
    glVertexPointer(3, GL_FLOAT, 12, (void*)0);
    glNormalPointer(GL_FLOAT, 12, (void*)0);
    glDrawArrays(GL_TRIANGLES, 0, 12);
    CHECK2(fk.staticAtDraw == 1 && fk.normalArrayAtDraw == 0, fk.staticAtDraw, fk.normalArrayAtDraw);
    CHECK(fk.normalArray == 1);   // the game's normal array is back
    const int hints = fk.hintCalls;
    glDrawArrays(GL_TRIANGLES, 0, 12);
    CHECK2(fk.hintCalls == hints, fk.hintCalls, hints);   // already on: no call
    // a texcoord array in client memory: not static
    glEnableClientState(GL_TEXTURE_COORD_ARRAY);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glTexCoordPointer(2, GL_FLOAT, 0, client);
    glDrawArrays(GL_TRIANGLES, 0, 12);
    CHECK(fk.staticAtDraw == 0);
    glDisableClientState(GL_TEXTURE_COORD_ARRAY);
    // the vertex array in client memory: not static
    glVertexPointer(3, GL_FLOAT, 0, client);
    glDrawArrays(GL_TRIANGLES, 0, 12);
    CHECK(fk.staticAtDraw == 0);
    glDeleteBuffers(1, &b);
    CHECK(fk.forgets == forgets + 2);
    glDisableClientState(GL_NORMAL_ARRAY);
    glDisableClientState(GL_VERTEX_ARRAY);
    GlMiniGL_SetEvergreenHints(false);
}

// A library that forgets one range (features/minigl-rework step 1): glBufferData and glDeleteBuffers forget their
// storage's span, not every resident copy, and the static hint stays on.
void testEvergreenForgetRange() {
    fresh();
    fk.rangeOffered = 1;
    GlMiniGL_SetEvergreenHints(true);
    static const float v[36] = {0};
    GLuint b = 0;
    glGenBuffers(1, &b);
    glBindBuffer(GL_ARRAY_BUFFER, b);
    glBufferData(GL_ARRAY_BUFFER, sizeof v, v, GL_STATIC_DRAW);
    CHECK2(fk.rangeForgets == 1 && fk.forgets == 0, fk.rangeForgets, fk.forgets);
    CHECK2(fk.rangeBytes == sizeof v, fk.rangeBytes, sizeof v);
    const unsigned long first = fk.rangeStart;
    CHECK(first != 0);
    glEnableClientState(GL_VERTEX_ARRAY);
    glVertexPointer(3, GL_FLOAT, 12, (void*)0);
    glDrawArrays(GL_TRIANGLES, 0, 12);
    CHECK(fk.staticAtDraw == 1);
    // the same size again: the same storage, rewritten
    glBufferData(GL_ARRAY_BUFFER, sizeof v, v, GL_STATIC_DRAW);
    CHECK2(fk.rangeForgets == 2 && fk.rangeStart == first, fk.rangeForgets, fk.rangeStart);
    const int hints = fk.hintCalls;
    glDrawArrays(GL_TRIANGLES, 0, 12);
    CHECK(fk.staticAtDraw == 1);
    CHECK2(fk.hintCalls == hints, fk.hintCalls, hints);   // the static hint stayed on
    // another size: the old storage (freed) and then the new storage's span
    glBufferData(GL_ARRAY_BUFFER, 2 * sizeof v, nullptr, GL_STATIC_DRAW);
    CHECK2(fk.rangeForgets == 4 && fk.rangeBytes == 2 * sizeof v, fk.rangeForgets, fk.rangeBytes);
    const unsigned long second = fk.rangeStart;
    // deleted while the vertex array points into it: forgotten at the delete, and again when the orphan is freed
    glDeleteBuffers(1, &b);
    CHECK2(fk.rangeForgets == 5 && fk.rangeStart == second && fk.rangeBytes == 2 * sizeof v, fk.rangeForgets,
           fk.rangeStart);
    static float client[36];
    glVertexPointer(3, GL_FLOAT, 0, client);   // the orphan is no longer pointed into
    CHECK2(fk.rangeForgets == 6 && fk.rangeStart == second, fk.rangeForgets, fk.rangeStart);
    glDisableClientState(GL_VERTEX_ARRAY);
    CHECK(fk.forgets == 0);
    // hints off and on again with an older library: the probe is made again, and GL_FASTEST is back
    GlMiniGL_SetEvergreenHints(false);
    fk.rangeOffered = 0;
    GlMiniGL_SetEvergreenHints(true);
    glGenBuffers(1, &b);
    glBindBuffer(GL_ARRAY_BUFFER, b);
    glBufferData(GL_ARRAY_BUFFER, sizeof v, v, GL_STATIC_DRAW);
    CHECK2(fk.forgets == 1 && fk.rangeForgets == 6, fk.forgets, fk.rangeForgets);
    glDeleteBuffers(1, &b);
    GlMiniGL_SetEvergreenHints(false);
}

// The caps asked about at every lit draw (lights, GL_NORMALIZE, ...) are answered from the bridge's own copy once
// set or read (features/minigl-rework step 2): no MiniGL query, and the answers follow glEnable, glDisable and
// glPopAttrib.
void testCapShadow() {
    fresh();
    glEnable(GL_NORMALIZE);
    glDisable(GL_LIGHT1);
    const int calls = fk.isEnabledCalls;
    for (int i = 0; i < 5; ++i) {
        CHECK(glIsEnabled(GL_NORMALIZE));
        CHECK(!glIsEnabled(GL_LIGHT1));
    }
    CHECK2(fk.isEnabledCalls == calls, fk.isEnabledCalls, calls);
    CHECK(glIsEnabled(GL_LIGHT2) == (fk_capOn(GL_LIGHT2) != 0));   // unknown: read once
    const int once = fk.isEnabledCalls;
    CHECK(once == calls + 1);
    (void)glIsEnabled(GL_LIGHT2);
    CHECK(fk.isEnabledCalls == once);
    glPushAttrib(GL_ENABLE_BIT);
    glDisable(GL_NORMALIZE);
    CHECK(!glIsEnabled(GL_NORMALIZE));
    CHECK(fk_capOn(GL_NORMALIZE) == 0);
    glPopAttrib();
    CHECK(glIsEnabled(GL_NORMALIZE));
    CHECK(fk_capOn(GL_NORMALIZE) != 0);   // MiniGL's follows
    glDisable(GL_NORMALIZE);
}

// Lit colours kept per buffer range: the same lighting is not computed again, a turned camera (rotation of the
// modelview, the light set in the same frame) keeps them, new light colours or new buffer data light again, and the
// kept colours equal what lighting every draw gives.
// Lighting in the vertex shader (features/gpu-vertex-work step 1): the light goes to the driver as K, A, D; MiniGL's
// lighting is off and no colour array is sent. A refused draw, non-unit normals under GL_NORMALIZE, a fan, or the
// switch off: the CPU path (a colour array).
void testGpuLighting() {
    fresh();
    GlMiniGL_SetCpuLighting(true);
    fk.objOffered = 1;
    GlMiniGL_SetEvergreenHints(true);
    CHECK(GlMiniGL_GpuLighting());
    static float vb[12 * 6], vb2[12 * 6];
    for (int i = 0; i < 12; ++i) {
        float* v = vb + i * 6;
        v[0] = (float)i; v[1] = 0; v[2] = -5;
        v[3] = i & 1 ? 1.0f : 0.0f; v[4] = 0; v[5] = i & 1 ? 0.0f : 1.0f;
        float* w = vb2 + i * 6;
        for (int k = 0; k < 6; ++k) w[k] = k < 3 ? v[k] : 2.0f * v[k];   // normals of length 2
    }
    GLuint b[2] = {0, 0};
    glGenBuffers(2, b);
    glBindBuffer(GL_ARRAY_BUFFER, b[1]);
    glBufferData(GL_ARRAY_BUFFER, sizeof vb2, vb2, GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, b[0]);
    glBufferData(GL_ARRAY_BUFFER, sizeof vb, vb, GL_STATIC_DRAW);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_NORMAL_ARRAY);
    glVertexPointer(3, GL_FLOAT, 24, (void*)0);
    glNormalPointer(GL_FLOAT, 24, (void*)12);
    const float dif[4] = {0.6f, 0.6f, 0.6f, 1}, amb[4] = {0.1f, 0.1f, 0.1f, 1}, sun[4] = {0, 0, 1, 0};
    glLightfv(GL_LIGHT0, GL_DIFFUSE, dif);
    glLightModelfv(GL_LIGHT_MODEL_AMBIENT, amb);
    glLightfv(GL_LIGHT0, GL_POSITION, sun);
    glEnable(GL_LIGHT0);
    glEnable(GL_LIGHTING);
    glColor4f(1, 1, 1, 1);
    glDrawArrays(GL_TRIANGLES, 0, 12);
    const FkEvent* d = lastDraw();
    CHECK(d && d->c == 12 && d->f[0] == 0.0f && d->f[1] == 0.0f);   // MiniGL's lighting off, no colour array
    CHECK(fk.objOnAtDraw && !fk.objOn && fk.normalArrayAtDraw);     // on for the draw only, normals kept
    // no colour material: ca 0.2, cd 0.8 (GL's defaults). K = +z; A = 0.1 * 0.2; D = 0.6 * 0.8; alpha 1
    const float* o = fk.objAtDraw;
    CHECK(near(o[0], 0) && near(o[1], 0) && near(o[2], 1) && o[3] == 0);
    CHECK(near(o[4], 0.02f) && near(o[5], 0.02f) && near(o[6], 0.02f) && near(o[7], 1));
    CHECK(near(o[8], 0.48f) && near(o[9], 0.48f) && near(o[10], 0.48f) && o[11] == 0);
    // refused by the driver: lit on the CPU instead (a colour array), once
    fk.objRefuseNext = 1;
    fk_n = 0;
    glDrawArrays(GL_TRIANGLES, 0, 12);
    d = lastDraw();
    int draws = 0;
    for (int i = 0; i < fk_n; ++i) draws += fk_log[i].op == FK_DRAW;
    CHECK2(draws == 1 && d && d->f[1] == 1.0f && !fk.objOnAtDraw, draws, d ? (long)d->f[1] : -1);
    // GL_NORMALIZE (normals of length 2): the shader, asked to normalise (K.w = 1); K itself as for unit normals
    glEnable(GL_NORMALIZE);
    glBindBuffer(GL_ARRAY_BUFFER, b[1]);
    glVertexPointer(3, GL_FLOAT, 24, (void*)0);
    glNormalPointer(GL_FLOAT, 24, (void*)12);
    glDrawArrays(GL_TRIANGLES, 0, 12);
    CHECK(fk.objOnAtDraw && fk.objAtDraw[3] == 1.0f && near(fk.objAtDraw[2], 1));
    glDisable(GL_NORMALIZE);
    glBindBuffer(GL_ARRAY_BUFFER, b[0]);
    glVertexPointer(3, GL_FLOAT, 24, (void*)0);
    glNormalPointer(GL_FLOAT, 24, (void*)12);
    // past MiniGL's 4096 vertices: one shader draw per whole-triangle chunk
    {
        static float big[4200 * 6];
        for (int i = 0; i < 4200; ++i) { big[i * 6 + 5] = 1.0f; big[i * 6] = (float)(i % 7); }
        GLuint bb = 0;
        glGenBuffers(1, &bb);
        glBindBuffer(GL_ARRAY_BUFFER, bb);
        glBufferData(GL_ARRAY_BUFFER, sizeof big, big, GL_STATIC_DRAW);
        glVertexPointer(3, GL_FLOAT, 24, (void*)0);
        glNormalPointer(GL_FLOAT, 24, (void*)12);
        fk_n = 0;
        glDrawArrays(GL_TRIANGLES, 0, 4200);
        int n = 0, sum = 0;
        for (int i = 0; i < fk_n; ++i)
            if (fk_log[i].op == FK_DRAW) { ++n; sum += (int)fk_log[i].c; }
        CHECK2(n == 2 && sum == 4200 && fk.objOnAtDraw, n, sum);
        glDeleteBuffers(1, &bb);
        glBindBuffer(GL_ARRAY_BUFFER, b[0]);
        glVertexPointer(3, GL_FLOAT, 24, (void*)0);
        glNormalPointer(GL_FLOAT, 24, (void*)12);
    }
    // a fan (drawn in chunks through glArrayElement past 4096): the CPU
    glDrawArrays(GL_TRIANGLE_FAN, 0, 12);
    CHECK(!fk.objOnAtDraw);
    // switched off (CTW_GPULIGHT=0)
    GlMiniGL_SetGpuLighting(false);
    glDrawArrays(GL_TRIANGLES, 0, 12);
    CHECK(!fk.objOnAtDraw && !GlMiniGL_GpuLighting());
    // an older library (no answer to the query): never offered
    fresh();
    GlMiniGL_SetEvergreenHints(true);
    CHECK(!GlMiniGL_GpuLighting());
    glDeleteBuffers(2, b);
}

void testLitCache() {
    fresh();
    GlMiniGL_SetCpuLighting(true);
    // 12 vertices: positions anywhere, normals along +z and +x
    static float vb[12 * 6];
    for (int i = 0; i < 12; ++i) {
        float* v = vb + i * 6;
        v[0] = (float)i; v[1] = 0; v[2] = -5;
        v[3] = i & 1 ? 1.0f : 0.0f; v[4] = 0; v[5] = i & 1 ? 0.0f : 1.0f;
    }
    GLuint b = 0;
    glGenBuffers(1, &b);
    glBindBuffer(GL_ARRAY_BUFFER, b);
    glBufferData(GL_ARRAY_BUFFER, sizeof vb, vb, GL_STATIC_DRAW);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_NORMAL_ARRAY);
    glVertexPointer(3, GL_FLOAT, 24, (void*)0);
    glNormalPointer(GL_FLOAT, 24, (void*)12);
    const float dif[4] = {0.6f, 0.6f, 0.6f, 1}, amb[4] = {0.1f, 0.1f, 0.1f, 1}, sun[4] = {0, 0, 1, 0};
    // the fake has no matrix stack: its modelview is set directly (what MiniGL answers to GL_MODELVIEW_MATRIX)
    auto setMv = [](const float* m) { std::memcpy(fk.mv, m, sizeof fk.mv); MglBridge_TouchMatrix(); };
    static const float ident[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    static const float roty90[16] = {0, 0, -1, 0, 0, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 1};   // about y, column-major
    static const float scaley[16] = {1, 0, 0, 0, 0, 2, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    setMv(ident);
    glLightfv(GL_LIGHT0, GL_DIFFUSE, dif);
    glLightModelfv(GL_LIGHT_MODEL_AMBIENT, amb);
    glLightfv(GL_LIGHT0, GL_POSITION, sun);
    glEnable(GL_LIGHT0);
    glEnable(GL_LIGHTING);
    glColor4f(1, 1, 1, 1);
    unsigned long reused, relit;
    GlMiniGL_LitStats(&reused, &relit);
    glDrawArrays(GL_TRIANGLES, 0, 12);
    GlMiniGL_LitStats(&reused, &relit);
    CHECK2(reused == 0 && relit == 1, reused, relit);
    const unsigned char* c = (const unsigned char*)fk.cptr;
    // +z normal: ambient 0.1*0.2 + diffuse 0.6*0.8 = 0.5 -> 128; +x normal: 0.02 -> 5; A R G B
    CHECK2(c && c[0] == 255 && c[1] == 128 && c[4 + 1] == 5, c ? c[1] : -1, c ? c[5] : -1);
    glDrawArrays(GL_TRIANGLES, 0, 12);
    GlMiniGL_LitStats(&reused, &relit);
    CHECK2(reused == 1 && relit == 0, reused, relit);
    // the camera turns 90 degrees about y and the light is set again under it: the same colours, kept
    setMv(roty90);
    glLightfv(GL_LIGHT0, GL_POSITION, sun);
    glDrawArrays(GL_TRIANGLES, 0, 12);
    GlMiniGL_LitStats(&reused, &relit);
    CHECK2(reused == 1 && relit == 0, reused, relit);
    c = (const unsigned char*)fk.cptr;
    CHECK2(c && c[1] == 128 && c[5] == 5, c ? c[1] : -1, c ? c[5] : -1);
    // the light alone turns (not the camera): lit again, now the +x normal faces it
    const float side[4] = {1, 0, 0, 0};
    setMv(ident);
    glLightfv(GL_LIGHT0, GL_POSITION, side);
    glDrawArrays(GL_TRIANGLES, 0, 12);
    GlMiniGL_LitStats(&reused, &relit);
    CHECK2(reused == 0 && relit == 1, reused, relit);
    c = (const unsigned char*)fk.cptr;
    CHECK2(c && c[1] == 5 && c[5] == 128, c ? c[1] : -1, c ? c[5] : -1);
    // new light colours: lit again
    const float dif2[4] = {0.3f, 0.3f, 0.3f, 1};
    glLightfv(GL_LIGHT0, GL_DIFFUSE, dif2);
    glDrawArrays(GL_TRIANGLES, 0, 12);
    GlMiniGL_LitStats(&reused, &relit);
    CHECK2(relit == 1, reused, relit);
    // new buffer data: lit again
    glBufferData(GL_ARRAY_BUFFER, sizeof vb, vb, GL_STATIC_DRAW);
    glDrawArrays(GL_TRIANGLES, 0, 12);
    GlMiniGL_LitStats(&reused, &relit);
    CHECK2(relit == 1, reused, relit);
    // overlapping ranges: A [0, 6) lit, B [0, 12) lit under another light (it rewrites A's vertices), A again under
    // A's light: lit again, not served with B's colours
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glLightfv(GL_LIGHT0, GL_POSITION, sun);
    glDrawArrays(GL_TRIANGLES, 0, 12);
    glLightfv(GL_LIGHT0, GL_POSITION, side);
    GlMiniGL_LitStats(&reused, &relit);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    GlMiniGL_LitStats(&reused, &relit);
    CHECK2(reused == 0 && relit == 1, reused, relit);
    c = (const unsigned char*)fk.cptr;
    CHECK2(c && c[1] == 5 && c[5] == 66, c ? c[1] : -1, c ? c[5] : -1);   // 0.02 ambient; +x: 0.02 + 0.3 * 0.8
    // two disjoint ranges of the buffer under different material colours (colour material): each keeps its colours
    glEnable(GL_COLOR_MATERIAL);
    for (int frame = 0; frame < 2; ++frame) {
        GlMiniGL_LitStats(&reused, &relit);
        glColor4f(1, 0, 0, 1);
        glDrawArrays(GL_TRIANGLES, 0, 6);
        glColor4f(0, 1, 0, 1);
        glDrawArrays(GL_TRIANGLES, 6, 6);
        GlMiniGL_LitStats(&reused, &relit);
        if (frame == 1) CHECK2(reused == 2 && relit == 0, reused, relit);
    }
    glDisable(GL_COLOR_MATERIAL);
    glColor4f(1, 1, 1, 1);
    // a non-uniform scale: not kept (lit every draw, the colour array is the shared one)
    setMv(scaley);
    glDrawArrays(GL_TRIANGLES, 0, 12);
    glDrawArrays(GL_TRIANGLES, 0, 12);
    GlMiniGL_LitStats(&reused, &relit);
    CHECK2(reused == 0 && relit == 0, reused, relit);
    glDeleteBuffers(1, &b);
    glDisable(GL_LIGHTING);
    glDisableClientState(GL_NORMAL_ARRAY);
    glDisableClientState(GL_VERTEX_ARRAY);
    GlMiniGL_SetCpuLighting(false);
}

// Evergreen: an unlit (or CPU-lit) Begin/End block of a triangle or quad mode reaches MiniGL as one glDrawArrays
// of an interleaved array with ARGB colours; the game's arrays and the current colour are put back. A block that
// needs MiniGL's own lighting, or a line mode, stays per vertex.
void testImmediateBatch() {
    fresh();
    GlMiniGL_SetEvergreenHints(true);
    static float gameVerts[9];
    glEnableClientState(GL_VERTEX_ARRAY);
    glVertexPointer(3, GL_FLOAT, 0, gameVerts);
    fk_reset();
    glColor4f(1.0f, 0.5f, 0.0f, 1.0f);
    glBegin(GL_TRIANGLES);
    glTexCoord2f(0.25f, 0.75f);
    glVertex3f(1, 2, 3);
    glColor4f(0.0f, 0.0f, 1.0f, 0.5f);
    glVertex3f(4, 5, 6);
    glVertex3f(7, 8, 9);
    glEnd();
    int vertexEvents = 0, begins = 0;
    for (int i = 0; i < fk_n; ++i) {
        vertexEvents += fk_log[i].op == FK_VERTEX;
        begins += fk_log[i].op == FK_BEGIN;
    }
    CHECK2(vertexEvents == 0 && begins == 0, vertexEvents, begins);
    const FkEvent* d = lastDraw();
    CHECK(d && d->a == GL_TRIANGLES && d->b == 0 && d->c == 3);
    CHECK(d && d->f[1] == 1.0f && near(d->f[2], 1.0f) && near(d->f[3], 0.5f) && near(d->f[4], 0.0f));   // vertex 0
    CHECK(fk.ctype == kMglUbyteArgb && fk.colorArray == 0);   // ARGB at the draw, off after
    CHECK(fk.vptr == gameVerts);   // the game's vertex array is back
    CHECK(fk.color[2] == 1.0f && fk.color[3] == 0.5f);   // the current colour is the last one set
    // inside a batched block the attributes stay in the bridge; MiniGL gets the last ones once, at glEnd
    fk_reset();
    glBegin(GL_TRIANGLES);
    const float n0[3] = {0, 0, 1}, n1[3] = {0, 1, 0};
    glNormal3fv(n0); glTexCoord2f(0.1f, 0.2f); glColor4f(0.2f, 0.4f, 0.6f, 1.0f); glVertex3f(0, 0, 0);
    glNormal3fv(n1); glTexCoord2f(0.3f, 0.4f); glVertex3f(1, 0, 0);
    glTexCoord2f(0.5f, 0.6f); glVertex3f(0, 1, 0);
    CHECK2(fk.attrCalls == 0, fk.attrCalls, 0);
    glEnd();
    CHECK(fk.tc[0] == 0.5f && fk.tc[1] == 0.6f && fk.normal[1] == 1.0f && fk.color[1] == 0.4f);
    CHECK2(fk.attrCalls == 3, fk.attrCalls, 0);   // texcoord, normal, colour
    {
        const FkEvent* b = lastDraw();   // the block is still drawn, as one 3-vertex array
        CHECK(b && b->c == 3);
    }
    // a line strip stays per vertex
    fk_reset();
    glBegin(GL_LINE_STRIP);
    glVertex3f(0, 0, 0);
    glVertex3f(1, 1, 1);
    glEnd();
    begins = 0;
    for (int i = 0; i < fk_n; ++i) begins += fk_log[i].op == FK_BEGIN;
    CHECK(begins == 1 && lastDraw() == nullptr);
    // MiniGL's own lighting (not computed here): per vertex
    fk_reset();   // (clears the fake's caps too: lighting is enabled after it)
    glEnable(GL_LIGHTING);
    glBegin(GL_TRIANGLES);
    glVertex3f(0, 0, 0); glVertex3f(1, 0, 0); glVertex3f(0, 1, 0);
    glEnd();
    begins = 0;
    for (int i = 0; i < fk_n; ++i) begins += fk_log[i].op == FK_BEGIN;
    CHECK(begins == 1);
    glDisable(GL_LIGHTING);
    glDisableClientState(GL_VERTEX_ARRAY);
    GlMiniGL_SetEvergreenHints(false);
}

// Merging (features/render-perf step 6): consecutive batched blocks with nothing between them that reaches MiniGL are
// one MiniGL draw; the state switched around them is deferred and applied before anything else reaches MiniGL.
static int drawsSince(int from, int* verts = nullptr) {
    int n = 0, v = 0;
    for (int i = from; i < fk_n; ++i)
        if (fk_log[i].op == FK_DRAW) { ++n; v += (int)fk_log[i].c; }
    if (verts) *verts = v;
    return n;
}
static void fontString(GLuint tex, float x) {   // as BitmapFont::draw: state, a quad block, texturing off
    float base[4];
    glGetFloatv(GL_CURRENT_COLOR, base);
    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, tex);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glBegin(GL_QUADS);
    glColor4f(1, 1, 1, 1);
    glTexCoord2f(0, 0); glVertex2f(x, 0);
    glTexCoord2f(1, 0); glVertex2f(x + 1, 0);
    glTexCoord2f(1, 1); glVertex2f(x + 1, 1);
    glTexCoord2f(0, 1); glVertex2f(x, 1);
    glEnd();
    glDisable(GL_TEXTURE_2D);
    glColor4f(base[0], base[1], base[2], base[3]);
}
void testBlockMerging() {
    fresh();
    GlMiniGL_SetEvergreenHints(true);
    GlMiniGL_SetBlockMerging(true);
    GLuint tex[2];
    glGenTextures(2, tex);
    fk_reset();
    int start = fk_n, verts = 0;
    glColor4f(0.5f, 0.25f, 1, 1);
    fontString(tex[0], 0);
    fontString(tex[0], 2);
    CHECK2(drawsSince(start) == 0, drawsSince(start), 0);   // both held back
    float cur[4];
    glGetFloatv(GL_CURRENT_COLOR, cur);
    CHECK(cur[0] == 0.5f && cur[1] == 0.25f);   // the game's colour, though MiniGL's is not sent yet
    CHECK(!glIsEnabled(GL_TEXTURE_2D) && glIsEnabled(GL_BLEND));   // the wanted state
    GlMiniGL_Sync();
    CHECK2(drawsSince(start, &verts) == 1 && verts == 8, drawsSince(start), verts);   // one draw, both quads
    CHECK(fk.unitCap[0][0] == 0 && fk_cap(GL_BLEND) == 1 && fk.bound[0] == tex[0]);   // then applied
    CHECK(fk.color[0] == 0.5f && fk.color[1] == 0.25f);   // the colour put back after the draw
    // a matrix call between them: drawn before it
    start = fk_n;
    fontString(tex[0], 0);
    glTranslatef(1, 0, 0);
    fontString(tex[0], 2);
    GlMiniGL_Sync();
    CHECK2(drawsSince(start) == 2, drawsSince(start), 0);
    // another texture: two draws, the second with it bound
    start = fk_n;
    fontString(tex[0], 0);
    fontString(tex[1], 2);
    CHECK2(drawsSince(start) == 1, drawsSince(start), 0);   // the first drawn when the binding had to change
    GlMiniGL_Sync();
    CHECK(drawsSince(start) == 2 && fk.bound[0] == tex[1]);
    // merged blocks over 4096 vertices: cut at whole quads, in order
    start = fk_n;
    for (int b = 0; b < 2; ++b) {
        glBegin(GL_QUADS);
        for (int q = 0; q < 600; ++q) {   // 2400 vertices a block
            glVertex2f((float)q, 0); glVertex2f((float)q + 1, 0); glVertex2f((float)q + 1, 1); glVertex2f((float)q, 1);
        }
        glEnd();
    }
    GlMiniGL_Sync();
    CHECK2(drawsSince(start, &verts) == 2 && verts == 4800, drawsSince(start), verts);
    // a short block (5 vertices of triangles) keeps its tail out of the next one
    start = fk_n;
    glBegin(GL_TRIANGLES);
    for (int k = 0; k < 5; ++k) glVertex2f((float)k, 0);
    glEnd();
    glBegin(GL_TRIANGLES);
    glVertex2f(100, 0); glVertex2f(101, 0); glVertex2f(100, 1);
    glEnd();
    GlMiniGL_Sync();
    CHECK2(drawsSince(start, &verts) == 1 && verts == 6, drawsSince(start), verts);
    {
        const FkEvent* d = lastDraw();   // the second triangle starts at x = 100 (its colour slot holds the vertex's)
        CHECK(d != nullptr);
    }
    // a strip and a fan (the sprites' quads): triangles, in their order and winding, last vertex kept; one draw
    start = fk_n;
    glBegin(GL_TRIANGLE_STRIP);
    for (int k = 0; k < 4; ++k) glVertex2f((float)k, 0);   // x = 0 1 2 3
    glEnd();
    glBegin(GL_TRIANGLE_FAN);
    for (int k = 0; k < 4; ++k) glVertex2f((float)(10 + k), 0);   // x = 10 11 12 13
    glEnd();
    CHECK2(drawsSince(start) == 0, drawsSince(start), 0);   // held back, the fan joined the strip
    GlMiniGL_Sync();
    CHECK2(drawsSince(start, &verts) == 1 && verts == 12, drawsSince(start), verts);
    {
        const FkEvent* d = lastDraw();
        CHECK2(d != nullptr && d->a == GL_TRIANGLES, d ? d->a : -1, 0);
        const float want[12] = {0, 1, 2, 2, 1, 3, 10, 11, 12, 10, 12, 13};
        bool same = true;
        for (int k = 0; k < 12; ++k) same &= fk.drawX[k] == want[k];
        CHECK(same);
    }
    // glColor4ub's bytes reach the batched vertices unchanged, and the float colour is i / 255
    for (int v = 0; v < 256; ++v) {   // (every byte; 3ub and 4ubv on some)
        start = fk_n;
        const GLubyte c4[4] = {(GLubyte)v, (GLubyte)(255 - v), (GLubyte)v, (GLubyte)(v ^ 0x55)};
        if (v % 3 == 1) glColor4ubv(c4);
        else glColor4ub(c4[0], c4[1], c4[2], c4[3]);
        float cf[4];
        glGetFloatv(GL_CURRENT_COLOR, cf);
        CHECK(cf[0] == v / 255.0f && cf[1] == (255 - v) / 255.0f && cf[3] == (v ^ 0x55) / 255.0f);
        glBegin(GL_TRIANGLES);
        glVertex2f(0, 0); glVertex2f(1, 0); glVertex2f(0, 1);
        glEnd();
        GlMiniGL_Sync();
        const FkEvent* d = lastDraw();
        CHECK2(d && d->f[1] == 1.f && d->f[2] == v / 255.0f && d->f[3] == (255 - v) / 255.0f &&
               d->f[4] == v / 255.0f && d->f[5] == (v ^ 0x55) / 255.0f, v, 0);
    }
    glColor3ub(1, 2, 254);   // (alpha 255)
    glBegin(GL_TRIANGLES);
    glVertex2f(0, 0); glVertex2f(1, 0); glVertex2f(0, 1);
    glEnd();
    GlMiniGL_Sync();
    {
        const FkEvent* d = lastDraw();
        CHECK(d && d->f[2] == 1 / 255.0f && d->f[3] == 2 / 255.0f && d->f[4] == 254 / 255.0f && d->f[5] == 1.f);
    }
    // a strip, then quads: not joined (a quad's triangles would differ under flat shading)
    start = fk_n;
    glBegin(GL_TRIANGLE_STRIP);
    for (int k = 0; k < 4; ++k) glVertex2f((float)k, 0);
    glEnd();
    glBegin(GL_QUADS);
    for (int k = 0; k < 4; ++k) glVertex2f((float)k, 1);
    glEnd();
    GlMiniGL_Sync();
    CHECK2(drawsSince(start) == 2, drawsSince(start), 0);
    // the attribute stack restores a deferred switch
    glEnable(GL_TEXTURE_2D);
    glPushAttrib(GL_ENABLE_BIT);
    glDisable(GL_TEXTURE_2D);
    CHECK(!glIsEnabled(GL_TEXTURE_2D));
    glPopAttrib();
    CHECK(glIsEnabled(GL_TEXTURE_2D));
    GlMiniGL_Sync();
    CHECK(fk.unitCap[0][0] == 1);
    CHECK(fk_errors == 0 && fk_badcap == 0);
    GlMiniGL_SetBlockMerging(false);
    GlMiniGL_SetEvergreenHints(false);
}

int main() {
    testDrawTriangles();
    testDrawStrip();
    testDrawQuadsAndFan();
    testBeginQuads();
    testBeginTriangles();
    testBeginStrips();
    testBeginFanAndLineStrip();
    testVertex2s();
    testVbo();
    testPushPop();
    testPushAtInstall();
    testPushUnits();
    testTextureNames();
    testTextures();
    testDxt();
    testUploadFormats();
    testColorMask();
    testUnpackAlignment();
    testQueriesAndShutdown();
    testMisc();
    testCpuLighting();
    testCulling();
    testTextureCap();
    testEvergreenHints();
    testEvergreenForgetRange();
    testCapShadow();
    testLitCache();
    testImmediateBatch();
    testBlockMerging();
    testGpuLighting();
    std::printf("gl_bridge_test: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
