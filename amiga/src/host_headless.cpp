// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// A host with no screen, no input devices and no sound: the game logic and the CPU side of its drawing run, every GL
// call does nothing. For the trace comparison against the PC (amiga/tools/compare_trace.sh) and the tick benchmark
// on the 68060. The drawable is the PC's default 1280 x 720 so that layout code computes the same values.
#include "host_input.h"
#include <SDL.h>
#include <cstdio>
#include <cstdlib>

void GlNull_Install();

static bool g_fullscreen = false, g_vsync = true;
static double g_initTime = -1;

// Step 5 (tick time on the 68060): with the environment variable CTW_BENCH set, Host_Shutdown prints the seconds
// since Host_Init. Two runs, `--frames 0` (loading only) and `--frames N`, give (t_N - t_0) / N per game tick.

bool Host_Init(const char*, int w, int h) {
    g_hostWidth = w > 0 ? w : 1280;
    g_hostHeight = h > 0 ? h : 720;
    GlNull_Install();
    g_initTime = OS_TimeAccurate();
    return true;
}
bool Host_PumpEvents() { return true; }
void Host_Shutdown() {
    if (g_initTime >= 0 && std::getenv("CTW_BENCH"))
        std::printf("bench: %.3f s from Host_Init to Host_Shutdown\n", OS_TimeAccurate() - g_initTime);
    g_initTime = -1;
    HostInput_Reset();
}
void Host_SetTitle(const char*) {}
bool Host_IsFullscreen() { return g_fullscreen; }
void Host_SetFullscreen(bool on) { g_fullscreen = on; }
void Host_ToggleFullscreen() { g_fullscreen = !g_fullscreen; }
bool Host_IsVSync() { return g_vsync; }
void Host_SetVSync(bool on) { g_vsync = on; }

unsigned OS_ScreenGetWidth() { return (unsigned)g_hostWidth; }
unsigned OS_ScreenGetHeight() { return (unsigned)g_hostHeight; }
void OS_ScreenSwapBuffers() {}

// ---------------------------------------------------------------- audio: no device (every Audio_* call checks)
SDL_AudioDeviceID SDL_OpenAudioDevice(const char*, int, const SDL_AudioSpec*, SDL_AudioSpec*, int) { return 0; }
void SDL_CloseAudioDevice(SDL_AudioDeviceID) {}
void SDL_PauseAudioDevice(SDL_AudioDeviceID, int) {}
void SDL_LockAudioDevice(SDL_AudioDeviceID) {}
void SDL_UnlockAudioDevice(SDL_AudioDeviceID) {}

#ifdef __WARPOS__
void WosAudio_Feed() {}   // (warpos/wos_audio.cpp; amiga_prof.cpp calls it while loading)
#endif
