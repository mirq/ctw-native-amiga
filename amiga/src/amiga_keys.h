// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// Amiga raw key codes (IDCMP_RAWKEY, 0x00-0x7F, up-codes |0x80) -> SDL scancodes. The table is positional (the key
// at that place on a US keyboard), as SDL's scancodes are; typed text goes through keymap.library instead.
// No AmigaOS headers here: the host test runs it on the PC.
#pragma once
#include <string>

// The SDL scancode (SDL_SCANCODE_*) of raw key code `code` (0x00-0x7F; the up bit 0x80 is ignored), or 0 when the
// code is no key (0x68-0x6F gap, qualifiers' reserved codes, 0x78-0x7F keyboard status and NewMouse wheel codes).
int AmigaKeys_Scancode(unsigned code);

// Decodes an IDCMP_RAWKEY code: `*down` is false for an up-code (bit 0x80). Returns the scancode or 0.
int AmigaKeys_Decode(unsigned rawcode, bool* down);

// NewMouse wheel codes (sent as raw keys, down only): 0x7A up, 0x7B down. Returns +1 / -1, or 0.
int AmigaKeys_Wheel(unsigned code);

// The typed text of one key press from keymap.library's MapRawKey: `n` bytes (Latin-1, as MapRawKey returns them) ->
// UTF-8 for HostInput_AddText. Backspace (a single 0x08) -> "\b". A result starting with a control code, 0x7F or
// the CSI 0x9B (cursor keys, function keys: 0x9B 'A', 0x9B '0' '~') is no text: the whole sequence is dropped, none
// of its tail ('A', '~') leaks in. Control and C1 bytes after a printable first byte are dropped.
std::string AmigaKeys_Text(const unsigned char* bytes, int n);
