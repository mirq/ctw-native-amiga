// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// Real-hardware benchmark of the world renderer's draw through the GL bridge and minigl68k: a VBO of interleaved
// vertices (position, normal, UV: WorldVertex's 32-byte layout), GL_LIGHT0, a texture, the depth test, GL_TRIANGLES.
// Prints the time per glDrawArrays and per vertex. Variants through environment variables:
//   DB_VERTS (per draw, default 3000), DB_DRAWS (per frame, default 15), DB_FRAMES (default 10),
//   DB_LIGHT 0/1 (default 1), DB_TEX 0/1 (default 1), DB_NORMALS 0/1 (default 1),
//   DB_TEXTURES (textures bound in turn, one per draw, default 1), DB_TOGGLE 0/1 (GL_CULL_FACE on/off in turn).
// Under CTW_SAMPLE=1 the draws are timed a frame at a time (the sampler's clock-read bias).
// Run: drawbench >T:db.log (fullscreen screen in front; the log afterwards).
#include <glad/gl.h>
#include "os/os.h"
#include <cmath>
#include <cstdio>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <vector>

void AudioAhi_CloseAll() {}   // the host asks for it; no audio here
double AudioAhi_TakeCallbackSeconds() { return 0; }   // no mixer here either

static int env(const char* name, int def) {
    const char* v = std::getenv(name);
    return v ? std::atoi(v) : def;
}

int main() {
    if (!Host_Init("drawbench", 640, 480)) {
        std::printf("drawbench: Host_Init failed\n");
        return 20;
    }
    const int verts = env("DB_VERTS", 3000) / 3 * 3, draws = env("DB_DRAWS", 15), frames = env("DB_FRAMES", 10);
    const bool light = env("DB_LIGHT", 1) != 0, tex = env("DB_TEX", 1) != 0, normals = env("DB_NORMALS", 1) != 0;
    const int textures = std::max(1, std::min(env("DB_TEXTURES", 1), 16));
    const bool toggle = env("DB_TOGGLE", 0) != 0;
    // under the sampler (CTW_SAMPLE=1) the clock is read once a frame: every clock read wakes the sampler early, and
    // reads around each draw would pile its samples at the start of the draw path
    const char* sampling = std::getenv("CTW_SAMPLE");
    const bool perDraw = !(sampling && std::strcmp(sampling, "0") != 0);
    std::printf("drawbench: %d verts x %d draws x %d frames, light %d tex %d normals %d\n", verts, draws, frames, light,
                tex, normals);

    struct V { float p[3], n[3], uv[2]; };
    std::vector<V> data((size_t)verts);
    for (int i = 0; i < verts; ++i) {   // small triangles across the view, all inside the frustum
        const int t = i / 3, k = i % 3;
        const float x = -1.5f + 3.0f * (float)(t % 40) / 40.0f, y = -1.0f + 2.0f * (float)(t / 40 % 30) / 30.0f;
        V& v = data[(size_t)i];
        v.p[0] = x + (k == 1 ? 0.06f : 0.0f);
        v.p[1] = y + (k == 2 ? 0.06f : 0.0f);
        v.p[2] = -3.0f;
        v.n[0] = 0.0f; v.n[1] = 0.3f; v.n[2] = 1.0f;
        v.uv[0] = (float)k * 0.5f; v.uv[1] = (float)(k == 2);
    }
    GLuint vbo = 0;
    glGenBuffers(1, &vbo);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(data.size() * sizeof(V)), data.data(), GL_STATIC_DRAW);

    std::vector<unsigned short> pix(256 * 256);
    for (size_t i = 0; i < pix.size(); ++i) pix[i] = (unsigned short)(((i >> 3) & 1) ? 0xF800 : 0x07E0);
    GLuint t[16] = {};
    glGenTextures(textures, t);
    for (int i = 0; i < textures; ++i) {
        glBindTexture(GL_TEXTURE_2D, t[i]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 256, 256, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, pix.data());
    }

    glViewport(0, 0, (int)OS_ScreenGetWidth(), (int)OS_ScreenGetHeight());
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glFrustum(-0.1, 0.1, -0.075, 0.075, 0.1, 100.0);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glEnable(GL_DEPTH_TEST);
    if (tex) glEnable(GL_TEXTURE_2D); else glDisable(GL_TEXTURE_2D);
    if (light) {
        const float amb[4] = {0.3f, 0.3f, 0.3f, 1.0f}, dif[4] = {0.8f, 0.8f, 0.8f, 1.0f}, zero[4] = {0, 0, 0, 1};
        const float sun[4] = {0.3f, 0.5f, 1.0f, 0.0f};
        glLightModelfv(GL_LIGHT_MODEL_AMBIENT, amb);
        glLightfv(GL_LIGHT0, GL_AMBIENT, zero);
        glLightfv(GL_LIGHT0, GL_DIFFUSE, dif);
        glLightfv(GL_LIGHT0, GL_POSITION, sun);
        glEnable(GL_LIGHT0);
        glEnable(GL_LIGHTING);
    }
    glEnableClientState(GL_VERTEX_ARRAY);
    glVertexPointer(3, GL_FLOAT, sizeof(V), (void*)0);
    if (normals) {
        glEnableClientState(GL_NORMAL_ARRAY);
        glNormalPointer(GL_FLOAT, sizeof(V), (void*)12);
    }
    if (tex) {
        glEnableClientState(GL_TEXTURE_COORD_ARRAY);
        glTexCoordPointer(2, GL_FLOAT, sizeof(V), (void*)24);
    }
    glColor4f(1, 1, 1, 1);

    double drawTime = 0, frameTime = 0;
    for (int f = 0; f < frames; ++f) {
        const double f0 = OS_TimeAccurate();
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        const double l0 = perDraw ? 0 : OS_TimeAccurate();
        for (int d = 0; d < draws; ++d) {
            const double d0 = perDraw ? OS_TimeAccurate() : 0;
            if (textures > 1) glBindTexture(GL_TEXTURE_2D, t[d % textures]);
            if (toggle) { if (d & 1) glEnable(GL_CULL_FACE); else glDisable(GL_CULL_FACE); }
            glDrawArrays(GL_TRIANGLES, 0, verts);
            if (perDraw) drawTime += OS_TimeAccurate() - d0;
        }
        if (!perDraw) drawTime += OS_TimeAccurate() - l0;
        OS_ScreenSwapBuffers();
        frameTime += OS_TimeAccurate() - f0;
        if (!Host_PumpEvents()) break;
    }
    const double nd = (double)draws * frames, nv = nd * verts;
    std::printf("drawbench: %.3f s per frame, %.2f ms per glDrawArrays, %.2f us per vertex (glDrawArrays only)\n",
                frameTime / frames, drawTime / nd * 1e3, drawTime / nv * 1e6);
    Host_Shutdown();
    return 0;
}
