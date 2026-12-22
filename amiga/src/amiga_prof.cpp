// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// Where the game's world streaming spends its time on the real machine, without touching the port: ld --wrap on
// three calls that cross object files (Makefile PROF_LD).
// - WorldRenderer::stream, called by Game::tick/render. A long frame still reports from here, every 10 s.
// - WorldMap::build, called by WorldRenderer::build for every block built or rebuilt, unload cascades included.
// - Pak::read, called by WorldMap::build and the other asset loaders.
// The C++ member functions take `this` as their first argument (m68k GCC), so they are wrapped as C functions.
#include <cstdio>
#include <cstdint>
#include <time.h>
#include <vector>
#ifdef __WARPOS__
void WosAudio_Feed();   // warpos/wos_audio.cpp: no audio thread there, so loading has to keep the sound going
#else
static inline void WosAudio_Feed() {}
#endif

namespace {
double nowSec() {
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec * 1e-9;
}
double g_tStream = 0, g_tBuild = 0, g_tRead = 0, g_next = 0, g_last = 0;
unsigned long g_streams = 0, g_builds = 0, g_reads = 0, g_readBytes = 0;
int g_depth = 0;   // stream -> build -> read nest: the report only from the outermost stream

void report(double now) {
    std::fprintf(stderr,
                 "[%.0f s] world streaming in %.1f s: %lu stream calls %.1f s, %lu block builds %.1f s, %lu pak reads "
                 "(%lu KB) %.1f s\n",
                 now, now - g_last, g_streams, g_tStream, g_builds, g_tBuild, g_reads, g_readBytes / 1024, g_tRead);
    g_tStream = g_tBuild = g_tRead = 0;
    g_streams = g_builds = g_reads = g_readBytes = 0;
    g_last = now;
}
}  // namespace

// WorldMap::build's name has a size_t in it: unsigned long on the 68k and the PC, unsigned int on WarpOS
#ifdef __WARPOS__
#define REAL_WORLDMAP_BUILD \
    __real__ZNK8WorldMap5buildEiiRKSt3mapISt5arrayIiLj7EEiSt4lessIS2_ESaISt4pairIKS2_iEEEiR14WorldBlockMesh
#define WRAP_WORLDMAP_BUILD \
    __wrap__ZNK8WorldMap5buildEiiRKSt3mapISt5arrayIiLj7EEiSt4lessIS2_ESaISt4pairIKS2_iEEEiR14WorldBlockMesh
#else
#define REAL_WORLDMAP_BUILD \
    __real__ZNK8WorldMap5buildEiiRKSt3mapISt5arrayIiLm7EEiSt4lessIS2_ESaISt4pairIKS2_iEEEiR14WorldBlockMesh
#define WRAP_WORLDMAP_BUILD \
    __wrap__ZNK8WorldMap5buildEiiRKSt3mapISt5arrayIiLm7EEiSt4lessIS2_ESaISt4pairIKS2_iEEEiR14WorldBlockMesh
#endif

extern "C" {
bool __real__ZN13WorldRenderer6streamEffi(void* self, float x, float y, int budget);
bool __wrap__ZN13WorldRenderer6streamEffi(void* self, float x, float y, int budget);
bool REAL_WORLDMAP_BUILD(
    const void* self, int c, int r, const void* skip, int owner, void* out);
bool WRAP_WORLDMAP_BUILD(
    const void* self, int c, int r, const void* skip, int owner, void* out);
bool __real__ZNK3Pak4readEjRSt6vectorIhSaIhEE(const void* self, unsigned id, std::vector<uint8_t>* out);
bool __wrap__ZNK3Pak4readEjRSt6vectorIhSaIhEE(const void* self, unsigned id, std::vector<uint8_t>* out);

bool __wrap__ZN13WorldRenderer6streamEffi(void* self, float x, float y, int budget) {
    const double t0 = nowSec();
    ++g_depth;
    const bool done = __real__ZN13WorldRenderer6streamEffi(self, x, y, budget);
    --g_depth;
    const double t1 = nowSec();
    g_tStream += t1 - t0;
    ++g_streams;
    if (g_next == 0) g_next = t1 + 10.0, g_last = t0;
    if (!g_depth && t1 >= g_next) {
        report(t1);
        g_next = t1 + 10.0;
    }
    return done;
}

bool WRAP_WORLDMAP_BUILD(
    const void* self, int c, int r, const void* skip, int owner, void* out) {
    const double t0 = nowSec();
    const bool ok =
        REAL_WORLDMAP_BUILD(
            self, c, r, skip, owner, out);
    g_tBuild += nowSec() - t0;
    ++g_builds;
    return ok;
}

bool __wrap__ZNK3Pak4readEjRSt6vectorIhSaIhEE(const void* self, unsigned id, std::vector<uint8_t>* out) {
    const double t0 = nowSec();
    const bool ok = __real__ZNK3Pak4readEjRSt6vectorIhSaIhEE(self, id, out);
    g_tRead += nowSec() - t0;
    ++g_reads;
    g_readBytes += out ? (unsigned long)out->size() : 0;
    WosAudio_Feed();
    return ok;
}
}
