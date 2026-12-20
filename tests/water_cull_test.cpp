// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// WorldRenderer_TileOutside (features/gpu-vertex-work): a water tile is skipped only when all four corners lie
// outside one clip plane, so no tile that shows a pixel is dropped. Synthetic orthographic and perspective views.
#include "world/worldrenderer.h"
#include <cstdio>

static int g_fail = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_fail; std::printf("FAILED line %d: %s\n", __LINE__, #c); } } while (0)

int main() {
    // orthographic: x, y in [-100, 100] map to clip [-1, 1], z in [-100, 100]
    const float o[16] = {0.01f, 0, 0, 0, 0, 0.01f, 0, 0, 0, 0, 0.01f, 0, 0, 0, 0, 1};
    CHECK(!WorldRenderer_TileOutside(o, 0, 0, 0));        // centre
    CHECK(!WorldRenderer_TileOutside(o, 105, 0, 0));      // straddles the right edge (corner at 95)
    CHECK(WorldRenderer_TileOutside(o, 111, 0, 0));       // wholly right
    CHECK(WorldRenderer_TileOutside(o, 0, -111, 0));      // wholly below
    CHECK(WorldRenderer_TileOutside(o, 0, 0, 150));       // beyond the far plane
    // overlaps the corner of the view (its corner at 95, 95 is inside): kept
    CHECK(!WorldRenderer_TileOutside(o, 105, 105, 0));
    // perspective looking down -z (gluPerspective 90 deg, aspect 1, near 1, far 1000)
    const float n = 1, f = 1000;
    const float p[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, -(f + n) / (f - n), -1, 0, 0, -2 * f * n / (f - n), 0};
    CHECK(!WorldRenderer_TileOutside(p, 0, 0, -50));      // ahead
    CHECK(WorldRenderer_TileOutside(p, 0, 0, 50));        // behind the camera
    CHECK(WorldRenderer_TileOutside(p, 200, 0, -50));     // far to the side (|x| > |w|)
    CHECK(!WorldRenderer_TileOutside(p, 55, 0, -50));     // its near corner at x = 45 is inside
    // WorldRenderer_BoxOutside (features/render-perf): a world draw's box, the same rule over 8 corners
    auto box = [](const float* m, float x0, float y0, float z0, float x1, float y1, float z1) {
        const float lo[3] = {x0, y0, z0}, hi[3] = {x1, y1, z1};
        return WorldRenderer_BoxOutside(m, lo, hi);
    };
    CHECK(!box(o, -10, -10, -10, 10, 10, 10));             // inside
    CHECK(!box(o, 90, -10, 0, 120, 10, 0));                // straddles the right edge
    CHECK(box(o, 101, -10, 0, 120, 10, 0));                // wholly right
    CHECK(box(o, -120, -10, 0, -101, 10, 0));              // wholly left
    CHECK(box(o, -10, 101, 0, 10, 130, 0));                // wholly above
    CHECK(box(o, 0, 0, 101, 5, 5, 140));                   // beyond the far plane
    CHECK(!box(o, -500, -500, -5, 500, 500, 5));           // larger than the view: every plane has a corner inside
    CHECK(!box(o, 99, 99, 0, 150, 150, 0));                // one corner in the view
    CHECK(box(p, -5, -5, 10, 5, 5, 20));                   // behind the camera
    CHECK(!box(p, -5, -5, -20, 5, 5, 20));                 // around the camera
    CHECK(box(p, 100, -5, -50, 120, 5, -40));              // to the side
    // WorldRenderer_SphereOutside: the planes of the same views
    float po[6][4], pp[6][4];
    WorldRenderer_ClipPlanes(o, po);
    WorldRenderer_ClipPlanes(p, pp);
    auto sph = [](const float (*q)[4], float x, float y, float z, float r) { const float c[3] = {x, y, z}; return WorldRenderer_SphereOutside(q, c, r); };
    CHECK(!sph(po, 0, 0, 0, 1));          // inside
    CHECK(!sph(po, 105, 0, 0, 10));       // crosses the right edge (x = 100)
    CHECK(sph(po, 111, 0, 0, 10));        // wholly right
    CHECK(sph(po, 0, -120, 0, 10));       // wholly below
    CHECK(sph(po, 0, 0, 120, 10));        // beyond the far plane
    CHECK(!sph(po, 0, 0, 0, 500));        // larger than the view
    CHECK(sph(pp, 0, 0, 10, 5));          // behind the camera (in front of the near plane, z > -1)
    CHECK(!sph(pp, 0, 0, -50, 5));        // ahead
    CHECK(sph(pp, 200, 0, -50, 5));       // far to the side
    CHECK(!sph(pp, 52, 0, -50, 5));       // its edge reaches the side plane (x = -z) at 50
    std::printf("water_cull_test: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
