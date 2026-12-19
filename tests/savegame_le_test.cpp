// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// A save slot is little-endian on disk whatever the host: SaveGame's bit and word helpers on synthetic data must leave
// the same bytes on x64 and on the big-endian Amiga build, and read them back.
#include "savegame.h"
#include "stats.h"
#include <cstdio>
#include <cstring>

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

int main() {
    SaveGame sg;
    const uint8_t* d = sg.data();
    const int s = SaveGame::kScript;
    sg.setMissionPassed(39, SaveGame::kPassed);   // 2 bits, 16 to a word: shift 14 of the word at +8
    CHECK(d[s + 8] == 0x00 && d[s + 9] == 0xC0 && d[s + 10] == 0 && d[s + 11] == 0);
    CHECK(sg.isMissionPassed(39) && !sg.isMissionPassed(38));
    sg.setSafehouseOwned(33, true);               // the second word of the safehouse bits, bit 1
    CHECK(d[s + 0x38] == 0x02 && d[s + 0x39] == 0);
    CHECK(sg.safehouseOwned(33) && !sg.safehouseOwned(32));
    sg.setSafehouseOwned(31, true);               // the top bit of the first word: its last byte
    CHECK(d[s + 0x34] == 0x00 && d[s + 0x37] == 0x80);
    sg.setHelpDisplayed(40, true);                // bit 8 of the second help word
    CHECK(d[s + 0x30] == 0 && d[s + 0x31] == 0x01);
    CHECK(sg.helpDisplayed(40) && !sg.helpDisplayed(39));
    sg.setMissionPassed(39, 0);
    CHECK(d[s + 9] == 0 && !sg.isMissionPassed(39));

    // The stats section: mixed-width fields at their packed little-endian offsets, the 64-bit words included, and
    // the bytes after the 0xFC written ones left alone (the old PC code copied sizeof(StatsData) == 0x100 bytes).
    uint8_t sec[0x100];
    std::memset(sec, 0xEE, sizeof sec);
    StatsData st;
    st.criminalRating = -2;                       // +0x00 int32
    st.distance[4] = 0x11223344u;                 // +0x24
    st.lionsCollected = 0xA1B2;                   // +0x6C uint16
    st.weaponKills[23] = 0x0102;                  // +0xBC
    st.wordC8 = 0x0807060504030201ULL;            // +0xC8 uint64
    st.wordD8[0] = 0x5A; st.wordD8[2] = 0xA5;      // +0xD8 bytes
    st.radioTime[11] = 0xCAFE;                    // +0xFA
    SaveStats_ToBytes(sec, st);
    CHECK(sec[0] == 0xFE && sec[1] == 0xFF && sec[2] == 0xFF && sec[3] == 0xFF);
    CHECK(sec[0x24] == 0x44 && sec[0x25] == 0x33 && sec[0x26] == 0x22 && sec[0x27] == 0x11);
    CHECK(sec[0x6C] == 0xB2 && sec[0x6D] == 0xA1);
    CHECK(sec[0xBC] == 0x02 && sec[0xBD] == 0x01);
    for (int i = 0; i < 8; ++i) CHECK(sec[0xC8 + i] == i + 1);
    CHECK(sec[0xD8] == 0x5A && sec[0xD9] == 0 && sec[0xDA] == 0xA5);
    CHECK(sec[0xFA] == 0xFE && sec[0xFB] == 0xCA);
    CHECK(sec[0xFC] == 0xEE && sec[0xFD] == 0xEE && sec[0xFE] == 0xEE && sec[0xFF] == 0xEE);
    StatsData back;
    SaveStats_FromBytes(back, sec);
    CHECK(back.criminalRating == -2 && back.distance[4] == 0x11223344u && back.lionsCollected == 0xA1B2);
    CHECK(back.weaponKills[23] == 0x0102 && back.wordC8 == 0x0807060504030201ULL && back.radioTime[11] == 0xCAFE);
    CHECK(back.wordD8[0] == 0x5A && back.wordD8[2] == 0xA5);

    if (!g_failed) std::puts("savegame_le_test passed");
    return g_failed ? 1 : 0;
}
