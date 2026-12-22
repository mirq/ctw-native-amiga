// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// The WarpOS sound feed (warpos/wos_audio.cpp) against wosrun's ahi.device, which writes the samples as it plays them to
// the file WOSRUN_AHIOUT names. The callback's samples count up, so what was heard says which were lost or repeated.
#include <SDL.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <unistd.h>
#include <vector>
#include "audio_ahi.h"
#include "wos_audio.h"
#include "wos_os.h"

static uint32_t g_next = 1;   // a frame is this number, high half left; 0 is silence
static int g_failed = 0;

static void SDLCALL count(void*, Uint8* out, int bytes) {
    uint16_t* o = (uint16_t*)out;
    for (int i = 0; i < bytes / 4; ++i, ++g_next) { o[i * 2] = (uint16_t)(g_next >> 16); o[i * 2 + 1] = (uint16_t)g_next; }
}
static void check(bool ok, const char* what) {
    if (!ok) { std::printf("FAILED: %s\n", what); ++g_failed; }
}
static void frames(int n) {   // a game at 40 fps
    for (int i = 0; i < n; ++i) { usleep(25000); WosAudio_Feed(); }
}
static void stall(uint64_t us) {   // a frame that takes this long and feeds nothing
    const uint64_t t0 = Wos_Micros();
    while (Wos_Micros() - t0 < us) {}
}
static std::vector<uint32_t> heard(size_t from) {
    std::vector<uint32_t> v;
    if (FILE* f = std::fopen("heard.raw", "rb")) {
        std::fseek(f, 0, SEEK_END);
        const long end = std::ftell(f);
        std::fseek(f, (long)from * 4, SEEK_SET);
        v.resize(end / 4 - from);
        if (std::fread(v.data(), 4, v.size(), f) != v.size()) v.clear();
        std::fclose(f);
    }
    return v;
}

int main() {
    SDL_AudioSpec want{}, have{};
    want.freq = 44100;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 2048;
    want.callback = count;
    const SDL_AudioDeviceID dev = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    check(dev == 1 && have.freq == 44100, "the device opens");
    if (!dev) { std::printf("%s\n", SDL_GetError()); return 1; }

    frames(8);
    check(g_next == 1, "paused: the callback is not called");
    SDL_PauseAudioDevice(dev, 0);
    frames(80);   // 2 s: around the ring more than once
    check(WosAudio_TakeUnderruns() == 0, "no gaps at 40 fps");
    std::vector<uint32_t> h = heard(0);
    size_t i = 0, wrong = 0;
    while (i < h.size() && h[i] == 0) ++i;
    check(i < 44100 && h.size() - i > 60000, "the sound starts, two seconds of it");
    for (uint32_t n = 1; i < h.size(); ++i, ++n) wrong += h[i] != n;
    check(wrong == 0, "every frame heard once, in order");

    // the game holds the lock (it is changing the mixer's streams): the feed leaves the callback alone, twice locked too
    SDL_LockAudioDevice(dev);
    SDL_LockAudioDevice(dev);
    SDL_UnlockAudioDevice(dev);
    const uint32_t before = g_next;
    stall(30000);
    WosAudio_Feed();
    check(g_next == before, "locked: no callback");
    SDL_UnlockAudioDevice(dev);
    WosAudio_Feed();
    check(g_next > before, "unlocked: it goes on");

    // a frame of 0.7 s: what was ahead, silence, then the next samples; nothing twice
    const size_t mark = heard(0).size();
    stall(700000);
    frames(20);
    check(WosAudio_TakeUnderruns() == 1, "a long frame is one gap");
    h = heard(mark);
    size_t silent = 0;
    bool order = true;
    uint32_t last = 0;
    for (uint32_t v : h) {
        if (!v) { ++silent; continue; }
        order = order && (!last || v == last + 1);
        last = v;
    }
    check(order && last, "around the gap every frame once, in order");
    check(silent > 44100 * 4 / 10 && silent < 44100 * 7 / 10, "the gap is silence");

    // 1.6 s, more than once around the ring: the positions alone look like a short frame
    stall(1600000);
    WosAudio_Feed();
    const size_t after = heard(0).size();
    frames(20);
    check(WosAudio_TakeUnderruns() == 1, "a frame longer than the ring is one gap");
    h = heard(after + 2048);   // (past what was silent when it went on)
    wrong = 0;
    for (size_t k = 1; k < h.size(); ++k) wrong += h[k] != h[k - 1] + 1;
    check(h.size() > 10000 && wrong == 0, "after it every frame once, in order");

    SDL_CloseAudioDevice(dev);
    check(SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0) == 1, "opens again");
    std::printf("wos_audio: %s\n", g_failed ? "FAILED" : "ok");
    return g_failed != 0;   // left open: exit closes it
}
