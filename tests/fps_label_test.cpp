// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// The frame-rate meter's label (port/game/fpslabel.h).
#include "fpslabel.h"
#include <cstdio>
#include <cstring>

static int fails = 0;
static void expect(const char* got, const char* want) {
    if (strcmp(got, want) != 0) { printf("FAIL: \"%s\" != \"%s\"\n", got, want); ++fails; }
}

int main() {
    char b[32];
    FpsLabel(b, sizeof b, 30.f);    expect(b, " 30 fps  33.3 ms");
    FpsLabel(b, sizeof b, 14.6f);   expect(b, " 15 fps  68.5 ms");
    FpsLabel(b, sizeof b, 205.f);   expect(b, "205 fps   4.9 ms");
    FpsLabel(b, sizeof b, 0.f);     expect(b, "-- fps");
    FpsLabel(b, sizeof b, -3.f);    expect(b, "-- fps");
    char tiny[4];
    FpsLabel(tiny, sizeof tiny, 30.f);  expect(tiny, " 30");   // truncated, still terminated
    printf(fails ? "fps_label: %d failed\n" : "fps_label: ok\n", fails);
    return fails ? 1 : 0;
}
