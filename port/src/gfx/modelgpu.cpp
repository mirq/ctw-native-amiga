// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
#include "gfx/modelgpu.h"
#include <glad/gl.h>
#include <cmath>
#include <memory>

namespace {
bool g_resident = false;
GLuint g_activeBuf = 0;   // the buffer whose arrays are set up (Model_ResidentEnd puts them away), 0: none

struct ModelGpu {
    GLuint buf = 0;
    std::vector<GLint> first;     // per batch: first vertex in buf
    std::vector<GLsizei> count;   // per batch: vertices (whole triangles)
    ~ModelGpu() { if (buf && g_resident) glDeleteBuffers(1, &buf); }   // off: GL is gone (exit), nothing to free
};

// Built once per model at its first resident draw: the model's vertices never change.
ModelGpu* gpuFor(const Model& m) {
    if (m.gpu) return static_cast<ModelGpu*>(m.gpu.get());
    Model_ResidentEnd();   // (the build binds and unbinds GL_ARRAY_BUFFER: no arrays of ours may stay set up over it)
    auto g = std::make_shared<ModelGpu>();
    std::vector<float> all;
    for (const ModelBatch& b : m.batches) {
        g->first.push_back((GLint)(all.size() / 8));
        Model_BatchTriangles(m, b, all);
        g->count.push_back((GLsizei)(all.size() / 8) - g->first.back());
    }
    if (all.empty()) { m.gpu = g; return g.get(); }   // every triangle degenerate: no buffer, every count 0
    glGenBuffers(1, &g->buf);
    glBindBuffer(GL_ARRAY_BUFFER, g->buf);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(all.size() * sizeof(float)), all.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    m.gpu = g;
    return g.get();
}
}  // namespace

void Model_SetResident(bool on) { g_resident = on; }
bool Model_Resident() { return g_resident; }

void Model_BatchTriangles(const Model& m, const ModelBatch& b, std::vector<float>& out) {
    const float sc = m.scale;
    for (uint32_t i = 2; i < b.count; ++i) {
        const ModelVertex* v[3] = {&m.verts[b.firstVertex + i - 2], &m.verts[b.firstVertex + i - 1],
                                   &m.verts[b.firstVertex + i]};
        if (i & 1) std::swap(v[1], v[2]);
        auto same = [](const ModelVertex* x, const ModelVertex* y) { return x->x == y->x && x->y == y->y && x->z == y->z; };
        if (same(v[0], v[1]) || same(v[1], v[2]) || same(v[0], v[2])) continue;
        for (int k = 0; k < 3; ++k) {
            const float f[8] = {v[k]->x * sc, v[k]->y * sc, v[k]->z * sc, v[k]->nx / 32767.f, v[k]->ny / 32767.f,
                                v[k]->nz / 32767.f, v[k]->u / 2048.f, v[k]->v / 2048.f};
            out.insert(out.end(), f, f + 8);
        }
    }
}

void Model_NodeToGl(const NodeMatrix& n, float o[16]) {
    for (int c = 0; c < 3; ++c) {
        for (int r = 0; r < 3; ++r) o[c * 4 + r] = n.r[r][c];
        o[c * 4 + 3] = 0;
    }
    for (int r = 0; r < 3; ++r) o[12 + r] = n.t[r];
    o[15] = 1;
}

bool Model_NodeNormalsMatch(const NodeMatrix& n, bool normalize) {
    float len2[3], dot[3];
    for (int c = 0; c < 3; ++c) len2[c] = n.r[0][c] * n.r[0][c] + n.r[1][c] * n.r[1][c] + n.r[2][c] * n.r[2][c];
    auto colDot = [&](int a, int b) { return n.r[0][a] * n.r[0][b] + n.r[1][a] * n.r[1][b] + n.r[2][a] * n.r[2][b]; };
    dot[0] = colDot(0, 1); dot[1] = colDot(0, 2); dot[2] = colDot(1, 2);
    const float ref = normalize ? len2[0] : 1.0f, tol = 2e-3f * ref;
    if (ref <= 0) return false;
    for (int c = 0; c < 3; ++c)
        if (std::fabs(len2[c] - ref) > tol || std::fabs(dot[c]) > tol) return false;
    return true;
}

size_t Model_BatchRunEnd(const Model& m, size_t i, uint32_t mask) {
    const ModelBatch& a = m.batches[i];
    size_t j = i;
    while (j + 1 < m.batches.size()) {
        const ModelBatch& b = m.batches[j + 1];
        if (b.texture != a.texture || b.flags != a.flags || b.node != a.node || b.alpha != a.alpha || !(b.mask & mask))
            break;
        ++j;
    }
    return j;
}

bool Model_DrawBatchResident(const Model& m, size_t bi, const NodeMatrix& node, bool normalize) {
    return Model_DrawBatchesResident(m, bi, bi, node, normalize);
}

bool Model_DrawBatchesResident(const Model& m, size_t bi, size_t last, const NodeMatrix& node, bool normalize) {
    if (!g_resident || bi > last || last >= m.batches.size() || !Model_NodeNormalsMatch(node, normalize)) {
        Model_ResidentEnd();   // (the caller's loop draws it: no arrays of ours left on)
        return false;
    }
    ModelGpu* g = gpuFor(m);
    const GLsizei count = g->first[last] + g->count[last] - g->first[bi];
    if (!count) return true;   // only degenerate triangles: the loop draws nothing either
    // the arrays stay set up for the model's next batch (they cost ~20 GL calls a batch, features/render-perf)
    if (g_activeBuf != g->buf) {
        if (!g_activeBuf) {
            glEnableClientState(GL_VERTEX_ARRAY);
            glEnableClientState(GL_NORMAL_ARRAY);
            glEnableClientState(GL_TEXTURE_COORD_ARRAY);
        }
        glBindBuffer(GL_ARRAY_BUFFER, g->buf);
        glVertexPointer(3, GL_FLOAT, 8 * sizeof(float), (void*)0);
        glNormalPointer(GL_FLOAT, 8 * sizeof(float), (void*)(3 * sizeof(float)));
        glTexCoordPointer(2, GL_FLOAT, 8 * sizeof(float), (void*)(6 * sizeof(float)));
        g_activeBuf = g->buf;
    }
    const bool identity = Model_NodeIsIdentity(node);   // (most props: one node; no matrix to push)
    if (!identity) {
        float M[16];
        Model_NodeToGl(node, M);
        glPushMatrix();
        glMultMatrixf(M);
    }
    glDrawArrays(GL_TRIANGLES, g->first[bi], count);
    if (!identity) glPopMatrix();
    return true;
}

void Model_ResidentEnd() {
    if (!g_activeBuf) return;
    glDisableClientState(GL_VERTEX_ARRAY);
    glDisableClientState(GL_NORMAL_ARRAY);
    glDisableClientState(GL_TEXTURE_COORD_ARRAY);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    g_activeBuf = 0;
}

bool Model_NodeIsIdentity(const NodeMatrix& n) {
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
            if (n.r[r][c] != (r == c ? 1.f : 0.f)) return false;
    return n.t[0] == 0.f && n.t[1] == 0.f && n.t[2] == 0.f;
}
