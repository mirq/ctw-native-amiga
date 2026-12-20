// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// port/src/os/prof.h (features/game-logic-perf): off records nothing and reads no clock; on, laps give each segment
// to its name, a name used at two marks is one section, and a scope times its whole body. A fake clock.
#include "os/prof.h"
#include <cstdio>
#include <cstring>

static double g_clock = 0;
static int g_reads = 0;
double OS_TimeAccurate() { ++g_reads; return g_clock; }

static int g_fail = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_fail; std::printf("FAILED line %d: %s\n", __LINE__, #c); } } while (0)

static const prof::Section* find(const char* name) {
    for (int i = 0; i < prof::g_count; ++i)
        if (!std::strcmp(prof::g_sections[i].name, name)) return &prof::g_sections[i];
    return nullptr;
}

static void frame(bool second) {   // two paths with the same names, as Game::tick has
    PROF_SCOPE("all");
    prof::mark();
    g_clock += 2;
    PROF_LAP("a");
    g_clock += 3;
    if (second) { PROF_LAP("b"); return; }
    PROF_LAP("b");
}

int main() {
    frame(false);
    CHECK(g_reads == 0);
    CHECK(prof::g_count == 0);
    prof::g_on = true;
    frame(false);
    frame(true);
    const prof::Section *all = find("all"), *a = find("a"), *b = find("b");
    CHECK(all && a && b);
    CHECK(prof::g_count == 3);   // "b" at two marks is one section
    if (all && a && b) {
        CHECK(all->sec == 10 && all->calls == 2);
        CHECK(a->sec == 4 && a->calls == 2);
        CHECK(b->sec == 6 && b->calls == 2);
    }
    CHECK(prof::g_overflow == 0);
    std::printf("prof_test: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
