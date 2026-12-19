// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// Real-hardware test of the AHI backend (audio_ahi.cpp). Build and link with -pthread: newlib-threads.o gives libc
// real locks and the audio std::thread its own _reent and C++ exception globals. Run with the shell stack at 64 KB or
// more (`stack 65536`): the audio thread gets the opener's stack size.
//
//   ahitone        two cycles of: open, play a 440 Hz tone (left then right) for 2 s while the audio process and the main task both
// hammer the heap and the stdio layer, pause (no callback may run), close (no callback may run). Exit code 0 only if
// no value was corrupted, the callback ran, and it did not run after pause or close. The cycle runs inside a catch block
// of the main task and the callback throws and catches exceptions of its own, to exercise per-thread EH state.
//   ahitone exit   open the device, play 1 s and quit WITHOUT closing it: the atexit handler must close it cleanly
//                  (no guru, AHI idle afterwards).
//
// Needs AHI. Run it from a Shell.
#include <SDL.h>
#include <cmath>
#include <cstdio>
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <vector>
#include <proto/dos.h>

// ahitone links no SDL: the one SDL call the backend makes outside audio is stubbed here.
static char g_err[160] = "";
int SDL_SetError(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_err, sizeof g_err, fmt, ap);
    va_end(ap);
    return -1;
}
static int g_openFail;   // 0, 5 = AHI not openable, 6 = stack too small
static int openFailed(const char* what) {
    printf("%s: %s\n", what, g_err[0] ? g_err : "(no message)");
    g_openFail = strstr(g_err, "stack") ? 6 : 5;
    return g_openFail;
}

static const unsigned kChunk = 4096;

static volatile unsigned g_pos;          // tone phase
static volatile unsigned g_calls;        // callbacks run
static volatile unsigned g_badCb;        // corrupt values seen by the audio process
static volatile unsigned g_sumCb;
static FILE* g_exe;                      // opened by the main task, read only by the callback
static std::vector<unsigned char> g_ref; // the whole executable, read before any audio ran
static unsigned g_exePos;                // callback's read offset, wraps around
static volatile unsigned g_caught;       // exceptions thrown and caught inside the callback

static void tone(void*, Uint8* stream, int len) {
    Sint16* o = (Sint16*)stream;   // big-endian native on m68k
    int frames = len / 4;
    for (int i = 0; i < frames; ++i, ++g_pos) {
        Sint16 v = (Sint16)(12000.0 * sin(2.0 * M_PI * 440.0 * g_pos / 44100.0));
        bool left = (g_pos / 44100) % 2 == 0;
        o[2 * i] = left ? v : 0;
        o[2 * i + 1] = left ? 0 : v;
    }

    // C++ exceptions inside the audio thread, while the main task sits inside its own catch block
    if (g_calls % 16 == 0) {
        try {
            throw std::logic_error("cb-eh");
        } catch (const std::exception& e) {
            if (strcmp(e.what(), "cb-eh") != 0) ++g_badCb; else ++g_caught;
        }
    }

    // heap, from the audio process: vector growth, calloc + realloc + free
    std::vector<unsigned> v;
    for (int i = 0; i < 700; ++i) v.push_back((unsigned)(g_calls * 7919u + i));
    unsigned c = 0;
    for (size_t i = 0; i < v.size(); ++i) c += v[i] ^ (unsigned)i;
    g_sumCb += c;
    unsigned* z = (unsigned*)calloc(512, 4);
    if (z) {
        for (int i = 0; i < 512; ++i) if (z[i] != 0) ++g_badCb;
        for (int i = 0; i < 512; ++i) z[i] = 0xA5A50000u + i;
        z = (unsigned*)realloc(z, 2048 * 4);
        if (z) {
            for (int i = 0; i < 512; ++i) if (z[i] != 0xA5A50000u + i) ++g_badCb;
            free(z);
        }
    }

    // stdio, from the audio process: read the executable in 4 KB steps through a FILE the main task opened
    if (g_exe && !g_ref.empty()) {
        unsigned char b[kChunk];
        size_t n = fread(b, 1, kChunk, g_exe);
        if (n != kChunk && g_exePos + n != g_ref.size()) ++g_badCb;      // a short read only at the end
        if (n > 0 && memcmp(b, &g_ref[g_exePos], n) != 0) ++g_badCb;
        g_exePos += (unsigned)n;
        if (n != kChunk) { fseek(g_exe, 0, SEEK_SET); g_exePos = 0; }
    }
    ++g_calls;
}

static long elapsed(const struct DateStamp& a, const struct DateStamp& b) {   // ticks (1/50 s)
    return ((b.ds_Days - a.ds_Days) * 1440L + (b.ds_Minute - a.ds_Minute)) * 3000L + (b.ds_Tick - a.ds_Tick);
}

static int cycleBody(int n, const char* exe) {
    int fails = 0;
    g_badCb = 0;
    g_exePos = 0;
    g_exe = fopen(exe, "rb");
    if (!g_exe) { printf("cycle %d: cannot open %s\n", n, exe); return 1; }

    SDL_AudioSpec want{}, have{};
    want.freq = 44100;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 2048;
    want.callback = tone;
    SDL_AudioDeviceID d = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    if (!d) { printf("cycle %d: ", n); fclose(g_exe); g_exe = nullptr; return openFailed("open failed"); }
    unsigned calls0 = g_calls;
    SDL_PauseAudioDevice(d, 0);

    // main task: allocate/free and open/read/close files as hard as it can for 2 s
    struct DateStamp t0, now;
    DateStamp(&t0);
    unsigned loops = 0, badMain = 0, sumMain = 0;
    for (;;) {
        DateStamp(&now);
        if (elapsed(t0, now) >= 100) break;
        std::vector<unsigned> v;
        for (int i = 0; i < 1000; ++i) v.push_back(loops + i);
        for (size_t i = 0; i < v.size(); ++i) { if (v[i] != loops + i) ++badMain; sumMain += v[i]; }
        char* s = (char*)calloc(300, 1);
        if (s) {
            memset(s, 0x5A, 300);
            s = (char*)realloc(s, 3000);
            if (s) { for (int i = 0; i < 300; ++i) if (s[i] != 0x5A) ++badMain; free(s); }
        }
        FILE* f = fopen(exe, "rb");   // a different FILE than the audio process's, same file
        if (f) {
            unsigned char b[1024];
            size_t k = fread(b, 1, sizeof b, f);
            if (k != sizeof b || memcmp(b, &g_ref[0], k) != 0) ++badMain;
            fclose(f);
        } else {
            ++badMain;
        }
        ++loops;
    }

    SDL_LockAudioDevice(d);
    unsigned calls = g_calls - calls0;
    unsigned badCb = g_badCb;
    SDL_UnlockAudioDevice(d);

    SDL_PauseAudioDevice(d, 1);
    unsigned atPause = g_calls;
    Delay(25);
    unsigned afterPause = g_calls - atPause;
    SDL_CloseAudioDevice(d);
    unsigned atClose = g_calls;
    Delay(25);
    unsigned afterClose = g_calls - atClose;
    fclose(g_exe);
    g_exe = nullptr;

    printf("cycle %d: callbacks %u (expect ~%u), main loops %u, corrupt main %u audio %u, after pause %u, after close %u, "
           "sums %08x %08x\n", n, calls, 2 * 44100 / 2048, loops, badMain, badCb, afterPause, afterClose, g_sumCb, sumMain);
    if (badMain || badCb) { printf("  FAIL: corrupted data\n"); ++fails; }
    if (calls < 20) { printf("  FAIL: too few callbacks\n"); ++fails; }
    if (afterPause) { printf("  FAIL: callback ran while paused\n"); ++fails; }
    if (afterClose) { printf("  FAIL: callback ran after close\n"); ++fails; }
    return fails;
}

static int cycle(int n, const char* exe) {
    int r = 0;
    try {
        throw std::runtime_error("main-eh");
    } catch (const std::exception& e) {
        r = cycleBody(n, exe);          // the whole cycle runs with this exception active in the main task
        if (strcmp(e.what(), "main-eh") != 0) { printf("  FAIL: main task's exception was clobbered\n"); ++r; }
    }
    printf("  exceptions caught in the audio thread: %u\n", g_caught);
    if (!g_openFail && g_caught == 0) { printf("  FAIL: no exception ran in the callback\n"); ++r; }
    return r;
}

static int exitMode(const char* exe) {
    (void)exe;
    SDL_AudioSpec want{}, have{};
    want.freq = 44100;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 2048;
    want.callback = tone;
    SDL_AudioDeviceID d = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    if (!d) return openFailed("open failed");
    SDL_PauseAudioDevice(d, 0);
    Delay(50);
    printf("exiting with the device open (atexit must close it)\n");
    return 0;
}

int main(int argc, char** argv) {
    // the program's own file: PROGDIR:<name>
    char exe[128];
    const char* name = argc > 0 && argv[0] && argv[0][0] ? FilePart(argv[0]) : "ahitone";
    snprintf(exe, sizeof exe, "PROGDIR:%s", name);
    FILE* f = fopen(exe, "rb");
    if (!f) { printf("cannot read %s\n", exe); return 10; }
    unsigned char b[4096];
    size_t n;
    while ((n = fread(b, 1, sizeof b, f)) > 0) g_ref.insert(g_ref.end(), b, b + n);
    fclose(f);
    if (g_ref.size() < 8192) { printf("%s too small\n", exe); return 10; }

    if (argc > 1 && strcmp(argv[1], "exit") == 0) return exitMode(exe);
    int fails = cycle(1, exe);
    if (g_openFail) return g_openFail;     // 5: no AHI, 6: stack too small: nothing more to test
    fails += cycle(2, exe);                // reopen after close
    printf(fails ? "FAILED (%d)\n" : "PASSED\n", fails);
    return fails ? 20 : 0;
}
