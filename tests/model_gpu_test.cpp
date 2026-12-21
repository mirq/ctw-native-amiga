// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// gfx/modelgpu (features/gpu-vertex-work step 2): the resident batches hold the triangles the immediate loops of
// PropLibrary::drawModel and Vehicle::render emit, and the node matrix moves them as the loops do. Synthetic model,
// no GL context: only the CPU side is exercised (the draw itself is off without Model_SetResident).
#include "gfx/modelgpu.h"
#include <cmath>
#include <cstdio>

static int g_fail = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_fail; std::printf("FAILED line %d: %s\n", __LINE__, #c); } } while (0)
static bool near(float a, float b) { return std::fabs(a - b) < 1e-5f; }

int main() {
    Model m{};
    m.scale = 2.0f;
    // a stitched strip of 6 vertices; v3 repeats v2's position (the strip's stitch: two degenerate triangles)
    m.verts = {{0, 0, 0, 0, 0, 32767, 0, 0},      {10, 0, 0, 32767, 0, 0, 2048, 0}, {0, 10, 0, 0, 32767, 0, 0, 2048},
               {0, 10, 0, 0, 0, 32767, 1024, 0},  {20, 20, 5, 0, 0, 32767, 0, 0},   {30, 20, 5, 0, 0, -32767, 4096, 4096}};
    m.batches = {ModelBatch{0, 6, 0, 0, 0, 0, 0xffffffffu, 0}};
    std::vector<float> t;
    Model_BatchTriangles(m, m.batches[0], t);
    CHECK(t.size() == 2 * 3 * 8);   // i=2 kept, i=3 and i=4 degenerate, i=5 kept
    // triangle 0: v0 v1 v2 (even: as stored)
    CHECK(t.size() >= 24 && near(t[8 + 0], 20.0f) && near(t[8 + 3], 1.0f) && near(t[8 + 6], 1.0f));      // v1
    CHECK(t.size() >= 24 && near(t[16 + 1], 20.0f) && near(t[16 + 4], 1.0f) && near(t[16 + 7], 1.0f));   // v2
    // triangle 1: i=5 is odd: v3 v5 v4
    CHECK(t.size() == 48 && near(t[24 + 1], 20.0f) && near(t[24 + 6], 0.5f));                            // v3
    CHECK(t.size() == 48 && near(t[32 + 0], 60.0f) && near(t[32 + 2], 10.0f) && near(t[32 + 5], -1.0f));  // v5
    CHECK(t.size() == 48 && near(t[40 + 0], 40.0f));                                                     // v4

    // the node matrix as GL applies it equals the loops' pp[r] = r[r][0] q0 + r[r][1] q1 + r[r][2] q2 + t[r]
    NodeMatrix n{};
    const float c = std::cos(0.7f), s = std::sin(0.7f);
    const float R[3][3] = {{c, -s, 0}, {s, c, 0}, {0, 0, 1}};
    for (int r = 0; r < 3; ++r)
        for (int k = 0; k < 3; ++k) n.r[r][k] = R[r][k];
    n.t[0] = 1; n.t[1] = 2; n.t[2] = 3;
    float M[16];
    Model_NodeToGl(n, M);
    const float q[3] = {4, -5, 6};
    for (int r = 0; r < 3; ++r) {
        const float loop = n.r[r][0] * q[0] + n.r[r][1] * q[1] + n.r[r][2] * q[2] + n.t[r];
        const float gl = M[0 * 4 + r] * q[0] + M[1 * 4 + r] * q[1] + M[2 * 4 + r] * q[2] + M[12 + r];
        CHECK(near(loop, gl));
    }
    CHECK(M[3] == 0 && M[7] == 0 && M[11] == 0 && M[15] == 1);

    // normals: a rotation matches; a uniform scale only under GL_NORMALIZE; a shear never
    CHECK(Model_NodeNormalsMatch(n, false) && Model_NodeNormalsMatch(n, true));
    NodeMatrix sc = n;
    for (auto& row : sc.r)
        for (float& v : row) v *= 2.0f;
    CHECK(!Model_NodeNormalsMatch(sc, false) && Model_NodeNormalsMatch(sc, true));
    NodeMatrix sh = n;
    sh.r[0][1] += 0.3f;
    CHECK(!Model_NodeNormalsMatch(sh, false) && !Model_NodeNormalsMatch(sh, true));

    // off (the default, and the PC build): the caller's loop draws
    CHECK(!Model_Resident() && !Model_DrawBatchResident(m, 0, n, true));
    Model_ResidentEnd();   // nothing set up: no GL call (there is no context here)

    // a node drawn without a matrix of its own: exactly the identity
    NodeMatrix id{};
    for (int k = 0; k < 3; ++k) id.r[k][k] = 1.f;
    CHECK(Model_NodeIsIdentity(id));
    NodeMatrix moved = id;
    moved.t[2] = 0.5f;
    CHECK(!Model_NodeIsIdentity(moved));
    NodeMatrix turned = id;
    turned.r[0][1] = 1e-6f;
    CHECK(!Model_NodeIsIdentity(turned));

    // runs: neighbours with the same texture, flags, node and alpha, each visible under the mask
    Model r{};
    r.batches = {ModelBatch{1, 3, 0, 0, 0, 0, 1u, 0}, ModelBatch{1, 3, 0, 0, 0, 0, 2u, 3}, ModelBatch{1, 3, 0, 0, 0, 0, 1u, 6},
                 ModelBatch{2, 3, 0, 0, 0, 0, 1u, 9}, ModelBatch{2, 3, 8, 0, 0, 0, 1u, 12}, ModelBatch{2, 3, 8, 1, 0, 0, 1u, 15},
                 ModelBatch{2, 3, 8, 1, 7, 0, 1u, 18}};
    CHECK(Model_BatchRunEnd(r, 0, ~0u) == 2);   // three of texture 1 (masks ignored)
    CHECK(Model_BatchRunEnd(r, 0, 1u) == 0);    // batch 1 is not visible under mask 1: the run stops before it
    CHECK(Model_BatchRunEnd(r, 2, 1u) == 2);    // the texture changes after it
    CHECK(Model_BatchRunEnd(r, 3, ~0u) == 3);   // the flags change
    CHECK(Model_BatchRunEnd(r, 4, ~0u) == 4);   // the node changes
    CHECK(Model_BatchRunEnd(r, 5, ~0u) == 5);   // the alpha changes
    CHECK(Model_BatchRunEnd(r, 6, ~0u) == 6);   // the last batch
    CHECK(!Model_DrawBatchesResident(r, 0, 2, n, true));   // off: the loop draws

    std::printf("model_gpu_test: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
