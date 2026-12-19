// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
#include "host_input.h"
#include <SDL.h>
#include <algorithm>
#include <deque>

int g_hostWidth = 1280, g_hostHeight = 720;

static std::deque<int> g_keys, g_wheel;
static Uint8 g_keyHeld[SDL_NUM_SCANCODES];
static int g_clicks = 0;
static std::string g_text;
static float g_dx = 0, g_dy = 0;
static int g_mouseX = 0, g_mouseY = 0;
static unsigned g_mouseButtons = 0;
static bool g_relativeRequested = false, g_relativeActive = false;
static int g_testX = -1, g_testY = -1, g_testHeld = -1;
static bool g_touchEnabled = true;
static int g_testTouchX = -1, g_testTouchY = -1, g_testTouchDown = -1;
static int g_controllerLayout = 0;
static float g_stickDeadzone = 0.24f;
static HostPad g_padState, g_padTest;
static bool g_padTesting = false;

// ---------------------------------------------------------------- fed by the backend
void HostInput_PushKey(int scancode) {
    if (scancode > 0 && scancode < SDL_NUM_SCANCODES) g_keys.push_back(scancode);
}
void HostInput_SetKeyHeld(int scancode, bool down) {
    if (scancode > 0 && scancode < SDL_NUM_SCANCODES) g_keyHeld[scancode] = down ? 1 : 0;
}
void HostInput_PushWheel(int notches) {
    for (; notches > 0; --notches) g_wheel.push_back(1);
    for (; notches < 0; ++notches) g_wheel.push_back(-1);
}
void HostInput_PushClick(int button) {
    if (button >= 0 && button <= 2) g_clicks |= 1 << button;
}
void HostInput_AddText(const std::string& utf8) { g_text += utf8; }
void HostInput_SetMouse(int x, int y, unsigned buttons) {
    g_mouseX = x;
    g_mouseY = y;
    g_mouseButtons = buttons;
}
void HostInput_AddMouseDelta(float dx, float dy) {
    if (!g_relativeActive) return;
    g_dx += dx;
    g_dy += dy;
}
void HostInput_SetPad(const HostPad& pad) { g_padState = pad; }
bool HostInput_RelativeRequested() { return g_relativeRequested; }
void HostInput_SetRelativeActive(bool on) {
    if (g_relativeActive != on) g_dx = g_dy = 0;
    g_relativeActive = on;
}
void HostInput_Reset() {
    g_keys.clear();
    g_wheel.clear();
    std::fill(g_keyHeld, g_keyHeld + SDL_NUM_SCANCODES, 0);
    g_clicks = 0;
    g_text.clear();
    g_dx = g_dy = 0;
    g_mouseButtons = 0;
    g_relativeRequested = g_relativeActive = false;
    g_testTouchX = g_testTouchY = -1;
    g_testTouchDown = -1;
    g_padState = HostPad{};
}

// ---------------------------------------------------------------- Host_* (os.h), as os_sdl.cpp
const HostPad& Host_Pad() { return g_padTesting ? g_padTest : g_padState; }
void Host_TestPad(const HostPad* pad) {
    g_padTesting = pad != nullptr;
    if (pad) g_padTest = *pad;
}
void Host_TestMouse(int x, int y, int clicks, int wheel) {
    g_testX = x;
    g_testY = y;
    g_clicks |= clicks;
    HostInput_PushWheel(wheel);
}
int Host_PopClicks() {
    const int c = g_clicks;
    g_clicks = 0;
    return c;
}
std::string Host_PopText() {
    std::string t;
    t.swap(g_text);
    return t;
}
// The backend captures the mouse when asked and focused (HostInput_SetRelativeActive clears the deltas when that
// changes, as SDL_SetRelativeMouseMode does on the PC).
void Host_SetRelativeMouse(bool on) { g_relativeRequested = on; }
void Host_PopMouseDelta(float* dx, float* dy) {
    *dx = g_dx;
    *dy = g_dy;
    g_dx = g_dy = 0;
}
int Host_PopWheel() {
    if (g_wheel.empty()) return 0;
    const int w = g_wheel.front();
    g_wheel.pop_front();
    return w;
}
void Host_TestMouseHeld(int buttons) { g_testHeld = buttons; }
bool Host_MouseDown(int b) {
    if (b == 0 && g_touchEnabled && g_testTouchDown == 1) return true;
    if (g_testHeld >= 0) return (g_testHeld >> b & 1) != 0;
    return (g_mouseButtons >> b & 1) != 0;
}
int Host_PopKey() {
    if (g_keys.empty()) return 0;
    const int k = g_keys.front();
    g_keys.pop_front();
    return k;
}
void Host_SetControllerLayout(int layout) { g_controllerLayout = layout == 1 ? 1 : 0; }
int Host_GetControllerLayout() { return g_controllerLayout; }
void Host_SetStickDeadzone(float deadzone) { g_stickDeadzone = std::clamp(deadzone, 0.05f, 0.50f); }
float Host_GetStickDeadzone() { return g_stickDeadzone; }
// No touch screens on the Amiga: only the testing hooks set touches.
void Host_SetTouchEnabled(bool on) {
    g_touchEnabled = on;
    if (!on) g_testTouchDown = -1;
}
bool Host_IsTouchEnabled() { return g_touchEnabled; }
bool Host_TouchActive() { return g_touchEnabled && g_testTouchDown == 1; }
void Host_TestTouch(int x, int y, bool down) {
    if (x < 0 || y < 0) {
        g_testTouchX = g_testTouchY = -1;
        g_testTouchDown = -1;
        return;
    }
    g_testTouchX = x;
    g_testTouchY = y;
    if (down && g_testTouchDown != 1) g_clicks |= 1;
    g_testTouchDown = down ? 1 : 0;
}
void Host_GetMouse(int* x, int* y) {
    if (g_touchEnabled && g_testTouchX >= 0) { *x = g_testTouchX; *y = g_testTouchY; return; }
    if (g_testX >= 0) { *x = g_testX; *y = g_testY; return; }
    *x = g_mouseX;
    *y = g_mouseY;
}

// ---------------------------------------------------------------- the SDL state calls the game makes directly
const Uint8* SDL_GetKeyboardState(int* numkeys) {
    if (numkeys) *numkeys = SDL_NUM_SCANCODES;
    return g_keyHeld;
}
Uint32 SDL_GetMouseState(int* x, int* y) {
    if (x) *x = g_mouseX;
    if (y) *y = g_mouseY;
    Uint32 mask = 0;
    if (g_mouseButtons & 1) mask |= SDL_BUTTON(SDL_BUTTON_LEFT);
    if (g_mouseButtons & 2) mask |= SDL_BUTTON(SDL_BUTTON_MIDDLE);
    if (g_mouseButtons & 4) mask |= SDL_BUTTON(SDL_BUTTON_RIGHT);
    return mask;
}
SDL_bool SDL_GetRelativeMouseMode(void) { return g_relativeActive ? SDL_TRUE : SDL_FALSE; }
