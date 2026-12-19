// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// The SDL calls the game makes outside os_sdl.cpp, for AmigaOS: base path, errors, the message box, key names and
// mod loading. Keyboard and mouse state are in host_input.cpp, audio in the audio backend.
#include <SDL.h>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

static char g_error[128] = "";

const char* SDL_GetError(void) { return g_error; }
int SDL_SetError(SDL_PRINTF_FORMAT_STRING const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_error, sizeof g_error, fmt, ap);
    va_end(ap);
    return -1;
}
void SDL_free(void* p) { free(p); }

// The program's drawer: data/, mods/ and saves/ sit next to the program, as next to GTACTW.exe on the PC.
char* SDL_GetBasePath(void) {
#ifdef __amigaos__
    static const char kBase[] = "PROGDIR:";
#else
    static const char kBase[] = "./";   // HOST=1 reference build on the PC
#endif
    char* s = (char*)malloc(sizeof kBase);
    if (s) memcpy(s, kBase, sizeof kBase);
    return s;
}

// Sub-systems: only audio is asked for (Audio_Init); the audio backend opens the device itself.
static Uint32 g_init = 0;
Uint32 SDL_WasInit(Uint32 flags) { return g_init & flags; }
int SDL_InitSubSystem(Uint32 flags) {
    g_init |= flags & SDL_INIT_AUDIO;
    return 0;
}

int SDL_ShowSimpleMessageBox(Uint32, const char* title, const char* message, SDL_Window*) {
    fprintf(stderr, "%s: %s\n", title ? title : "", message ? message : "");
    return 0;
}

// Mods are PC DLLs / .so files: there is no loader for them on the Amiga.
void* SDL_LoadObject(const char*) {
    snprintf(g_error, sizeof g_error, "mods are not supported on AmigaOS");
    return nullptr;
}
void* SDL_LoadFunction(void*, const char*) { return nullptr; }
void SDL_UnloadObject(void*) {}

// SDL's names for the keys a player can bind (pcsettings.cpp shows them).
const char* SDL_GetScancodeName(SDL_Scancode sc) {
    static const char* const kLetters[] = {"A", "B", "C", "D", "E", "F", "G", "H", "I", "J", "K", "L", "M",
                                           "N", "O", "P", "Q", "R", "S", "T", "U", "V", "W", "X", "Y", "Z"};
    static const char* const kDigits[] = {"1", "2", "3", "4", "5", "6", "7", "8", "9", "0"};
    static const char* const kF[] = {"F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10", "F11", "F12"};
    if (sc >= SDL_SCANCODE_A && sc <= SDL_SCANCODE_Z) return kLetters[sc - SDL_SCANCODE_A];
    if (sc >= SDL_SCANCODE_1 && sc <= SDL_SCANCODE_0) return kDigits[sc - SDL_SCANCODE_1];
    if (sc >= SDL_SCANCODE_F1 && sc <= SDL_SCANCODE_F12) return kF[sc - SDL_SCANCODE_F1];
    switch (sc) {
        case SDL_SCANCODE_RETURN: return "Return";
        case SDL_SCANCODE_ESCAPE: return "Escape";
        case SDL_SCANCODE_BACKSPACE: return "Backspace";
        case SDL_SCANCODE_TAB: return "Tab";
        case SDL_SCANCODE_SPACE: return "Space";
        case SDL_SCANCODE_MINUS: return "-";
        case SDL_SCANCODE_EQUALS: return "=";
        case SDL_SCANCODE_LEFTBRACKET: return "[";
        case SDL_SCANCODE_RIGHTBRACKET: return "]";
        case SDL_SCANCODE_BACKSLASH: return "\\";
        case SDL_SCANCODE_SEMICOLON: return ";";
        case SDL_SCANCODE_APOSTROPHE: return "'";
        case SDL_SCANCODE_GRAVE: return "`";
        case SDL_SCANCODE_COMMA: return ",";
        case SDL_SCANCODE_PERIOD: return ".";
        case SDL_SCANCODE_SLASH: return "/";
        case SDL_SCANCODE_CAPSLOCK: return "CapsLock";
        case SDL_SCANCODE_DELETE: return "Delete";
        case SDL_SCANCODE_INSERT: return "Insert";
        case SDL_SCANCODE_HOME: return "Home";
        case SDL_SCANCODE_END: return "End";
        case SDL_SCANCODE_PAGEUP: return "PageUp";
        case SDL_SCANCODE_PAGEDOWN: return "PageDown";
        case SDL_SCANCODE_RIGHT: return "Right";
        case SDL_SCANCODE_LEFT: return "Left";
        case SDL_SCANCODE_DOWN: return "Down";
        case SDL_SCANCODE_UP: return "Up";
        case SDL_SCANCODE_KP_DIVIDE: return "Keypad /";
        case SDL_SCANCODE_KP_MULTIPLY: return "Keypad *";
        case SDL_SCANCODE_KP_MINUS: return "Keypad -";
        case SDL_SCANCODE_KP_PLUS: return "Keypad +";
        case SDL_SCANCODE_KP_ENTER: return "Keypad Enter";
        case SDL_SCANCODE_KP_PERIOD: return "Keypad .";
        case SDL_SCANCODE_KP_0: return "Keypad 0";
        case SDL_SCANCODE_KP_1: return "Keypad 1";
        case SDL_SCANCODE_KP_2: return "Keypad 2";
        case SDL_SCANCODE_KP_3: return "Keypad 3";
        case SDL_SCANCODE_KP_4: return "Keypad 4";
        case SDL_SCANCODE_KP_5: return "Keypad 5";
        case SDL_SCANCODE_KP_6: return "Keypad 6";
        case SDL_SCANCODE_KP_7: return "Keypad 7";
        case SDL_SCANCODE_KP_8: return "Keypad 8";
        case SDL_SCANCODE_KP_9: return "Keypad 9";
        case SDL_SCANCODE_LCTRL: return "Left Ctrl";
        case SDL_SCANCODE_LSHIFT: return "Left Shift";
        case SDL_SCANCODE_LALT: return "Left Alt";
        case SDL_SCANCODE_LGUI: return "Left Amiga";
        case SDL_SCANCODE_RCTRL: return "Right Ctrl";
        case SDL_SCANCODE_RSHIFT: return "Right Shift";
        case SDL_SCANCODE_RALT: return "Right Alt";
        case SDL_SCANCODE_RGUI: return "Right Amiga";
        case SDL_SCANCODE_HELP: return "Help";
        default: return "";
    }
}
