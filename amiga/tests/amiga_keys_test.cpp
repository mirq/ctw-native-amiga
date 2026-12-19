// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// The Amiga raw-key table (amiga/src/amiga_keys.cpp): every code 0x00-0x7F against a fixed list written out by hand,
// the up-codes, the NewMouse wheel codes, and that no scancode is reached from two codes. Needs no hardware: runs
// on the host (g++) and under vamos.
#include "amiga_keys.h"
#include <SDL.h>
#include <cstdio>
#include <initializer_list>
#include <vector>

static int g_fail = 0;
#define CHECK(cond, ...) do { if (!(cond)) { ++g_fail; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

struct Row { unsigned code; int sc; const char* name; };

// the Amiga keyboard, by position (US layout); 0 = no key
static const Row kExpected[] = {
    {0x00, SDL_SCANCODE_GRAVE, "`"}, {0x01, SDL_SCANCODE_1, "1"}, {0x02, SDL_SCANCODE_2, "2"},
    {0x03, SDL_SCANCODE_3, "3"}, {0x04, SDL_SCANCODE_4, "4"}, {0x05, SDL_SCANCODE_5, "5"},
    {0x06, SDL_SCANCODE_6, "6"}, {0x07, SDL_SCANCODE_7, "7"}, {0x08, SDL_SCANCODE_8, "8"},
    {0x09, SDL_SCANCODE_9, "9"}, {0x0A, SDL_SCANCODE_0, "0"}, {0x0B, SDL_SCANCODE_MINUS, "-"},
    {0x0C, SDL_SCANCODE_EQUALS, "="}, {0x0D, SDL_SCANCODE_BACKSLASH, "\\"}, {0x0E, 0, "none"},
    {0x0F, SDL_SCANCODE_KP_0, "kp0"},
    {0x10, SDL_SCANCODE_Q, "Q"}, {0x11, SDL_SCANCODE_W, "W"}, {0x12, SDL_SCANCODE_E, "E"},
    {0x13, SDL_SCANCODE_R, "R"}, {0x14, SDL_SCANCODE_T, "T"}, {0x15, SDL_SCANCODE_Y, "Y"},
    {0x16, SDL_SCANCODE_U, "U"}, {0x17, SDL_SCANCODE_I, "I"}, {0x18, SDL_SCANCODE_O, "O"},
    {0x19, SDL_SCANCODE_P, "P"}, {0x1A, SDL_SCANCODE_LEFTBRACKET, "["}, {0x1B, SDL_SCANCODE_RIGHTBRACKET, "]"},
    {0x1C, 0, "none"}, {0x1D, SDL_SCANCODE_KP_1, "kp1"}, {0x1E, SDL_SCANCODE_KP_2, "kp2"},
    {0x1F, SDL_SCANCODE_KP_3, "kp3"},
    {0x20, SDL_SCANCODE_A, "A"}, {0x21, SDL_SCANCODE_S, "S"}, {0x22, SDL_SCANCODE_D, "D"},
    {0x23, SDL_SCANCODE_F, "F"}, {0x24, SDL_SCANCODE_G, "G"}, {0x25, SDL_SCANCODE_H, "H"},
    {0x26, SDL_SCANCODE_J, "J"}, {0x27, SDL_SCANCODE_K, "K"}, {0x28, SDL_SCANCODE_L, "L"},
    {0x29, SDL_SCANCODE_SEMICOLON, ";"}, {0x2A, SDL_SCANCODE_APOSTROPHE, "'"},
    {0x2B, SDL_SCANCODE_NONUSHASH, "#"}, {0x2C, 0, "none"}, {0x2D, SDL_SCANCODE_KP_4, "kp4"},
    {0x2E, SDL_SCANCODE_KP_5, "kp5"}, {0x2F, SDL_SCANCODE_KP_6, "kp6"},
    {0x30, SDL_SCANCODE_NONUSBACKSLASH, "<>"}, {0x31, SDL_SCANCODE_Z, "Z"}, {0x32, SDL_SCANCODE_X, "X"},
    {0x33, SDL_SCANCODE_C, "C"}, {0x34, SDL_SCANCODE_V, "V"}, {0x35, SDL_SCANCODE_B, "B"},
    {0x36, SDL_SCANCODE_N, "N"}, {0x37, SDL_SCANCODE_M, "M"}, {0x38, SDL_SCANCODE_COMMA, ","},
    {0x39, SDL_SCANCODE_PERIOD, "."}, {0x3A, SDL_SCANCODE_SLASH, "/"}, {0x3B, 0, "none"},
    {0x3C, SDL_SCANCODE_KP_PERIOD, "kp."}, {0x3D, SDL_SCANCODE_KP_7, "kp7"}, {0x3E, SDL_SCANCODE_KP_8, "kp8"},
    {0x3F, SDL_SCANCODE_KP_9, "kp9"},
    {0x40, SDL_SCANCODE_SPACE, "space"}, {0x41, SDL_SCANCODE_BACKSPACE, "backspace"},
    {0x42, SDL_SCANCODE_TAB, "tab"}, {0x43, SDL_SCANCODE_KP_ENTER, "kpenter"},
    {0x44, SDL_SCANCODE_RETURN, "return"}, {0x45, SDL_SCANCODE_ESCAPE, "esc"},
    {0x46, SDL_SCANCODE_DELETE, "del"}, {0x47, SDL_SCANCODE_INSERT, "insert*"},
    {0x48, SDL_SCANCODE_PAGEUP, "pgup*"}, {0x49, SDL_SCANCODE_PAGEDOWN, "pgdn*"},
    {0x4A, SDL_SCANCODE_KP_MINUS, "kp-"}, {0x4B, SDL_SCANCODE_F11, "f11*"},
    {0x4C, SDL_SCANCODE_UP, "up"}, {0x4D, SDL_SCANCODE_DOWN, "down"}, {0x4E, SDL_SCANCODE_RIGHT, "right"},
    {0x4F, SDL_SCANCODE_LEFT, "left"},
    {0x50, SDL_SCANCODE_F1, "F1"}, {0x51, SDL_SCANCODE_F2, "F2"}, {0x52, SDL_SCANCODE_F3, "F3"},
    {0x53, SDL_SCANCODE_F4, "F4"}, {0x54, SDL_SCANCODE_F5, "F5"}, {0x55, SDL_SCANCODE_F6, "F6"},
    {0x56, SDL_SCANCODE_F7, "F7"}, {0x57, SDL_SCANCODE_F8, "F8"}, {0x58, SDL_SCANCODE_F9, "F9"},
    {0x59, SDL_SCANCODE_F10, "F10"}, {0x5A, SDL_SCANCODE_KP_LEFTPAREN, "kp("},
    {0x5B, SDL_SCANCODE_KP_RIGHTPAREN, "kp)"}, {0x5C, SDL_SCANCODE_KP_DIVIDE, "kp/"},
    {0x5D, SDL_SCANCODE_KP_MULTIPLY, "kp*"}, {0x5E, SDL_SCANCODE_KP_PLUS, "kp+"},
    {0x5F, SDL_SCANCODE_HELP, "help"},
    {0x60, SDL_SCANCODE_LSHIFT, "lshift"}, {0x61, SDL_SCANCODE_RSHIFT, "rshift"},
    {0x62, SDL_SCANCODE_CAPSLOCK, "caps"}, {0x63, SDL_SCANCODE_LCTRL, "ctrl"},
    {0x64, SDL_SCANCODE_LALT, "lalt"}, {0x65, SDL_SCANCODE_RALT, "ralt"},
    {0x66, SDL_SCANCODE_LGUI, "lamiga"}, {0x67, SDL_SCANCODE_RGUI, "ramiga"},
    {0x68, 0, "lmb"}, {0x69, 0, "rmb"}, {0x6A, 0, "mmb"}, {0x6D, 0, "none"},
    {0x72, 0, "none"}, {0x77, 0, "none"}, {0x78, 0, "reset warning"}, {0x79, 0, "none"},
    {0x7A, 0, "wheel up"}, {0x7B, 0, "wheel down"}, {0x7C, 0, "none"}, {0x7F, 0, "none"},
    // USB / Poseidon extras (marked * above too): not on the A500 keyboard
    {0x6B, SDL_SCANCODE_PRINTSCREEN, "print*"}, {0x6C, SDL_SCANCODE_SCROLLLOCK, "scroll*"},
    {0x6E, SDL_SCANCODE_PAUSE, "pause*"}, {0x6F, SDL_SCANCODE_F12, "f12*"},
    {0x70, SDL_SCANCODE_HOME, "home*"}, {0x71, SDL_SCANCODE_END, "end*"},
};

int main() {
    // every listed code, down and up
    for (const Row& r : kExpected) {
        CHECK(AmigaKeys_Scancode(r.code) == r.sc, "code 0x%02X (%s): got %d want %d", r.code, r.name,
              AmigaKeys_Scancode(r.code), r.sc);
        bool down = false;
        int sc = AmigaKeys_Decode(r.code, &down);
        CHECK(sc == r.sc && down, "decode down 0x%02X", r.code);
        sc = AmigaKeys_Decode(r.code | 0x80, &down);
        CHECK(sc == r.sc && !down, "decode up 0x%02X", r.code | 0x80);
    }
    // the 0x00-0x67 block has exactly the listed keys: count the codes the table maps, against the list
    int mapped = 0, listed = 0;
    for (unsigned c = 0; c <= 0x67; ++c) mapped += AmigaKeys_Scancode(c) != 0;
    for (const Row& r : kExpected) listed += r.code <= 0x67 && r.sc != 0;
    CHECK(mapped == listed, "codes 0x00-0x67 mapped: %d, listed: %d", mapped, listed);
    // no two codes give the same scancode, and every one is a valid SDL scancode
    for (unsigned a = 0; a < 0x80; ++a) {
        const int s = AmigaKeys_Scancode(a);
        CHECK(s >= 0 && s < SDL_NUM_SCANCODES, "code 0x%02X: scancode %d out of range", a, s);
        for (unsigned b = a + 1; b < 0x80 && s; ++b)
            CHECK(AmigaKeys_Scancode(b) != s, "codes 0x%02X and 0x%02X both give %d", a, b, s);
    }
    CHECK(mapped >= 90, "only %d keys mapped", mapped);
    // the up bit is ignored by Scancode, and the code is masked to 7 bits
    CHECK(AmigaKeys_Scancode(0xC4) == SDL_SCANCODE_RETURN, "up bit");
    // NewMouse wheel
    CHECK(AmigaKeys_Wheel(0x7A) == 1 && AmigaKeys_Wheel(0x7B) == -1 && AmigaKeys_Wheel(0x44) == 0 &&
          AmigaKeys_Wheel(0xFA) == 0, "wheel");
    // typed text (MapRawKey bytes -> UTF-8)
    {
        auto text = [](std::initializer_list<unsigned char> v) {
            std::vector<unsigned char> b(v);
            return AmigaKeys_Text(b.data(), (int)b.size());
        };
        CHECK(text({'a'}) == "a", "text a");
        CHECK(text({0xE9}) == "\xC3\xA9", "text e-acute");
        CHECK(text({0xFC}) == "\xC3\xBC", "text u-umlaut");
        CHECK(text({0xA3}) == "\xC2\xA3", "text pound");
        CHECK(text({0xB4, 'e'}) == "\xC2\xB4" "e", "text two printable bytes");
        CHECK(text({8}) == "\b", "backspace");
        std::string rep;
        for (int i = 0; i < 3; ++i) rep += text({8});
        CHECK(rep == "\b\b\b", "repeated backspace");
        CHECK(text({0x9B, 'A'}).empty(), "cursor up CSI");
        CHECK(text({0x9B, 'B'}).empty(), "cursor down CSI");
        CHECK(text({0x9B, '0', '~'}).empty(), "F1 CSI");
        CHECK(text({0x9B, '1', '0', '~'}).empty(), "F11 CSI");
        CHECK(text({0x9B, '?', '~'}).empty(), "Help CSI");
        CHECK(text({0x0D}).empty() && text({0x09}).empty() && text({0x1B}).empty() && text({0x7F}).empty(),
              "Return Tab Esc Del");
        CHECK(text({0x08, 'x'}).empty(), "backspace with a tail");
        CHECK(text({'a', 0x9B, 'x'}) == "ax", "control byte after text dropped");
        CHECK(AmigaKeys_Text(nullptr, 3).empty() && AmigaKeys_Text((const unsigned char*)"a", 0).empty() &&
              AmigaKeys_Text((const unsigned char*)"a", -1).empty(), "empty / negative");
    }
    printf("amiga_keys: %s (%d keys, %d failures)\n", g_fail ? "FAILED" : "ok", mapped, g_fail);
    return g_fail ? 1 : 0;
}
