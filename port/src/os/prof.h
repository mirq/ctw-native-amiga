// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
#pragma once
// Where a frame's time goes, for a host that asks (the Amiga's 10 s report): named sections, summed until taken.
// Off unless a host sets prof::g_on: then every mark only tests that bool and reads no clock (it touches no game state either way).
// PROF_SCOPE times a C++ scope; PROF_LAP gives the time since the previous mark to its name (the segment that just
// ended). A fixed table, filled on first use of each mark; no allocation.
#include "os/os.h"
#include <cstring>

namespace prof {
struct Section {
    const char* name;
    double sec;
    unsigned long calls;
};
constexpr int kMax = 96;
inline Section g_sections[kMax];
inline int g_count = 0;
inline bool g_on = false;
inline double g_last = 0;   // the previous mark, for PROF_LAP

inline unsigned long g_overflow = 0;   // marks that found the table full (the report says so)

// A name used at several marks (both paths of a tick) is one section. -1 when the table is full.
inline int id(const char* name) {
    for (int i = 0; i < g_count; ++i)
        if (!std::strcmp(g_sections[i].name, name)) return i;
    if (g_count == kMax) return -1;
    g_sections[g_count] = {name, 0, 0};
    return g_count++;
}
inline void mark() {
    if (g_on) g_last = OS_TimeAccurate();
}
// `site` is the mark's own static, -1 until its first use (constant-initialised: no guard, no lock)
inline void lap(int& site, const char* name) {
    if (!g_on) return;
    const double t = OS_TimeAccurate();
    if (site < 0) site = id(name);
    if (site < 0) ++g_overflow;
    else g_sections[site].sec += t - g_last, ++g_sections[site].calls;
    g_last = t;
}
struct Scope {
    int& site;
    const char* name;
    double t0;
    Scope(int& s, const char* n) : site(s), name(n), t0(g_on ? OS_TimeAccurate() : -1) {}
    ~Scope() {
        if (!g_on || t0 < 0) return;
        if (site < 0) site = id(name);
        if (site < 0) ++g_overflow;
        else g_sections[site].sec += OS_TimeAccurate() - t0, ++g_sections[site].calls;
    }
};
}  // namespace prof

#define PROF_JOIN2(a, b) a##b
#define PROF_JOIN(a, b) PROF_JOIN2(a, b)
#define PROF_LAP(name)                                \
    do {                                              \
        static int PROF_JOIN(profId, __LINE__) = -1;  \
        prof::lap(PROF_JOIN(profId, __LINE__), name); \
    } while (0)
#define PROF_SCOPE(name)                         \
    static int PROF_JOIN(profId, __LINE__) = -1; \
    const prof::Scope PROF_JOIN(profScope, __LINE__)(PROF_JOIN(profId, __LINE__), name)
