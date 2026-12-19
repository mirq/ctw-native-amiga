// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// fopen() with a large buffer for files opened for reading. newlib's default stdio buffer makes every refill a small
// dos.library Read: on the A4000's DH1: 20 MB through fread in 64 KB requests took 17.2 s (1.22 MB/s); with a 256 KB
// buffer 9.7 s, with dos Read in 64 KB pieces 8.9 s (features/stdio-buffer). The game reads game.pak, rom.wad and its
// loose files through fopen + fread (port/src/os/datafile.cpp). Linked into every program with -Wl,--wrap=fopen;
// writes keep newlib's default.
#include <cstdio>
#include <cstring>

extern "C" FILE* __real_fopen(const char* path, const char* mode);

namespace {
const size_t kReadBuffer = 64 * 1024;   // the refill size; also what a small read after a seek costs to fill
}

extern "C" FILE* __wrap_fopen(const char* path, const char* mode) {
    FILE* f = __real_fopen(path, mode);
    // read-only streams only: "r", "rb" (no '+', no 'w' / 'a'). newlib allocates the buffer and frees it at fclose;
    // if it cannot, the stream keeps its default buffer.
    if (f && mode && mode[0] == 'r' && !std::strchr(mode, '+')) std::setvbuf(f, nullptr, _IOFBF, kReadBuffer);
    return f;
}
