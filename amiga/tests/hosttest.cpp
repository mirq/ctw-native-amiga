// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// Real-hardware test of the Amiga host (amiga/src/host_amiga.cpp), independent of the renderer: Host_Init opens the
// MiniGL screen, then for 10 seconds the clear colour cycles (red with time, green / blue follow the mouse), and
// keys, typed text, mouse position, clicks and wheel notches are echoed with printf. ESC (or Ctrl-C, or the close
// gadget in a window) quits early. F1 toggles the relative mouse (deltas are echoed, the pointer is hidden).
// Then Host_Shutdown, and a summary line.
//
// The screen is a fullscreen RTG screen, so the Shell with the printf output is behind it: run
//     hosttest > T:hosttest.log          and read the log afterwards, or
//     setenv CTW_WINDOW 1 / hosttest     (a 32-bit window on the Workbench screen; the output stays visible)
// CTW_SCREEN=WxH (e.g. setenv CTW_SCREEN 800x450) picks the size, default 640x360 or 640x480.
//
// Build: see amiga/README.md ("hosttest") for the exact command.
#include <glad/gl.h>
#include "os/os.h"
#include <cstdio>
#include <time.h>
#include <string>

// This test links the real GL bridge (gl_minigl_emul.cpp) but no audio backend: the host asks for this one.
void AudioAhi_CloseAll() {}
double AudioAhi_TakeCallbackSeconds() { return 0; }   // no mixer here either

static double now() {   // seconds, monotonic
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

int main() {
    if (!Host_Init("hosttest", 1280, 720)) {
        printf("hosttest: Host_Init failed\n");
        return 20;
    }
    const int w = (int)OS_ScreenGetWidth(), h = (int)OS_ScreenGetHeight();
    printf("hosttest: %dx%d, fullscreen=%d vsync=%d\n", w, h, Host_IsFullscreen(), Host_IsVSync());
    unsigned frames = 0, keys = 0, clicks = 0, wheels = 0;
    bool relative = false;
    const double start = now();
    bool quit = false;
    while (!quit && now() - start < 10.0) {
        if (!Host_PumpEvents()) { printf("quit requested (close / Ctrl-C)\n"); break; }
        int mx, my;
        Host_GetMouse(&mx, &my);
        const float t = (float)(now() - start);
        const float r = (t - (float)(int)t);
        glClearColor(r, (float)mx / (float)w, (float)my / (float)h, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        for (int k; (k = Host_PopKey()) != 0;) {
            printf("key scancode %d\n", k);
            ++keys;
            if (k == 41) quit = true;   // SDL_SCANCODE_ESCAPE
            if (k == 58) {              // SDL_SCANCODE_F1
                relative = !relative;
                Host_SetRelativeMouse(relative);
                printf("relative mouse %s\n", relative ? "on" : "off");
            }
        }
        const std::string text = Host_PopText();
        if (!text.empty()) {
            printf("text:");
            for (char c : text) printf(" %02X", (unsigned char)c);
            printf("\n");
        }
        for (int n; (n = Host_PopWheel()) != 0;) { printf("wheel %+d\n", n); ++wheels; }
        const int c = Host_PopClicks();
        if (c) { printf("click mask %d at %d,%d\n", c, mx, my); ++clicks; }
        float dx, dy;
        Host_PopMouseDelta(&dx, &dy);
        if (dx != 0 || dy != 0) printf("delta %.0f,%.0f\n", dx, dy);
        OS_ScreenSwapBuffers();
        ++frames;
    }
    const double elapsed = now() - start;
    Host_Shutdown();
    printf("hosttest: done, %u frames in %.2f s, %u keys, %u clicks, %u wheel notches\n", frames, elapsed, keys, clicks, wheels);
    return 0;
}
