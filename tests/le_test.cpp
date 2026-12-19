// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// le.h on synthetic bytes: little-endian file bytes must give the same values on every host (x64 here, the m68k
// build under vamos in amiga/Makefile's `make test`), for loads from unaligned bytes and for values read raw.
#include "os/le.h"
#include <cstdio>
#include <cstring>

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

enum class Kind16 : uint16_t { A = 0x0201 };

int main() {
    const uint8_t bytes[] = {0xEE, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x00, 0x00, 0x80, 0xBF};
    CHECK(le::load<uint8_t>(bytes + 1) == 0x01);
    CHECK(le::load<uint16_t>(bytes + 1) == 0x0201);               // odd address: unaligned on purpose
    CHECK(le::load<int16_t>(bytes + 1) == 0x0201);
    CHECK(le::load<uint32_t>(bytes + 1) == 0x04030201u);
    CHECK(le::load<int64_t>(bytes + 1) == 0x0807060504030201LL);
    CHECK(le::load<float>(bytes + 9) == -1.0f);                    // 0xBF800000
    CHECK(le::load<Kind16>(bytes + 1) == Kind16::A);
    const uint8_t neg[] = {0xFE, 0xFF, 0xFF, 0xFF};
    CHECK(le::load<int32_t>(neg) == -2);

    // a value and an array read raw, then fixed
    uint32_t v;
    std::memcpy(&v, bytes + 1, 4);
    le::fix(v);
    CHECK(v == 0x04030201u);
    int16_t arr[2][2];
    const uint8_t arrBytes[] = {0x01, 0x00, 0xFF, 0xFF, 0x00, 0x01, 0x34, 0x12};
    std::memcpy(arr, arrBytes, sizeof arr);
    le::fix(arr);
    CHECK(arr[0][0] == 1 && arr[0][1] == -1 && arr[1][0] == 0x100 && arr[1][1] == 0x1234);
    uint16_t many[2];
    std::memcpy(many, arrBytes + 4, sizeof many);
    le::fixn(many, 2);
    CHECK(many[0] == 0x100 && many[1] == 0x1234);
    char text[4] = {'a', 'b', 'c', 0};
    le::fix(text);
    CHECK(std::strcmp(text, "abc") == 0);

    // doubles (radio.dat): 1.5 is 0x3FF8000000000000, little-endian bytes 00 .. 00 F8 3F; fix() is its own inverse
    const uint8_t dbytes[8] = {0, 0, 0, 0, 0, 0, 0xF8, 0x3F};
    CHECK(le::load<double>(dbytes) == 1.5);
    double dv[2];
    std::memcpy(&dv[0], dbytes, 8);
    std::memcpy(&dv[1], dbytes, 8);
    le::fixn(dv, 2);
    CHECK(dv[0] == 1.5 && dv[1] == 1.5);
    le::fix(dv);
    CHECK(std::memcmp(&dv[0], dbytes, 8) == 0 && std::memcmp(&dv[1], dbytes, 8) == 0);

    // 16-bit values in a byte buffer (texels), swapped in place without uint16_t access
    uint8_t texels[] = {0x34, 0x12, 0xCD, 0xAB, 0x77};
    le::fixBytes16(texels, 2);
    uint16_t t0, t1;
    std::memcpy(&t0, texels, 2);
    std::memcpy(&t1, texels + 2, 2);
    CHECK(t0 == 0x1234 && t1 == 0xABCD && texels[4] == 0x77);

    if (g_failed) return 1;
    std::printf("le: all checks passed\n");
    return 0;
}
