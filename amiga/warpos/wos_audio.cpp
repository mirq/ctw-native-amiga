// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// The SDL audio calls the game's mixer uses, for WarpOS (the 68k build has src/audio_ahi.cpp, a thread). There is no
// thread here and no AmigaOS call per buffer, which would cost milliseconds each:
//  - AHI plays one looped sample, the ring, on one channel;
//  - an AHIET_CHANNELINFO hook, ten words of 68k code, stores the play position in the hook's h_Data at every AHI mix;
//  - WosAudio_Feed (the frame swap, usleep's wait and every Pak::read) calls the game's mixer until the ring is filled
//    `lead` ahead of the player, pushes the written cache lines to memory for the 68k, and clears what was played: a
//    longer stall is heard as silence, not as old sound again. (Past 1.5 s, the whole ring, the last `lead` comes round
//    once a lap: nothing runs to clear it.)
// The AHI side is from the author's OpenCMR2 port (GPL-3.0, src/platform/warpos/wos_ahi.c), proven on the A4000.
//
// CTW_AUDIOLEAD: milliseconds kept ahead (default 150). Lower is quicker sound effects; a frame longer than this is a
// gap. CTW_AHIMODE: an AHI mode id in hexadecimal where the default of the AHI prefs cannot be opened.
// CTW_NOAUDIO=1: silence.
#include <SDL.h>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <vector>
#include "audio_ahi.h"
#include "wos_os.h"
#include "wos_audio.h"
#include "wos_amiga.h"
#pragma pack(push, 2)
#include <devices/ahi.h>
#include <utility/hooks.h>
#include <powerup/ppcinline/ahi.h>
#pragma pack(pop)

struct Library* AHIBase = nullptr;

namespace {

const uint32_t kChunk = 512;                  // frames per call of the game's mixer
const uint32_t kRing = kChunk * 128;          // 65536 frames: 1.5 s at 44100 Hz

// h_Data = ((struct AHIEffChannelInfo*)a1)->ahieci_Offset[0]
//   movem.l a2,-(sp); movea.l a0,a2; move.l 12(a1),d0; move.l d0,16(a2); moveq #0,d0; movea.l (sp)+,a2; rts
const UWORD kHookCode[] = {0x48e7, 0x0020, 0x2448, 0x2029, 0x000c, 0x2540, 0x0010, 0x7000, 0x245f, 0x4e75};

#pragma pack(push, 2)
struct Shared {                               // memory the 68k reads, writes or executes
    struct Hook hook;
    struct AHIEffChannelInfo info;
    ULONG infoOffset[1];                      // info's ahieci_Offset[]: one channel
    UWORD code[sizeof kHookCode / sizeof kHookCode[0]];
};
#pragma pack(pop)
static_assert(offsetof(struct Hook, h_Data) == 16 && offsetof(struct AHIEffChannelInfo, ahieci_Offset) == 12,
              "the hook's code has these offsets in it");
static_assert(offsetof(Shared, infoOffset) == offsetof(Shared, info) + 12, "AHI writes the offset right after the info");

struct {
    bool open, paused, feeding, soundLoaded, effectSet, deviceOpen, atExit;
    int lockDepth;
    SDL_AudioCallback callback;
    void* userdata;
    struct MsgPort* port;
    struct AHIRequest* request;
    struct AHIAudioCtrl* control;
    Shared* shared;
    int16_t* ring;
    uint32_t write, cleared, lead;            // frames: where the mixer goes on, up to where the past is silence
    uint64_t fed;                             // Wos_Micros at the last feed
    double seconds;
    unsigned long underruns;
} g;

// The play position as the 68k last wrote it: the flush drops our copy of the line (nothing writes it here after the
// set-up), so the load comes from memory.
uint32_t playFrame() {
    Wos_FlushData(&g.shared->hook.h_Data, sizeof g.shared->hook.h_Data);
    return (uint32_t)(ULONG)*(APTR volatile*)&g.shared->hook.h_Data % kRing;
}

void silence(uint32_t from, uint32_t to) {    // frames from..to of the ring, which may wrap
    while (from != to) {
        const uint32_t end = to > from ? to : kRing;
        memset(g.ring + from * 2, 0, (end - from) * 4);
        Wos_FlushData(g.ring + from * 2, (end - from) * 4);
        from = end % kRing;
    }
}

void render() {                               // one chunk at g.write
    int16_t* out = g.ring + g.write * 2;
    if (g.paused) memset(out, 0, kChunk * 4);
    else g.callback(g.userdata, (Uint8*)out, (int)kChunk * 4);
    Wos_FlushData(out, kChunk * 4);
    g.write = (g.write + kChunk) % kRing;
}

void release() {
    Wos_SetIdleHook(nullptr);
    if (g.control) {
        if (g.effectSet) {
            g.shared->info.ahie_Effect = AHIET_CHANNELINFO | AHIET_CANCEL;
            Wos_FlushData(g.shared, sizeof *g.shared);
            AHI_SetEffect(&g.shared->info, g.control);
        }
        AHI_ControlAudio(g.control, AHIC_Play, FALSE, TAG_DONE);
        if (g.soundLoaded) AHI_UnloadSound(0, g.control);
        AHI_FreeAudio(g.control);
    }
    if (g.deviceOpen) CloseDevice((struct IORequest*)g.request);
    if (g.request) DeleteIORequest((struct IORequest*)g.request);
    if (g.port) DeleteMsgPort(g.port);
    if (g.ring) FreeVecPPC(g.ring);
    if (g.shared) FreeVecPPC(g.shared);
    AHIBase = nullptr;
    const bool atExit = g.atExit;
    const double seconds = g.seconds;
    g = {};
    g.atExit = atExit;
    g.seconds = seconds;
}

const char* start(uint32_t freq) {            // nullptr when it plays
    g.port = CreateMsgPort();
    if (!g.port) return "no message port";
    g.request = (struct AHIRequest*)CreateIORequest(g.port, sizeof(struct AHIRequest));
    if (!g.request) return "no IO request";
    g.request->ahir_Version = 4;
    if (OpenDevice((STRPTR)AHINAME, AHI_NO_UNIT, (struct IORequest*)g.request, 0) != 0)
        return "ahi.device 4 could not be opened (is AHI installed?)";
    g.deviceOpen = true;
    AHIBase = (struct Library*)g.request->ahir_Std.io_Device;
    const char* id = getenv("CTW_AHIMODE");
    const ULONG mode = id && *id ? strtoul(id, nullptr, 16) : (ULONG)AHI_DEFAULT_ID;
    g.control = AHI_AllocAudio(AHIA_AudioID, mode, AHIA_MixFreq, freq, AHIA_Channels, 1, AHIA_Sounds, 1, TAG_DONE);
    if (!g.control) return "the AHI mode cannot be opened (set CTW_AHIMODE to one that works)";
    // read and written by the 68k: public memory, and no other data of ours in its cache lines
    g.ring = (int16_t*)AllocVecPPC(kRing * 4 + 32, MEMF_PUBLIC | MEMF_CLEAR, 32);
    g.shared = (Shared*)AllocVecPPC(sizeof(Shared) + 32, MEMF_PUBLIC | MEMF_CLEAR, 32);
    if (!g.ring || !g.shared) return "no memory for the ring";
    memcpy(g.shared->code, kHookCode, sizeof kHookCode);
    g.shared->hook.h_Entry = (HOOKFUNC)g.shared->code;
    g.shared->info.ahie_Effect = AHIET_CHANNELINFO;
    g.shared->info.ahieci_Func = &g.shared->hook;
    g.shared->info.ahieci_Channels = 1;
    Wos_FlushData(g.shared, sizeof *g.shared);
    Wos_FlushData(g.ring, kRing * 4);
    CacheClearU();                            // the hook's code, for the 68k's instruction cache

    struct AHISampleInfo sample;
    sample.ahisi_Type = AHIST_S16S;
    sample.ahisi_Address = g.ring;
    sample.ahisi_Length = kRing;
    if (AHI_LoadSound(0, AHIST_DYNAMICSAMPLE, &sample, g.control) != AHIE_OK) return "AHI refused the ring";
    g.soundLoaded = true;
    if (AHI_SetEffect(&g.shared->info, g.control) != AHIE_OK) return "AHI refused the position hook";
    g.effectSet = true;
    AHI_Play(g.control, AHIP_BeginChannel, 0, AHIP_Freq, freq, AHIP_Vol, 0x10000, AHIP_Pan, 0x8000, AHIP_Sound, 0,
             AHIP_EndChannel, 0, TAG_DONE);
    if (AHI_ControlAudio(g.control, AHIC_Play, TRUE, TAG_DONE) != AHIE_OK) return "AHI does not play";
    return nullptr;
}

}  // namespace

void WosAudio_Feed() {
    if (!g.open || g.feeding || g.lockDepth) return;   // the game is changing what the mixer reads: the next feed does it
    g.feeding = true;
    const uint64_t t0 = Wos_Micros();
    const uint32_t play = playFrame();
    uint32_t ahead = (g.write + kRing - play) % kRing;
    const bool lapped = t0 - g.fed > 1000000;   // about to go round the ring, or has: the positions no longer say
    g.fed = t0;
    if (ahead > g.lead + kChunk || lapped) {  // the player passed the writer: go on just ahead of it
        if (!g.paused) ++g.underruns;
        if (lapped) {
            memset(g.ring, 0, kRing * 4);
            Wos_FlushData(g.ring, kRing * 4);
        } else {
            silence(g.cleared, play);
        }
        g.write = (play / kChunk * kChunk + 2 * kChunk) % kRing;
        ahead = (g.write + kRing - play) % kRing;
    } else {
        silence(g.cleared, play);
    }
    g.cleared = play;
    while (ahead < g.lead) {
        render();
        ahead += kChunk;
    }
    g.seconds += (double)(Wos_Micros() - t0) * 1e-6;
    g.feeding = false;
}

unsigned long WosAudio_TakeUnderruns() {
    const unsigned long n = g.underruns;
    g.underruns = 0;
    return n;
}

void AudioAhi_CloseAll() { SDL_CloseAudioDevice(1); }

double AudioAhi_TakeCallbackSeconds() {
    const double s = g.seconds;
    g.seconds = 0;
    return s;
}

SDL_AudioDeviceID SDL_OpenAudioDevice(const char*, int iscapture, const SDL_AudioSpec* want, SDL_AudioSpec* have, int) {
    const char* why = nullptr;
    const char* off = getenv("CTW_NOAUDIO");
    if (g.open) why = "device already open";
    else if (off && *off && *off != '0') why = "CTW_NOAUDIO is set";
    else if (iscapture || !want || !want->callback || want->channels != 2 || want->format != AUDIO_S16SYS || want->freq <= 0)
        why = "only 16-bit stereo playback with a callback is supported";
    if (why) { SDL_SetError("audio: %s", why); return 0; }
    g.callback = want->callback;
    g.userdata = want->userdata;
    g.paused = true;                          // SDL opens paused
    const char* ms = getenv("CTW_AUDIOLEAD");
    int lead = ms && *ms ? atoi(ms) : 150;
    lead = lead < 30 ? 30 : lead > 1000 ? 1000 : lead;
    g.lead = (uint32_t)want->freq * (uint32_t)lead / 1000;
    if (g.lead > kRing * 3 / 4) g.lead = kRing * 3 / 4;
    if ((why = start((uint32_t)want->freq)) != nullptr) {
        release();
        SDL_SetError("audio: %s", why);
        return 0;
    }
    if (!g.atExit) g.atExit = atexit(AudioAhi_CloseAll) == 0;
    g.open = true;
    if (have) { *have = *want; have->samples = kChunk; have->size = kChunk * 4; have->silence = 0; }
    g.fed = Wos_Micros();
    Wos_SetIdleHook(WosAudio_Feed);
    WosAudio_Feed();
    fprintf(stderr, "audio: AHI ring at %p, %d Hz, %d ms ahead\n", (void*)g.ring, want->freq, lead);
    return 1;
}

void SDL_CloseAudioDevice(SDL_AudioDeviceID dev) {
    if (dev == 1 && g.open) release();
}
void SDL_PauseAudioDevice(SDL_AudioDeviceID dev, int pause) {
    if (dev == 1 && g.open) g.paused = pause != 0;
}
void SDL_LockAudioDevice(SDL_AudioDeviceID dev) {
    if (dev == 1 && g.open) ++g.lockDepth;
}
void SDL_UnlockAudioDevice(SDL_AudioDeviceID dev) {
    if (dev == 1 && g.lockDepth > 0) --g.lockDepth;
}
