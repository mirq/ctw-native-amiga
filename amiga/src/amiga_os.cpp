// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// The OS_* file and time functions of port/src/os/os.h for AmigaOS (newlib), as os_sdl.cpp does them on the PC.
// AmigaDOS file names are case-insensitive, so the PC's case-folding path resolver is not needed: a path is the
// root, a '/' and the game's relative name with '\' turned into '/'.
#include "os/os.h"
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifdef __amigaos__
// Stack cookie, for systems whose loader honours it (unverified on 3.x). Independently of it, amiga_stack.cpp
// moves main onto a 1 MB stack when the one it was given is smaller (the audio std::thread inherits that size).
extern "C" __attribute__((used)) const char __stack_cookie_ctw[] = "$STACK: 1048576";
#endif

static std::string g_resRoot = "data", g_docRoot = "saves";

static std::string join(const std::string& root, const char* rel) {
    std::string r = rel ? rel : "";
    for (char& c : r)
        if (c == '\\') c = '/';
    while (r.compare(0, 2, "./") == 0) r.erase(0, 2);
    if (root.empty()) return r;
    const char last = root.back();
    return last == '/' || last == ':' ? root + r : root + "/" + r;
}

// mkdir -p for the parent of `path` (saves go into a drawer made on the first write, as on the PC)
static void makeParents(const std::string& path) {
    for (size_t i = 0; i < path.size(); ++i) {
        if (path[i] != '/' || i == 0) continue;
        const std::string dir = path.substr(0, i);
        if (!dir.empty() && dir.back() != ':') mkdir(dir.c_str(), 0755);
    }
}

struct OSFile { FILE* fp = nullptr; };

void OS_SetResourceRoot(const char* d) { g_resRoot = d ? d : ""; }
void OS_SetDocumentsRoot(const char* d) { g_docRoot = d ? d : ""; }

int OS_FileOpen(OSFileDataArea area, void** out, const char* path, OSFileAccessType acc) {
    const bool docs = area == OS_AREA_DOCUMENTS || acc == OS_FILE_WRITE || acc == OS_FILE_READWRITE;
    const std::string full = join(docs ? g_docRoot : g_resRoot, path);
    if (acc == OS_FILE_WRITE || acc == OS_FILE_READWRITE) makeParents(full);
    FILE* fp = nullptr;
    switch (acc) {
        case OS_FILE_WRITE: fp = fopen(full.c_str(), "wb"); break;
        case OS_FILE_READWRITE:
            fp = fopen(full.c_str(), "rb+");
            if (!fp) fp = fopen(full.c_str(), "wb+");
            break;
        default: fp = fopen(full.c_str(), "rb"); break;
    }
    if (!fp) { *out = nullptr; return OS_FAIL; }
    *out = new OSFile{fp};
    return OS_OK;
}
int OS_FileRead(void* f, void* dst, int n) {
    if (n == 0) return OS_OK;
    const size_t got = fread(dst, 1, (size_t)n, ((OSFile*)f)->fp);
    return got == (size_t)n ? OS_OK : OS_EOF;
}
int OS_FileWrite(void* f, void* src, int n) {
    return fwrite(src, 1, (size_t)n, ((OSFile*)f)->fp) == (size_t)n ? OS_OK : OS_FAIL;
}
int OS_FileSetPosition(void* f, int pos) { return fseek(((OSFile*)f)->fp, pos, SEEK_SET) == 0 ? OS_OK : OS_SEEK_ERROR; }
int OS_FileGetPosition(void* f) { return (int)ftell(((OSFile*)f)->fp); }
int OS_FileSize(void* f) {
    FILE* fp = ((OSFile*)f)->fp;
    const long cur = ftell(fp);
    fseek(fp, 0, SEEK_END);
    const long size = ftell(fp);
    fseek(fp, cur, SEEK_SET);
    return (int)size;
}
int OS_FileClose(void* f) {
    if (f) {
        fclose(((OSFile*)f)->fp);
        delete (OSFile*)f;
    }
    return OS_OK;
}
int OS_FileFlush(void* f) { return fflush(((OSFile*)f)->fp) == 0 ? OS_OK : OS_FAIL; }
int OS_FileDelete(OSFileDataArea, const char* path) {
    return remove(join(g_docRoot, path).c_str()) == 0 ? OS_OK : OS_FAIL;
}

// ---------------------------------------------------------------- time
// newlib's CLOCK_MONOTONIC reads timer.device's E-clock-class counter (DOSBase->dl_TimeReq, microsecond class;
// CLOCK_REALTIME would be 20 ms ticks). Seconds since this file's static initialiser ran.
static double nowSeconds() {
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec * 1e-9;
}
static const double g_t0 = nowSeconds();

double OS_TimeAccurate() { return nowSeconds() - g_t0; }
int OS_TimeMS() { return (int)(OS_TimeAccurate() * 1000.0); }
void OS_ThreadSleep(int us) {
    if (us > 0) usleep((useconds_t)us);
}

bool OS_ShowingSplashScreen() { return false; }
