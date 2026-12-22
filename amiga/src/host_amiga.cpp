// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// The real Amiga host: a minigl68k screen (P96 / Radeon9200.chip) and the keyboard and mouse of its Intuition
// window. Same symbols as host_headless.cpp (Host_Init / Pump / Shutdown, OS_Screen*, fullscreen and VSync), minus
// the audio stubs (audio_ahi.cpp). Input is device-independent in host_input.cpp; this file only feeds it.
//
// Screen: MiniGLOpen (PROGDIR:Libs first), fullscreen 16-bit with 3 buffers by default, or a window (CTW_WINDOW=1:
// 32-bit, 2 buffers - 16-bit in a window on a 32-bit Workbench costs ~180 ms a frame in P96's conversion).
// Size: CTW_SCREEN=WxH (ENV:), default 640x360 (16:9, the layout the game is written for) when the machine has a
// P96 mode of that size, else 640x480. The context size is what OS_ScreenGetWidth / Height report.
//
// Input: MiniGL's own window (mglGetInputWindowHandle). It opens with IDCMP_RAWKEY (fullscreen) or
// IDCMP_CLOSEWINDOW (window) only; we OR in what we need. Fullscreen the window is borderless and traps the right
// button (WFLG_RMBTRAP), so MENUDOWN/UP arrive as mouse buttons.
//
// WarpOS (__WARPOS__, features/warpos-port): the same host on the PowerPC over MiniGL's PPC stack. An AmigaOS call costs
// 0.4 ms or more there, so a frame makes none it does not need. MiniGL is a DLL with no version string: none of the
// Evergreen paths. Two buffers, sync off and the display locked across the swap: with sync on (vertical-blank flips)
// that stack fails the swap once a flip is still pending (OpenCMR2, measured on the A4000).
//
// Not ported: joystick / CD32 pad (lowlevel.library ReadJoyPort -> HostInput_SetPad). TODO, a second step.
#include "gfx/modelgpu.h"
#include "world/worldrenderer.h"
#include "os/prof.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#ifdef __WARPOS__
#include "wos_amiga.h"   // the same headers with the 68k's structure layout
#include "wos_audio.h"
#include "wos_os.h"
#else
#include <exec/types.h>
#include <dos/dos.h>
#include <exec/memory.h>
#include <exec/ports.h>
#include <devices/inputevent.h>
#include <intuition/intuition.h>
#include <intuition/intuitionbase.h>
#include <libraries/keymap.h>
#include <proto/exec.h>
#include <proto/intuition.h>
#include <proto/keymap.h>
#endif
// minigl_dispatch.h declares atexit() with C++ linkage and the wrong calling convention (for glutInit's handler,
// which we never use): rename it for the header.
#define atexit mgl_unused_atexit
#include <proto/minigl.h>
#include <libraries/minigl_dispatch.h>
#undef atexit
#include "amiga_keys.h"
#include "amiga_sampler.h"
#include "amiga_malloc.h"
#include "host_input.h"
#include <SDL.h>

void GlMiniGL_Install();   // gl_minigl_emul.cpp: the GL table over MiniGL; call after mglCreateContext
void GlMiniGL_SetCpuLighting(bool on);   // gl_minigl_emul.cpp: GL lighting computed by the bridge
void GlMiniGL_SetEvergreenHints(bool on);   // gl_minigl_emul.cpp: Evergreen's resident arrays
void GlMiniGL_LitStats(unsigned long* reused, unsigned long* relit);   // gl_minigl_emul.cpp
void GlMiniGL_SiteStats(FILE* out, double now);   // gl_minigl_emul.cpp
void GlMiniGL_LitSeconds(double* seconds, unsigned long* verts);   // gl_minigl_emul.cpp
unsigned long GlMiniGL_ImLitVertices();                         // gl_minigl_emul.cpp
void GlMiniGL_SetGpuLighting(bool on);                             // gl_minigl_emul.cpp
void GlMiniGL_SetTiming(bool on);                                  // gl_minigl_emul.cpp
void GlMiniGL_SetBlockMerging(bool on);                            // gl_minigl_emul.cpp
void GlMiniGL_Sync();
unsigned long GlMiniGL_MergedBlocks();
bool GlMiniGL_GpuLighting();
void GlMiniGL_GpuLitStats(unsigned long* drawn, unsigned long* dropped, unsigned long why[4]);
void GlMiniGL_TimeStats(double* tex, double* buf, double* draw, double* im, double* imDraw,
                        unsigned long* batched);   // gl_minigl_emul.cpp
void GlMiniGL_CullStats(unsigned long* drawn, unsigned long* culled);   // gl_minigl_emul.cpp
void GlMiniGL_Shutdown();  // gl_minigl_emul.cpp: frees the bridge buffers; before mglDeleteContext
void GlMiniGL_TextureStats(unsigned* live, unsigned* highWater, unsigned* genFailures);  // gl_minigl_emul.cpp
unsigned long GlMiniGL_TextureBytes(unsigned* largestW, unsigned* largestH);  // gl_minigl_emul.cpp
unsigned GlMiniGL_LiveTextures();  // gl_minigl_emul.cpp
void GlMiniGL_DrawStats(unsigned long* calls, unsigned long* verts, unsigned long* imBlocks,
                        unsigned long* imVerts);  // gl_minigl_emul.cpp
void AudioAhi_CloseAll();  // audio_ahi.cpp
double AudioAhi_TakeCallbackSeconds();   // audio_ahi.cpp: the game's mixer: closes the AHI device if the game left it open (it never calls Audio_Shutdown)

struct IntuitionBase* IntuitionBase = nullptr;
struct Library* KeymapBase = nullptr;

#ifdef __WARPOS__
static const bool kWarpOS = true;
#else
static const bool kWarpOS = false;
#endif
static bool g_open = false;          // MiniGLOpen succeeded
static bool g_context = false;       // mglCreateContext succeeded
static bool g_fullscreen = true;
static bool g_vsync = false;
static struct Window* g_win = nullptr;
static ULONG g_baseIDCMP = 0;        // the window's flags before we widened them
static ULONG g_baseFlags = 0;        // WFLG_REPORTMOUSE / WFLG_RMBTRAP as the window had them
static bool g_flagsChanged = false;
static bool g_pointerHidden = false;
static bool g_focus = false;         // from IDCMP_ACTIVEWINDOW / INACTIVEWINDOW, in queue order
static UWORD* g_blankSprite = nullptr;   // chip RAM: an empty pointer (MiniGL's own mglSetPointer data is not a valid sprite)
static unsigned g_buttons = 0;       // held: bit 0 left, 1 middle, 2 right
static unsigned char g_held[SDL_NUM_SCANCODES / 8 + 1];   // keys we reported held, to release them on focus loss
static bool g_quit = false;
static bool g_notedFullscreen = false;

static const ULONG kWantIDCMP = IDCMP_RAWKEY | IDCMP_MOUSEBUTTONS | IDCMP_MOUSEMOVE | IDCMP_DELTAMOVE |
                              IDCMP_ACTIVEWINDOW | IDCMP_INACTIVEWINDOW;

// ---------------------------------------------------------------- mode choice
static bool parseSize(const char* s, int* w, int* h) {
    int a = 0, b = 0;
    if (!s || sscanf(s, "%dx%d", &a, &b) != 2) return false;
    if (a < 64 || b < 64 || a > 1920 || b > 1200) return false;
    *w = a;
    *h = b;
    return true;
}

static bool g_found360 = false;
static GLboolean modeCallback(MGLScreenMode* m) {
    if (m->width == 640 && m->height == 360) g_found360 = true;
    return GL_FALSE;   // keep enumerating
}

static const char* envOrNull(const char* name) {
    const char* v = getenv(name);
    return v && *v ? v : nullptr;
}

// ---------------------------------------------------------------- text from keymap.library
static void typedText(const struct IntuiMessage* msg) {
    if (!KeymapBase || (msg->Qualifier & (IEQUALIFIER_LCOMMAND | IEQUALIFIER_RCOMMAND | IEQUALIFIER_CONTROL))) return;
    struct InputEvent ie;
    memset(&ie, 0, sizeof ie);
    ie.ie_Class = IECLASS_RAWKEY;
    ie.ie_Code = msg->Code & ~IECODE_UP_PREFIX;
    ie.ie_Qualifier = msg->Qualifier;
    ie.ie_EventAddress = msg->IAddress ? *(APTR*)msg->IAddress : nullptr;   // dead-key state of the previous keys
    unsigned char buf[16];
    const LONG n = MapRawKey(&ie, (STRPTR)buf, sizeof buf, nullptr);
    const std::string text = AmigaKeys_Text(buf, (int)n);   // drops CSI sequences (cursor, function keys)
    if (!text.empty()) HostInput_AddText(text);
}

// ---------------------------------------------------------------- pointer and focus
// An empty pointer: a 1-row sprite needs 6 words (control, one row of two planes, end marker) in chip RAM.
static void setPointerHidden(bool hide) {
    if (hide == g_pointerHidden || !g_win) return;
    if (hide) {
        if (!g_blankSprite) g_blankSprite = (UWORD*)AllocMem(6 * sizeof(UWORD), MEMF_CHIP | MEMF_CLEAR);
        if (!g_blankSprite) return;
        SetPointer(g_win, g_blankSprite, 1, 16, 0, 0);
    } else {
        ClearPointer(g_win);
    }
    g_pointerHidden = hide;
}

static void freeBlankSprite() {   // after ClearPointer: Intuition no longer reads it
    if (g_blankSprite) { FreeMem(g_blankSprite, 6 * sizeof(UWORD)); g_blankSprite = nullptr; }
}

static void setHeld(int sc, bool down) {
    if (sc <= 0 || sc >= SDL_NUM_SCANCODES) return;
    HostInput_SetKeyHeld(sc, down);
    if (down) g_held[sc >> 3] |= (unsigned char)(1u << (sc & 7)); else g_held[sc >> 3] &= (unsigned char)~(1u << (sc & 7));
}

static void releaseAll() {
    for (int sc = 1; sc < SDL_NUM_SCANCODES; ++sc)
        if (g_held[sc >> 3] & (1u << (sc & 7))) setHeld(sc, false);
    g_buttons = 0;
}

static int g_lastX = 0, g_lastY = 0;   // the last pointer position given to the game

static void handleMessage(struct IntuiMessage* msg, float* dx, float* dy) {
    const ULONG cls = msg->Class;
    const UWORD code = msg->Code;
    switch (cls) {
    case IDCMP_CLOSEWINDOW:
        g_quit = true;
        break;
    case IDCMP_ACTIVEWINDOW:
        g_focus = true;
        break;
    case IDCMP_INACTIVEWINDOW:     // in queue order: the keys and buttons before it are real, what follows is not ours
        g_focus = false;
        releaseAll();
        HostInput_SetMouse(g_lastX, g_lastY, 0);
        break;
    case IDCMP_RAWKEY: {
        const unsigned base = code & 0x7F;
        if (base >= 0x78) {                        // keyboard status codes and NewMouse extras
            // NewMouse sends a press and a release (0xFA / 0xFB) per notch: count the press only
            if (!(code & IECODE_UP_PREFIX))
                if (const int w = AmigaKeys_Wheel(base)) HostInput_PushWheel(w);
            break;
        }
        bool down = true;
        const int sc = AmigaKeys_Decode(code, &down);
        const bool repeat = (msg->Qualifier & IEQUALIFIER_REPEAT) != 0;
        if (sc && !repeat) {
            if (down) HostInput_PushKey(sc);
            setHeld(sc, down);
        }
        if (down) typedText(msg);                  // repeats too: backspace repeats while held (os.h)
        break;
    }
    case IDCMP_MOUSEBUTTONS: {
        int b = -1;
        bool down = (code & IECODE_UP_PREFIX) == 0;
        switch (code & ~IECODE_UP_PREFIX) {
        case IECODE_LBUTTON: b = 0; break;
        case IECODE_MBUTTON: b = 1; break;
        case IECODE_RBUTTON: b = 2; break;
        }
        if (b < 0) break;
        if (down) { HostInput_PushClick(b); g_buttons |= 1u << b; } else g_buttons &= ~(1u << b);
        break;
    }
    case IDCMP_MOUSEMOVE:                          // IDCMP_DELTAMOVE: MouseX / MouseY are raw deltas
        *dx += (float)(WORD)msg->MouseX;
        *dy += (float)(WORD)msg->MouseY;
        break;
    default:
        break;
    }
}

// ---------------------------------------------------------------- Host_*
#ifdef __WARPOS__
static void lockDisplay() {
    static bool said = false;
    if (mglLockDisplay() || said) return;
    said = true;
    fprintf(stderr, "mglLockDisplay failed: nothing more will be shown\n");
}
#endif

bool Host_Init(const char* title, int w, int h) {
    (void)w;
    (void)h;   // the game asks for the PC's 1280x720; the Amiga picks its own (CTW_SCREEN)
    g_quit = false;
    IntuitionBase = (struct IntuitionBase*)OpenLibrary((CONST_STRPTR) "intuition.library", 39);
    KeymapBase = OpenLibrary((CONST_STRPTR) "keymap.library", 37);   // optional: without it no typed text
    if (!IntuitionBase) {
        fprintf(stderr, "Host_Init: intuition.library 39 not available\n");
        return false;
    }
    if (!MiniGLOpen()) {
#ifdef __WARPOS__
        fprintf(stderr, "Host_Init: cannot open minigl_ppc.dll (it and minigl_ppc_host belong next to the program)\n");
#else
        fprintf(stderr, "Host_Init: cannot open minigl68k.library (ABI 5, PROGDIR:Libs/ or LIBS:)\n");
#endif
        Host_Shutdown();
        return false;
    }
    g_open = true;

    g_fullscreen = !(envOrNull("CTW_WINDOW") && strcmp(getenv("CTW_WINDOW"), "0") != 0);
    int cw = 0, ch = 0;
    if (!parseSize(envOrNull("CTW_SCREEN"), &cw, &ch)) {
        mglGetSupportedScreenModes(modeCallback);
        cw = 640;
        ch = g_found360 ? 360 : 480;
    }
    mglChooseWindowMode(g_fullscreen ? GL_FALSE : GL_TRUE);
    mglChoosePixelDepth(g_fullscreen ? 16 : 32);
    mglChooseNumberOfBuffers(g_fullscreen && !kWarpOS ? 3 : 2);
    if (!mglCreateContext(0, 0, cw, ch)) {
        fprintf(stderr, "Host_Init: mglCreateContext(%dx%d, %s) failed (no P96 mode of that size/depth?)\n", cw, ch,
                g_fullscreen ? "fullscreen 16-bit" : "window 32-bit");
        Host_Shutdown();
        return false;
    }
    g_context = true;
    g_vsync = !g_fullscreen && !kWarpOS;
    mglEnableSync(g_vsync ? GL_TRUE : GL_FALSE);
#ifdef __WARPOS__
    static bool closesAtExit = false;   // exit() from anywhere (out of memory, a throw) must not leave the card in use
    if (!closesAtExit) closesAtExit = atexit(Host_Shutdown) == 0;
    mglLockMode(MGL_LOCK_SMART);
    lockDisplay();
#endif
    GlMiniGL_Install();
    {   // The Evergreen library refuses lit draws (features/cpu-lighting): the bridge lights. CTW_CPULIGHT=1/0 forces it.
#ifdef __WARPOS__
        const char* id = nullptr;   // MiniGLBase is a DLL's handle
#else
        const char* id = MiniGLBase ? (const char*)((struct Library*)MiniGLBase)->lib_IdString : nullptr;
#endif
        bool cpu = id && strstr(id, "Evergreen");
        if (const char* e = envOrNull("CTW_CPULIGHT")) cpu = strcmp(e, "0") != 0;
        GlMiniGL_SetCpuLighting(cpu);
        if (cpu) printf("Host_Init: GL lighting computed on the CPU (%s)\n", id ? id : "forced");
        // and its array hints: buffer-object draws resident in VRAM (features/eg-static-arrays). CTW_EGHINTS=0: off.
        bool hints = id && strstr(id, "Evergreen");
        if (const char* e = envOrNull("CTW_EGHINTS")) hints = strcmp(e, "0") != 0;
        GlMiniGL_SetEvergreenHints(hints);
        // static model batches as resident buffers drawn with their node matrix (features/gpu-vertex-work step 2),
        // with the hints only (the buffers stay in VRAM). CTW_RESIDENT=0: the game's per-vertex loops.
        bool resident = hints;
        if (const char* e = envOrNull("CTW_RESIDENT")) resident = strcmp(e, "0") != 0;
        Model_SetResident(resident);
        // lit array draws lit in the vertex shader when the library offers it. CTW_GPULIGHT=0: on the CPU.
        if (const char* e = envOrNull("CTW_GPULIGHT")) GlMiniGL_SetGpuLighting(strcmp(e, "0") != 0);
        printf("Host_Init: GL lighting of array draws %s\n",
               GlMiniGL_GpuLighting() ? "in the vertex shader" : cpu ? "on the CPU" : "by MiniGL");
        WorldRenderer_SetWaterCulling(resident);
    }
    // the world's draws culled in WorldRenderer before their GL calls (features/render-perf). CTW_DRAWCULL=0: off.
    WorldRenderer_SetDrawCulling(true);
    if (const char* e = envOrNull("CTW_DRAWCULL")) WorldRenderer_SetDrawCulling(strcmp(e, "0") != 0);
    // the game's frame sections (port/src/os/prof.h, features/game-logic-perf) in the 10 s report. CTW_PROF=0: off.
    prof::g_on = true;
    if (const char* e = envOrNull("CTW_PROF")) prof::g_on = strcmp(e, "0") != 0;
    GlMiniGL_SetTiming(prof::g_on);   // (and the GL bridge's own timers: every clock read also wakes the sampler)
    // consecutive glBegin blocks as one MiniGL draw, the state switched around them deferred (features/render-perf
    // step 6). CTW_MERGE=0: off.
    GlMiniGL_SetBlockMerging(true);
    if (const char* e = envOrNull("CTW_MERGE")) GlMiniGL_SetBlockMerging(strcmp(e, "0") != 0);
    if (prof::g_on) {   // one mark's own cost: the report's sections each carry one per call
        const double t0 = OS_TimeAccurate();
        for (int i = 0; i < 1000; ++i) (void)OS_TimeAccurate();
        printf("Host_Init: frame sections timed, %.1f us a clock read\n", (OS_TimeAccurate() - t0) * 1000.0);
    }
#ifndef __WARPOS__   // (it is 68k code)
    // CTW_SAMPLE=1: the sampling profiler (src/amiga_sampler.cpp), its samples in T:ctw.samples at the end
    if (const char* e = envOrNull("CTW_SAMPLE"); e && strcmp(e, "0") != 0)
        if (!AmigaSampler_Start((const void*)MiniGLDispatch->GLDrawArrays)) printf("Host_Init: the sampler did not start\n");
#endif

    g_win = (struct Window*)mglGetInputWindowHandle();
    if (!g_win) g_win = (struct Window*)mglGetWindowHandle();
    if (g_win) {
        g_baseIDCMP = g_win->IDCMPFlags;
        if (!ModifyIDCMP(g_win, g_baseIDCMP | kWantIDCMP)) {   // replaces the flags: keep MiniGL's own
            fprintf(stderr, "Host_Init: ModifyIDCMP failed (out of memory): no keyboard or mouse\n");
            g_win = nullptr;
            Host_Shutdown();
            return false;
        }
        SetMouseQueue(g_win, 32);   // the default 5 loses DELTAMOVE deltas at a low frame rate
        g_baseFlags = g_win->Flags & (WFLG_REPORTMOUSE | WFLG_RMBTRAP);
        // the right button reaches the game, not the menu bar (fullscreen MiniGL already traps it)
        Forbid();
        g_win->Flags |= WFLG_REPORTMOUSE | WFLG_RMBTRAP;
        Permit();
        g_flagsChanged = true;
        const int iw = g_win->Width - g_win->BorderLeft - g_win->BorderRight;
        const int ih = g_win->Height - g_win->BorderTop - g_win->BorderBottom;
        g_hostWidth = iw > 0 ? iw : cw;
        g_hostHeight = ih > 0 ? ih : ch;
        g_focus = (g_win->Flags & WFLG_WINDOWACTIVE) != 0;
        // MiniGL presents with an unscaled ClipBlit of the drawable: the window must not be resized.
        if (!g_fullscreen)
            WindowLimits(g_win, g_win->Width, g_win->Height, g_win->Width, g_win->Height);
        if (title && !g_fullscreen) SetWindowTitles(g_win, (CONST_STRPTR)title, (CONST_STRPTR)-1);
    } else {
        fprintf(stderr, "Host_Init: MiniGL gave no window: no keyboard or mouse\n");
        g_hostWidth = cw;
        g_hostHeight = ch;
    }
    memset(g_held, 0, sizeof g_held);
    fprintf(stderr, "Host_Init: %dx%d %s\n", g_hostWidth, g_hostHeight, g_fullscreen ? "fullscreen 16-bit" : "window 32-bit");
    return true;
}

#ifdef __WARPOS__
// The port's list looked at from here: an empty one's head is its tail. A stale view of it (the 68k writes it past our
// cache) only delays the message, and every 10th look asks exec anyway.
static bool mailWaiting(const struct MsgPort* port) {
    static unsigned looks = 0;
    const struct Node* head = port->mp_MsgList.lh_Head;
    return (head && head->ln_Succ) || ++looks % 10 == 0;
}
#else
static bool mailWaiting(const struct MsgPort*) { return true; }
#endif

bool Host_PumpEvents() {
    if (g_win) {
        float dx = 0, dy = 0;
        struct MsgPort* port = g_win->UserPort;
        if (port) {
            struct IntuiMessage* msg;
            while (mailWaiting(port) && (msg = (struct IntuiMessage*)GetMsg(port)) != nullptr) {
                handleMessage(msg, &dx, &dy);
                ReplyMsg((struct Message*)msg);   // after reading it; never skip
            }
        }
        const bool rel = g_focus && HostInput_RelativeRequested();
        HostInput_SetRelativeActive(rel);
        setPointerHidden(rel);
        if (rel) HostInput_AddMouseDelta(dx, dy);
        // the absolute pointer, 1:1 with the drawable (MiniGL presents unscaled), clamped to it
        int x = g_win->MouseX - g_win->BorderLeft, y = g_win->MouseY - g_win->BorderTop;
        if (x < 0) x = 0;
        if (y < 0) y = 0;
        if (x >= g_hostWidth) x = g_hostWidth - 1;
        if (y >= g_hostHeight) y = g_hostHeight - 1;
        g_lastX = x;
        g_lastY = y;
        HostInput_SetMouse(x, y, g_focus ? g_buttons : 0);
    }
#ifdef __WARPOS__
    // Never Ctrl-C a PowerPC program: a remote session quits this one with  SetEnv CTW_QUIT 1  (looked at once a second)
    static double nextLook = 0;
    if (const double now = OS_TimeAccurate(); now >= nextLook) {
        nextLook = now + 1.0;
        if (Wos_TakeEnvFlag("CTW_QUIT")) g_quit = true;
    }
#else
    if (SetSignal(0, 0) & SIGBREAKF_CTRL_C) {
        SetSignal(0, SIGBREAKF_CTRL_C);
        g_quit = true;
    }
#endif
    return !g_quit;
}

// Order: audio, pointer, input messages and IDCMP, the GL bridge, the context, the library.
void Host_Shutdown() {
#ifndef __WARPOS__
    AmigaSampler_Stop();
#endif
    AudioAhi_CloseAll();   // the game never calls Audio_Shutdown on exit
    if (g_win) {
        setPointerHidden(false);                      // ClearPointer while the window exists
        if (g_win->UserPort) {                        // reply what is still queued before the window goes
            struct IntuiMessage* msg;
            while ((msg = (struct IntuiMessage*)GetMsg(g_win->UserPort)) != nullptr) ReplyMsg((struct Message*)msg);
        }
        ModifyIDCMP(g_win, g_baseIDCMP);
        if (g_flagsChanged) {                         // the flags as MiniGL had them
            Forbid();
            g_win->Flags = (g_win->Flags & ~(WFLG_REPORTMOUSE | WFLG_RMBTRAP)) | g_baseFlags;
            Permit();
        }
    }
    g_flagsChanged = false;
    freeBlankSprite();
    g_win = nullptr;
    if (g_context) {
        // MiniGL has 2047 texture names and the game never evicts: report how close the run came (plan review)
        unsigned live = 0, high = 0, fails = 0;
        GlMiniGL_TextureStats(&live, &high, &fails);
        std::fprintf(stderr, "textures: %u live, %u most at once, %u names refused (limit 2047)\n", live, high, fails);
        unsigned long drawn = 0, culled = 0;
        GlMiniGL_CullStats(&drawn, &culled);
        std::fprintf(stderr, "culling: %lu buffer draws drawn, %lu outside the view dropped\n", drawn, culled);
        AmigaMallocStats heap;
        AmigaMalloc_TakeStats(&heap);
        std::fprintf(stderr, "heap: %lu KB from the system, %lu KB free kept, %lu refused (largest %lu bytes)\n",
                     heap.systemBytes / 1024, heap.retainedBytes / 1024, heap.systemRefused, heap.largestRefused);
        Model_SetResident(false);   // models freed after this keep their buffer names: the bridge frees the buffers
        GlMiniGL_Shutdown();
#ifdef __WARPOS__
        mglUnlockDisplay();
#endif
        mglDeleteContext();
        g_context = false;
    }
    if (g_open) {
        MiniGLClose();
        g_open = false;
    }
    if (KeymapBase) { CloseLibrary(KeymapBase); KeymapBase = nullptr; }
    if (IntuitionBase) { CloseLibrary((struct Library*)IntuitionBase); IntuitionBase = nullptr; }
    g_pointerHidden = false;
    g_focus = false;
    g_buttons = 0;
    memset(g_held, 0, sizeof g_held);
    HostInput_Reset();
}

void Host_SetTitle(const char* title) {
    if (g_win && !g_fullscreen && title) SetWindowTitles(g_win, (CONST_STRPTR)title, (CONST_STRPTR)-1);
}

// A context cannot be resized and recreating it loses every texture: the mode is fixed at start (CTW_WINDOW=1 for a
// window). A request for the other mode is noted once and ignored; Host_IsFullscreen keeps telling the truth.
bool Host_IsFullscreen() { return g_fullscreen; }
void Host_SetFullscreen(bool on) {
    if (on != g_fullscreen && !g_notedFullscreen) {
        fprintf(stderr, "Host: switching between fullscreen and a window needs a restart (set CTW_WINDOW)\n");
        g_notedFullscreen = true;
    }
}
void Host_ToggleFullscreen() { Host_SetFullscreen(!g_fullscreen); }
bool Host_IsVSync() { return g_vsync; }
void Host_SetVSync(bool on) {
    if (kWarpOS) return;   // (the top of the file: sync off)
    g_vsync = on;
    if (g_context) mglEnableSync(on ? GL_TRUE : GL_FALSE);
}

unsigned OS_ScreenGetWidth() { return (unsigned)g_hostWidth; }
unsigned OS_ScreenGetHeight() { return (unsigned)g_hostHeight; }
static double g_swapTime = 0;   // seconds in mglSwitchDisplay (the 10 s report)
// the game's frame sections, merged by name in prof.h: largest first, in ms per rendered frame, then cleared
static void reportSections(double now, unsigned long frames) {
    if (!prof::g_on || !frames) return;
    int order[prof::kMax];
    const int n = prof::g_count;
    for (int i = 0; i < n; ++i) order[i] = i;
    for (int i = 1; i < n; ++i)   // insertion sort, largest first (n is small)
        for (int j = i; j > 0 && prof::g_sections[order[j]].sec > prof::g_sections[order[j - 1]].sec; --j)
            std::swap(order[j], order[j - 1]);
    for (int k = 0; k < n; ++k) {
        prof::Section& sec = prof::g_sections[order[k]];
        if (sec.calls)
            std::fprintf(stderr, "[%.0f s] frame section %-48s %7.1f ms/frame %6.2f calls/frame\n", now, sec.name,
                         sec.sec * 1000.0 / frames, (double)sec.calls / frames);
        sec.sec = 0;
        sec.calls = 0;
    }
    if (prof::g_overflow) std::fprintf(stderr, "[%.0f s] frame sections: %lu marks found the table full\n", now,
                                       prof::g_overflow);
}
void OS_ScreenSwapBuffers() {
    const double s0 = OS_TimeAccurate();
    GlMiniGL_Sync();   // (a held-back glBegin block is drawn before the frame goes out)
#ifdef __WARPOS__
    if (g_context) {   // the swap works on a locked display only
        mglSwitchDisplay();
        mglUnlockDisplay();
        lockDisplay();
    }
    WosAudio_Feed();
#else
    if (g_context) mglSwitchDisplay();
#endif
    g_swapTime += OS_TimeAccurate() - s0;
    // every 10 s, the heap and the free fast memory, so a run that runs out of memory shows where it went
    static double nextReport = 10.0, lastReport = 0.0;
    static unsigned long frames = 0;
    ++frames;
    const double now = OS_TimeAccurate();
    if (now >= nextReport) {
        unsigned long calls = 0, verts = 0, blocks = 0, imVerts = 0;
        GlMiniGL_DrawStats(&calls, &verts, &blocks, &imVerts);
        unsigned long reused = 0, relit = 0;
        GlMiniGL_LitStats(&reused, &relit);
        double tTex, tBuf, tDraw, tIm, tImDraw;
        unsigned long batched;
        GlMiniGL_TimeStats(&tTex, &tBuf, &tDraw, &tIm, &tImDraw, &batched);
        std::fprintf(stderr, "[%.0f s] in the GL bridge: textures %.1f s, buffers %.1f s, glDrawArrays %.1f s, "
                     "glBegin..End %.1f s (%lu blocks batched, their draws %.1f s), swaps %.1f s\n", now, tTex, tBuf,
                     tDraw, tIm, batched, tImDraw, g_swapTime);
        std::fprintf(stderr, "[%.0f s] the sound mixer (audio thread): %.1f s\n", now, AudioAhi_TakeCallbackSeconds());
#ifdef __WARPOS__
        std::fprintf(stderr, "[%.0f s] sound gaps: %lu; time base %lu Hz\n", now, WosAudio_TakeUnderruns(),
                     (unsigned long)Wos_TimeBaseRate());
#endif
        g_swapTime = 0;
        GlMiniGL_SiteStats(stderr, now);
        {
            double litS = 0;
            unsigned long litV = 0;
            GlMiniGL_LitSeconds(&litS, &litV);
            unsigned long gpuD = 0, gpuX = 0, why[4];
            GlMiniGL_GpuLitStats(&gpuD, &gpuX, why);
            std::fprintf(stderr, "[%.0f s] CPU lighting in glDrawArrays: %.1f s, %lu vertices; lit in the vertex "
                         "shader: %lu draws (%lu refused, lit on the CPU); left on the CPU: mode %lu, normals %lu, "
                         "lights %lu, modelview %lu; lit on the CPU in glBegin blocks: %lu vertices\n", now, litS, litV,
                         gpuD, gpuX, why[0], why[1], why[2], why[3], GlMiniGL_ImLitVertices());
        }
        std::fprintf(stderr, "[%.0f s] %lu frames in %.1f s: %.2f fps; per frame %lu glDrawArrays (%lu vertices), %lu "
                     "glBegin (%lu vertices, %lu merged into the one before); lit ranges kept %lu, lit again %lu\n",
                     now, frames, now - lastReport, frames / (now - lastReport), calls / frames, verts / frames,
                     blocks / frames, imVerts / frames, GlMiniGL_MergedBlocks() / frames, reused, relit);
        {   // minigl68k's fence waits (Evergreen_MiniGL: glGetIntegerv 0x52474c08 ms, 0x52474c09 count; older: 0)
            GLint waitMs = 0, waits = 0;
            glGetIntegerv(0x52474c08, &waitMs);
            glGetIntegerv(0x52474c09, &waits);
            std::fprintf(stderr, "[%.0f s] MiniGL waited for the GPU: %.1f ms a frame (%ld waits)\n", now,
                         frames ? waitMs / (double)frames : 0.0, (long)waits);
            // the array data written over the bus (0x52474c0a KB, 0x52474c0b ms in a timing build; older: 0)
            GLint copiedKb = 0, copyMs = 0;
            glGetIntegerv(0x52474c0a, &copiedKb);
            glGetIntegerv(0x52474c0b, &copyMs);
            std::fprintf(stderr, "[%.0f s] MiniGL copied arrays into VRAM: %.0f KB a frame (%.1f ms a frame)\n", now,
                         frames ? copiedKb / (double)frames : 0.0, frames ? copyMs / (double)frames : 0.0);
        }
        reportSections(now, frames);
        frames = 0;
        lastReport = now;
        nextReport = now + 10.0;
        AmigaMallocStats heap;
        AmigaMalloc_TakeStats(&heap);
        unsigned tw = 0, th = 0;
        const unsigned long tex = GlMiniGL_TextureBytes(&tw, &th);
        std::fprintf(stderr, "[%.0f s] heap %lu KB from the system (%lu KB free kept), MiniGL textures %lu KB in %u "
                     "(largest %ux%u), fast free %lu KB, largest %lu KB\n",
                     now, heap.systemBytes / 1024, heap.retainedBytes / 1024, tex / 1024, GlMiniGL_LiveTextures(), tw, th,
                     (unsigned long)AvailMem(MEMF_FAST) / 1024, (unsigned long)AvailMem(MEMF_FAST | MEMF_LARGEST) / 1024);
    }
}
