// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
#include "amiga_keys.h"
#include <SDL.h>

int AmigaKeys_Scancode(unsigned code) {
    code &= 0x7F;
    // Rows of the Amiga keyboard (0x00-0x67), then the extra codes of USB keyboards through Poseidon / the A4000
    // and later keyboards (0x47-0x49, 0x4B, 0x6C-0x6F, 0x70-0x71: unverified on this machine).
    if (code >= 0x01 && code <= 0x09) return SDL_SCANCODE_1 + (int)(code - 0x01);          // 1..9
    if (code >= 0x50 && code <= 0x59) return SDL_SCANCODE_F1 + (int)(code - 0x50);         // F1..F10
    static const unsigned char kRow1[10] = {SDL_SCANCODE_Q, SDL_SCANCODE_W, SDL_SCANCODE_E, SDL_SCANCODE_R,
                                            SDL_SCANCODE_T, SDL_SCANCODE_Y, SDL_SCANCODE_U, SDL_SCANCODE_I,
                                            SDL_SCANCODE_O, SDL_SCANCODE_P};
    static const unsigned char kRow2[9] = {SDL_SCANCODE_A, SDL_SCANCODE_S, SDL_SCANCODE_D, SDL_SCANCODE_F,
                                           SDL_SCANCODE_G, SDL_SCANCODE_H, SDL_SCANCODE_J, SDL_SCANCODE_K,
                                           SDL_SCANCODE_L};
    static const unsigned char kRow3[7] = {SDL_SCANCODE_Z, SDL_SCANCODE_X, SDL_SCANCODE_C, SDL_SCANCODE_V,
                                           SDL_SCANCODE_B, SDL_SCANCODE_N, SDL_SCANCODE_M};
    if (code >= 0x10 && code <= 0x19) return kRow1[code - 0x10];
    if (code >= 0x20 && code <= 0x28) return kRow2[code - 0x20];
    if (code >= 0x31 && code <= 0x37) return kRow3[code - 0x31];
    switch (code) {
    case 0x00: return SDL_SCANCODE_GRAVE;
    case 0x0A: return SDL_SCANCODE_0;
    case 0x0B: return SDL_SCANCODE_MINUS;
    case 0x0C: return SDL_SCANCODE_EQUALS;
    case 0x0D: return SDL_SCANCODE_BACKSLASH;
    case 0x0F: return SDL_SCANCODE_KP_0;
    case 0x1A: return SDL_SCANCODE_LEFTBRACKET;
    case 0x1B: return SDL_SCANCODE_RIGHTBRACKET;
    case 0x1D: return SDL_SCANCODE_KP_1;
    case 0x1E: return SDL_SCANCODE_KP_2;
    case 0x1F: return SDL_SCANCODE_KP_3;
    case 0x29: return SDL_SCANCODE_SEMICOLON;
    case 0x2A: return SDL_SCANCODE_APOSTROPHE;
    case 0x2B: return SDL_SCANCODE_NONUSHASH;
    case 0x2D: return SDL_SCANCODE_KP_4;
    case 0x2E: return SDL_SCANCODE_KP_5;
    case 0x2F: return SDL_SCANCODE_KP_6;
    case 0x30: return SDL_SCANCODE_NONUSBACKSLASH;   // the '<' '>' key left of Z
    case 0x38: return SDL_SCANCODE_COMMA;
    case 0x39: return SDL_SCANCODE_PERIOD;
    case 0x3A: return SDL_SCANCODE_SLASH;
    case 0x3C: return SDL_SCANCODE_KP_PERIOD;
    case 0x3D: return SDL_SCANCODE_KP_7;
    case 0x3E: return SDL_SCANCODE_KP_8;
    case 0x3F: return SDL_SCANCODE_KP_9;
    case 0x40: return SDL_SCANCODE_SPACE;
    case 0x41: return SDL_SCANCODE_BACKSPACE;
    case 0x42: return SDL_SCANCODE_TAB;
    case 0x43: return SDL_SCANCODE_KP_ENTER;
    case 0x44: return SDL_SCANCODE_RETURN;
    case 0x45: return SDL_SCANCODE_ESCAPE;
    case 0x46: return SDL_SCANCODE_DELETE;
    case 0x47: return SDL_SCANCODE_INSERT;
    case 0x48: return SDL_SCANCODE_PAGEUP;
    case 0x49: return SDL_SCANCODE_PAGEDOWN;
    case 0x4A: return SDL_SCANCODE_KP_MINUS;
    case 0x4B: return SDL_SCANCODE_F11;
    case 0x4C: return SDL_SCANCODE_UP;
    case 0x4D: return SDL_SCANCODE_DOWN;
    case 0x4E: return SDL_SCANCODE_RIGHT;
    case 0x4F: return SDL_SCANCODE_LEFT;
    case 0x5A: return SDL_SCANCODE_KP_LEFTPAREN;
    case 0x5B: return SDL_SCANCODE_KP_RIGHTPAREN;
    case 0x5C: return SDL_SCANCODE_KP_DIVIDE;
    case 0x5D: return SDL_SCANCODE_KP_MULTIPLY;
    case 0x5E: return SDL_SCANCODE_KP_PLUS;
    case 0x5F: return SDL_SCANCODE_HELP;
    case 0x60: return SDL_SCANCODE_LSHIFT;
    case 0x61: return SDL_SCANCODE_RSHIFT;
    case 0x62: return SDL_SCANCODE_CAPSLOCK;
    case 0x63: return SDL_SCANCODE_LCTRL;
    case 0x64: return SDL_SCANCODE_LALT;
    case 0x65: return SDL_SCANCODE_RALT;
    case 0x66: return SDL_SCANCODE_LGUI;   // left Amiga
    case 0x67: return SDL_SCANCODE_RGUI;   // right Amiga
    case 0x6B: return SDL_SCANCODE_PRINTSCREEN;
    case 0x6C: return SDL_SCANCODE_SCROLLLOCK;
    case 0x6E: return SDL_SCANCODE_PAUSE;
    case 0x6F: return SDL_SCANCODE_F12;
    case 0x70: return SDL_SCANCODE_HOME;
    case 0x71: return SDL_SCANCODE_END;
    default: return 0;
    }
}

int AmigaKeys_Decode(unsigned rawcode, bool* down) {
    if (down) *down = (rawcode & 0x80) == 0;
    return AmigaKeys_Scancode(rawcode);
}

int AmigaKeys_Wheel(unsigned code) {
    if (code == 0x7A) return 1;
    if (code == 0x7B) return -1;
    return 0;
}

std::string AmigaKeys_Text(const unsigned char* b, int n) {
    std::string out;
    if (!b || n <= 0) return out;
    if (b[0] == 8) {
        if (n == 1) out += '\b';
        return out;
    }
    if (b[0] < 0x20 || (b[0] >= 0x7F && b[0] < 0xA0)) return out;   // Return, Tab, Esc, Del, CSI ...: keys, not text
    for (int i = 0; i < n; ++i) {
        const unsigned char c = b[i];
        if (c < 0x20 || (c >= 0x7F && c < 0xA0)) continue;
        if (c < 0x80) {
            out += (char)c;
        } else {
            out += (char)(0xC0 | (c >> 6));
            out += (char)(0x80 | (c & 0x3F));
        }
    }
    return out;
}
