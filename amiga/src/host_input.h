// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// The device-independent half of the Host_* input API (port/src/os/os.h): the queues of keys, clicks, wheel notches
// and text, the held state SDL_GetKeyboardState / SDL_GetMouseState report, the relative-mouse request and the
// testing hooks. host_input.cpp keeps os_sdl.cpp's behaviour; a backend (headless, Intuition) feeds it events.
#pragma once
#include "os/os.h"
#include <string>

// drawable size in pixels: OS_ScreenGetWidth / OS_ScreenGetHeight
extern int g_hostWidth, g_hostHeight;

void HostInput_PushKey(int scancode);              // a key press (no repeats): Host_PopKey
void HostInput_SetKeyHeld(int scancode, bool down);  // SDL_GetKeyboardState
void HostInput_PushWheel(int notches);             // +n up / -n down
void HostInput_PushClick(int button);              // 0 left, 1 middle, 2 right
void HostInput_AddText(const std::string& utf8);   // typed text, '\b' for backspace
void HostInput_SetMouse(int x, int y, unsigned buttons);   // the pointer in drawable pixels, bit 0 left held
void HostInput_AddMouseDelta(float dx, float dy);  // relative movement while the mouse is captured
void HostInput_SetPad(const HostPad& pad);
bool HostInput_RelativeRequested();                // what the game asked for with Host_SetRelativeMouse
void HostInput_SetRelativeActive(bool on);         // the backend: whether the mouse is captured now
void HostInput_Reset();                            // Host_Shutdown
