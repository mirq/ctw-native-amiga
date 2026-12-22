// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// What the WarpOS build replaces of the SDK's C library (newlib under MOS2WOS), and the task's start and end.
// An AmigaOS call from the PowerPC is a switch to the 68k and back (0.4 to 5 ms on an MPC7410 board), so the clock and
// the waits stay on the PPC. The clock and the exception record are from the author's OpenCMR2 port (GPL-3.0,
// src/platform/warpos), proven on the A4000 with its MPC7410.
//
// Everything here works from static constructors: startupwos.o sets SysBase, DOSBase and PowerPCBase before them, and
// the clock and the variables start on first use.
#include "wos_os.h"
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include "wos_amiga.h"

// ---------------------------------------------------------------- the clock
// Its rate (bus clock / 4) differs between boards: measured against DateStamp (1/50 s) over 100 ms at the first call,
// then over the whole run about once a second. Time is accumulated, so a better rate never makes it jump.
static uint64_t readTimeBase() {
    uint32_t hi, lo, hi2;
    do {
        __asm__ volatile("mftbu %0" : "=r"(hi));
        __asm__ volatile("mftb  %0" : "=r"(lo));
        __asm__ volatile("mftbu %0" : "=r"(hi2));
    } while (hi != hi2);
    return ((uint64_t)hi << 32) | lo;
}

static int64_t dateStampTicks() {
    struct DateStamp s;
    DateStamp(&s);
    return (int64_t)s.ds_Days * 4320000 + (int64_t)s.ds_Minute * 3000 + s.ds_Tick;
}

static bool g_started;
static uint64_t g_rate, g_last, g_calStart, g_calLast, g_micros, g_remainder;
static int64_t g_calStartTicks;

// (the upper limit is far over any board's: under qemu-ppc the time base runs at the PC's TSC rate)
static bool plausible(uint64_t rate) { return rate >= 1000000u && rate <= 10000000000ull; }

static void startClock() {
    const int64_t tick = dateStampTicks();
    int64_t edge;
    while ((edge = dateStampTicks()) == tick) {}   // from one tick's edge to the fifth after it
    const uint64_t t0 = readTimeBase();
    while (dateStampTicks() < edge + 5) {}
    const uint64_t t1 = readTimeBase();
    const uint64_t rate = (t1 - t0) * 10u;
    g_rate = plausible(rate) ? rate : 25000000u;
    g_last = g_calStart = g_calLast = t1;
    g_calStartTicks = edge + 5;
    g_started = true;
}

uint64_t Wos_Micros(void) {
    if (!g_started) {
        startClock();
        return 0;
    }
    const uint64_t now = readTimeBase();
    if (now - g_calLast >= g_rate) {
        const int64_t ticks = dateStampTicks() - g_calStartTicks;
        g_calLast = now;
        if (ticks >= 250) {
            const uint64_t rate = (now - g_calStart) * 50u / (uint64_t)ticks;
            if (plausible(rate)) g_rate = rate;
        }
    }
    const uint64_t step = (now - g_last) * 1000000u + g_remainder;
    g_last = now;
    g_micros += step / g_rate;
    g_remainder = step % g_rate;
    return g_micros;
}

uint32_t Wos_TimeBaseRate(void) { return (uint32_t)g_rate; }

extern "C" int clock_gettime(clockid_t, struct timespec* t) {
    const uint64_t us = Wos_Micros();
    t->tv_sec = (time_t)(us / 1000000u);
    t->tv_nsec = (long)(us % 1000000u) * 1000;
    return 0;
}

static void (*g_idleHook)(void);
void Wos_SetIdleHook(void (*hook)(void)) { g_idleHook = hook; }

// Spins: WarpOS's own waits oversleep by about 13 ms, and the 68k runs on meanwhile.
extern "C" int usleep(useconds_t us) {
    const uint64_t end = Wos_Micros() + us;
    uint64_t next = 0;
    for (;;) {
        const uint64_t now = Wos_Micros();
        if (now >= end) return 0;
        if (g_idleHook && now >= next) {
            g_idleHook();
            next = now + 5000;
        }
    }
}

// ---------------------------------------------------------------- caches
void Wos_FlushData(const void* start, uint32_t bytes) {
    uintptr_t p = (uintptr_t)start & ~(uintptr_t)31;
    const uintptr_t end = (uintptr_t)start + bytes;
    for (; p < end; p += 32) __asm__ volatile("dcbf 0,%0" : : "r"(p) : "memory");
    __asm__ volatile("sync" : : : "memory");
}

// ---------------------------------------------------------------- variables
// newlib's getenv never sees AmigaDOS variables. Each name is looked up once and the answer kept, found or not, as on
// the 68k (src/amiga_env.cpp says why): a variable changed during the run is not seen.
extern "C" char* getenv(const char* name) {
    struct Entry { char name[32]; char* value; };
    static Entry cache[64];
    static int used;
    if (!name || !*name || strlen(name) >= sizeof cache[0].name || !DOSBase) return nullptr;
    for (int i = 0; i < used; ++i)
        if (strcmp(cache[i].name, name) == 0) return cache[i].value;
    char buf[256];
    LONG n = GetVar((STRPTR)name, (STRPTR)buf, sizeof buf, 0);   // the Shell's local variable first, then ENV:
    if (n >= (LONG)sizeof buf) n = sizeof buf - 1;
    char* value = nullptr;
    if (n >= 0 && (value = (char*)malloc((size_t)n + 1)) != nullptr) {
        memcpy(value, buf, (size_t)n);
        value[n] = 0;
    }
    if (used < 64) {   // shortcut: past 64 names each call asks AmigaDOS again (and leaks the answer); the port asks for ~40
        strcpy(cache[used].name, name);
        cache[used++].value = value;
    }
    return value;
}

int Wos_TakeEnvFlag(const char* name) {
    char v[8];
    if (GetVar((STRPTR)name, (STRPTR)v, sizeof v, GVF_GLOBAL_ONLY) < 0) return 0;
    DeleteVar((STRPTR)name, GVF_GLOBAL_ONLY);
    return 1;
}

// ---------------------------------------------------------------- files: newlib's stat has faulted under WarpOS
// A POSIX path as AmigaDOS reads it: "./" and "/." parts go, "//" is one separator (an empty part is the parent there).
static std::string amigaPath(const char* path) {
    std::string out;
    const char* p = path;
    if (const char* colon = strchr(path, ':')) {
        out.assign(path, (size_t)(colon + 1 - path));
        p = colon + 1;
    } else if (*p == '/') {
        out = "/";   // (an absolute host path under wosrun)
    }
    bool first = true, up = false;
    while (*p) {
        while (*p == '/') ++p;
        const char* e = p;
        while (*e && *e != '/') ++e;
        const size_t n = (size_t)(e - p);
        if (n && !(n == 1 && p[0] == '.')) {
            if (!first) out += '/';
            up = n == 2 && p[0] == '.' && p[1] == '.';
            if (!up) out.append(p, n);   // "..": an empty part
            first = false;
        }
        p = e;
    }
    if (up) out += '/';   // (an empty last part needs its own separator)
    return out;
}

static int fail(LONG ioErr) {
    switch (ioErr) {
        case ERROR_OBJECT_NOT_FOUND: case ERROR_DIR_NOT_FOUND: case ERROR_DEVICE_NOT_MOUNTED: errno = ENOENT; break;
        case ERROR_OBJECT_EXISTS: errno = EEXIST; break;
        case ERROR_OBJECT_WRONG_TYPE: errno = ENOTDIR; break;
        case ERROR_NO_FREE_STORE: errno = ENOMEM; break;
        case ERROR_DISK_FULL: errno = ENOSPC; break;
        default: errno = EACCES; break;
    }
    return -1;
}

union Fib { struct FileInfoBlock fib; ULONG align; };   // AmigaDOS wants it on a longword

static void fillStat(const struct FileInfoBlock& f, struct stat* st) {
    memset(st, 0, sizeof *st);
    const bool dir = f.fib_DirEntryType > 0;
    st->st_mode = (mode_t)((dir ? S_IFDIR : S_IFREG) | 0755);
    st->st_nlink = 1;
    st->st_ino = (ino_t)f.fib_DiskKey;
    st->st_size = dir ? 0 : f.fib_Size;
    st->st_blksize = 512;
    st->st_blocks = f.fib_NumBlocks;
    st->st_mtime = st->st_atime = st->st_ctime = (time_t)(252460800 + f.fib_Date.ds_Days * 86400 +   // 1978
                                                          f.fib_Date.ds_Minute * 60 + f.fib_Date.ds_Tick / 50);
}

extern "C" int stat(const char* path, struct stat* st) {
    const std::string name = amigaPath(path);   // (Lock is a macro of statements: a temporary would be gone at the call)
    const BPTR lock = Lock((STRPTR)name.c_str(), ACCESS_READ);
    if (!lock) return fail(IoErr());
    Fib f;
    const bool ok = Examine(lock, &f.fib) != 0;
    const LONG err = ok ? 0 : IoErr();
    UnLock(lock);
    if (!ok) return fail(err);
    fillStat(f.fib, st);
    return 0;
}

extern "C" int mkdir(const char* path, mode_t) {
    const std::string p = amigaPath(path);
    const BPTR lock = CreateDir((STRPTR)p.c_str());
    if (!lock) {
        const LONG err = IoErr();
        struct stat st;   // some file systems answer "in use" for a drawer that exists
        if (stat(path, &st) == 0) { errno = EEXIST; return -1; }
        return fail(err);
    }
    UnLock(lock);
    return 0;
}

extern "C" long pathconf(const char*, int) { errno = EINVAL; return -1; }   // std::filesystem asks; it has a default
// No answer to give: std::filesystem would join it to "PROGDIR:data", which is not absolute to it. Data_List falls back
// to the names alone when this fails (port/src/os/datafile.cpp), as on the 68k.
extern "C" char* getcwd(char*, size_t) { errno = ENOENT; return nullptr; }

struct Dir { BPTR lock; Fib f; struct dirent e; };

extern "C" DIR* opendir(const char* path) {
    const std::string name = amigaPath(path);   // (Lock is a macro of statements: a temporary would be gone at the call)
    const BPTR lock = Lock((STRPTR)name.c_str(), ACCESS_READ);
    if (!lock) { fail(IoErr()); return nullptr; }
    Dir* d = new Dir;
    d->lock = lock;
    if (!Examine(lock, &d->f.fib) || d->f.fib.fib_DirEntryType <= 0) {
        UnLock(lock);
        delete d;
        errno = ENOTDIR;
        return nullptr;
    }
    return (DIR*)d;
}

extern "C" struct dirent* readdir(DIR* dir) {
    Dir* d = (Dir*)dir;
    if (!ExNext(d->lock, &d->f.fib)) {
        const LONG err = IoErr();
        if (err != ERROR_NO_MORE_ENTRIES) fail(err);
        return nullptr;
    }
    memset(&d->e, 0, sizeof d->e);
    d->e.d_fileno = (u_int32_t)d->f.fib.fib_DiskKey;
    d->e.d_type = d->f.fib.fib_DirEntryType > 0 ? DT_DIR : DT_REG;
    strncpy(d->e.d_name, (const char*)d->f.fib.fib_FileName, sizeof d->e.d_name - 1);
    d->e.d_namlen = (u_int8_t)strlen(d->e.d_name);
    d->e.d_reclen = sizeof d->e;
    return &d->e;
}

extern "C" int closedir(DIR* dir) {
    Dir* d = (Dir*)dir;
    UnLock(d->lock);
    delete d;
    return 0;
}

// ---------------------------------------------------------------- the PPC exception record
// A PPC exception ends the task without a word: WarpOS opens its requester on the Workbench screen, behind the game's.
// The first one's context is kept here and pushed out of the PPC's cache, so a 68k-side memory reader finds it:
//   [0] 0xe5c0 once set  [1] exception id  [2] pc  [3] srr1  [4] dar  [5] dsisr  [6] lr  [7] ctr  [8..39] r0..r31
// The log's first line gives its address and main's; main's in the .debug.elf (nm) minus the run-time one is the offset
// from pc and lr to addr2line's addresses.
extern "C" { volatile uint32_t g_wosException[40] __attribute__((aligned(32))); }
static APTR g_excHandler;

static ULONG onException(struct EXCContext* c) {
    if (g_wosException[0] != 0xe5c0) {
        g_wosException[1] = c->ec_ExcID;
        g_wosException[2] = c->ec_UPC.ec_SRR0;
        g_wosException[3] = c->ec_SRR1;
        g_wosException[4] = c->ec_DAR;
        g_wosException[5] = c->ec_DSISR;
        g_wosException[6] = c->ec_LR;
        g_wosException[7] = c->ec_CTR;
        for (int i = 0; i < 32; ++i) g_wosException[8 + i] = c->ec_GPR[i];
        g_wosException[0] = 0xe5c0;
        for (int i = 0; i < 48; i += 8) __asm__ volatile("dcbst 0,%0" : : "r"((uintptr_t)g_wosException + i * 4) : "memory");
        __asm__ volatile("sync");
    }
    return EXCRETURN_NORMAL;
}

static void removeHandler() {
    if (g_excHandler) RemExcHandler(g_excHandler);
    g_excHandler = nullptr;
}

// ---------------------------------------------------------------- the program's start (ld --wrap=main)
extern "C" int __real_main(int argc, char** argv);
extern "C" int __wrap_main(int argc, char** argv) {
    // CTW_LOG=file: stderr goes there, line by line (a script's ">file" catches stdout only)
    if (const char* log = getenv("CTW_LOG"); log && *log && freopen(log, "w", stderr)) setvbuf(stderr, nullptr, _IOLBF, 1024);
    struct TagItem tags[] = {{EXCATTR_CODE, (ULONG)onException}, {EXCATTR_DATA, 0}, {EXCATTR_TASK, 0},
                             {EXCATTR_EXCID, EXCF_MCHECK | EXCF_DACCESS | EXCF_IACCESS | EXCF_PROGRAM},
                             {EXCATTR_FLAGS, EXCF_LOCAL | EXCF_LARGECONTEXT}, {EXCATTR_NAME, (ULONG) "CTW"},
                             {EXCATTR_PRI, 0}, {TAG_END, 0}};
    g_excHandler = SetExcHandler(tags);
    if (g_excHandler) atexit(removeHandler);
    if (getenv("CTW_LOG"))
        fprintf(stderr, "WarpOS: PPC exception record at %p%s, main at %p\n", (void*)g_wosException,
                g_excHandler ? "" : " (no handler)", (void*)__real_main);
    return __real_main(argc, argv);
}
