// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// Garages::load on a synthetic garages.dat (16-byte little-endian records: int32 x, y, z, int16 heading, uint16 door
// prop) with distinct bytes in every field: the same position, heading and door binding on every host. On a
// big-endian host (the m68k build) a raw read swaps them and the door no longer binds.
#include "garages.h"
#include "world/collision.h"
#include <cstdio>
#include <cstdint>
#include <vector>

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

static void putLE(std::vector<uint8_t>& d, uint32_t v, int bytes) {
    for (int i = 0; i < bytes; ++i) d.push_back((uint8_t)(v >> (8 * i)));
}

int main() {
    std::vector<uint8_t> d;
    const int32_t x = -0x3F1234, y = 0x601357, z = 0x2468;
    putLE(d, (uint32_t)x, 4); putLE(d, (uint32_t)y, 4); putLE(d, (uint32_t)z, 4);
    putLE(d, (uint16_t)(int16_t)-0x1234, 2);
    putLE(d, 0x0A1B, 2);
    Garages g;
    CHECK(g.load(d));
    CHECK(g.count() == 1);
    CHECK(g.heading(0) == -0x1234);
    int32_t pos[3] = {};
    g.position(0, pos);
    CHECK(pos[0] == x && pos[1] == y && pos[2] == z);
    Collision::Prop door{};
    door.prop = 0x0A1B; door.kind = 1; door.x = x; door.y = y; door.z = z;
    CHECK(g.doorOf(door) == 0);        // the record's door prop binds
    door.prop = 0x1B0A;                // the byte-swapped id must not
    CHECK(g.doorOf(door) == -1);
    if (g_failed) return 1;
    std::printf("garages_le: ok\n");
    return 0;
}
