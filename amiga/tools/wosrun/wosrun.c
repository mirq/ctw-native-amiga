// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// wosrun: runs a WarpOS (PowerPC Amiga) executable on a PC, to test the PPC build without an Amiga. This is itself a
// freestanding PowerPC Linux program, run by user-mode QEMU:
//     qemu-ppc-static build-warpos/wosrun PROGRAM [arguments]
// It loads the hunk file, applies the relocation table in its last hunk as the 68k stub does (elf2warpos/stub.s has
// the format), and calls the PPC code as startupwos.o expects, with a stand-in powerpc.library: a jump table whose
// Run68K serves the exec.library and dos.library calls the C library and amiga/warpos make from Linux system calls.
// A call it does not know stops the run and names it; nothing is quietly faked.
// ahi.device: one channel looping one 16-bit stereo sample, its position told to an AHIET_CHANNELINFO hook every 5 ms
// (what the hook's code would store is stored here). WOSRUN_AHIOUT names a file that gets the samples as they are played.
//
// Not the real thing: caches are coherent, a "68k" call costs nothing, there is one task, and no library but these.
//
// Files: "PROGDIR:x" is x in the current directory, "NAME:x" is NAME/x there, a name without a colon is a host path.
// A name that does not exist is looked up again without regard to case, as AmigaDOS would. GetVar reads the host's
// environment.
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef int s32;
typedef unsigned long long u64;
typedef long long s64;

// ---------------------------------------------------------------- Linux
static long sys(long n, long a, long b, long c, long d, long e, long f) {
    register long r0 __asm("r0") = n;
    register long r3 __asm("r3") = a;
    register long r4 __asm("r4") = b;
    register long r5 __asm("r5") = c;
    register long r6 __asm("r6") = d;
    register long r7 __asm("r7") = e;
    register long r8 __asm("r8") = f;
    __asm volatile("sc\n\tbns+ 1f\n\tneg 3,3\n1:" : "+r"(r0), "+r"(r3), "+r"(r4), "+r"(r5), "+r"(r6), "+r"(r7), "+r"(r8)
                   : : "r9", "r10", "r11", "r12", "cr0", "ctr", "memory");
    return r3;
}
enum { NR_read = 3, NR_write = 4, NR_open = 5, NR_close = 6, NR_unlink = 10, NR_lseek = 19, NR_rename = 38, NR_mkdir = 39,
       NR_rmdir = 40, NR_mmap = 90, NR_munmap = 91, NR_ftruncate = 93, NR_stat64 = 195, NR_getdents64 = 202,
       NR_setitimer = 104, NR_exit_group = 234, NR_clock_gettime = 246 };
enum { ENOENT = 2, EEXIST = 17, ENOTDIR = 20 };
#define sys1(n, a) sys(n, (long)(a), 0, 0, 0, 0, 0)
#define sys2(n, a, b) sys(n, (long)(a), (long)(b), 0, 0, 0, 0)
#define sys3(n, a, b, c) sys(n, (long)(a), (long)(b), (long)(c), 0, 0, 0)

void* memset(void* p, int v, __SIZE_TYPE__ n) { u8* d = p; while (n--) *d++ = (u8)v; return p; }
void* memcpy(void* p, const void* s, __SIZE_TYPE__ n) { u8* d = p; const u8* q = s; while (n--) *d++ = *q++; return p; }
static u32 len(const char* s) { u32 n = 0; while (s[n]) ++n; return n; }
static int same(const char* a, const char* b) { while (*a && *a == *b) ++a, ++b; return *a == *b; }
static int fold(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
static int sameNoCase(const char* a, const char* b, u32 n) {
    while (n && *b && fold(*a) == fold(*b)) ++a, ++b, --n;
    return n == 0 && !*b;
}

static void say(const char* s) { sys3(NR_write, 2, s, len(s)); }
static void sayNum(s32 v) {
    char b[12];
    int i = 11;
    u32 u = v < 0 ? 0u - (u32)v : (u32)v;
    b[i] = 0;
    do b[--i] = (char)('0' + u % 10); while (u /= 10);
    if (v < 0) b[--i] = '-';
    say(b + i);
}
static void sayHex(u32 v) {
    char b[11] = "0x";
    int i;
    for (i = 0; i < 8; ++i) b[2 + i] = "0123456789abcdef"[(v >> (28 - 4 * i)) & 15];
    b[10] = 0;
    say(b);
}
static void quit(int rc) { sys1(NR_exit_group, rc); for (;;) ; }
static void die(const char* what, const char* arg) {
    say("wosrun: "); say(what);
    if (arg) say(arg);
    say("\n");
    quit(126);
}

// Where the program was, as offsets into its .text (addr2line -j .text -e PROGRAM.debug.elf takes them)
static u32 g_text, g_textBytes;
static void where(const char* what, u32 a) {
    say(what);
    if (a - g_text < g_textBytes) { say(".text+"); sayHex(a - g_text); } else sayHex(a);
}
static void calledFrom(u32 sp) {
    int i;
    say("  called from");
    for (i = 0; i < 24 && sp > 0x1000 && !(sp & 3); ++i) { sp = *(u32*)sp; if (sp <= 0x1000) break; where(" ", ((u32*)sp)[1]); }
    say("\n");
}
static void missing(const char* library, s32 lvo) {
    say("wosrun: "); say(library); say(" "); sayNum(lvo); say(" is not provided\n");
    calledFrom((u32)__builtin_frame_address(0));
    quit(125);
}

// ---------------------------------------------------------------- memory: one mapping each, size in front
static u32 g_mapped = 0;
static void* pages(u32 bytes, int exec) {
    long p = sys(NR_mmap, 0, (long)bytes, exec ? 7 : 3, 0x22, -1, 0);
    if ((u32)p > 0xfffff000u) die("out of memory", 0);
    g_mapped += bytes;
    return (void*)p;
}
static void* allocMem(u32 bytes) {
    // Not cleared memory reads as 0xAA, so a program that relies on zeroes shows it here
    u8* p = pages(bytes + 64, 0);
    *(u32*)p = bytes + 64;
    return p + 32;
}
static void* allocFor(u32 bytes, u32 flags) {
    u8* p;
    if (!bytes || bytes > 0x40000000u) return 0;
    p = allocMem(bytes);
    if (!(flags & 0x10000)) memset(p, 0xAA, bytes);   // MEMF_CLEAR
    return p;
}
static void freeMem(void* p) {
    u8* q = (u8*)p - 32;
    const u32 n = *(u32*)q;
    g_mapped -= n;
    sys2(NR_munmap, q, n);
}

// ---------------------------------------------------------------- names
struct Stat64 { u64 dev, ino; u32 mode, nlink, uid, gid; u64 rdev; u16 pad; s64 size; s32 blksize; s64 blocks;
                s32 atime, atimen, mtime, mtimen, ctime, ctimen; u32 un4, un5; };
struct Dirent64 { u64 ino; s64 off; u16 reclen; u8 type; char name[]; };
static char** g_env;
static const char* g_program;

static int statHost(const char* p, struct Stat64* st) { return (int)sys2(NR_stat64, p, st); }

// The existing entry of `dir` that matches name[0..n) without case; copied over `name`. 0 if there is none.
static int foldEntry(const char* dir, char* name, u32 n) {
    static char buf[32768] __attribute__((aligned(8)));
    int found = 0;
    const long fd = sys3(NR_open, dir, 0, 0);
    long got;
    if (fd < 0) return 0;
    while (!found && (got = sys3(NR_getdents64, fd, buf, sizeof buf)) > 0) {
        long at;
        for (at = 0; at < got && !found; at += ((struct Dirent64*)(buf + at))->reclen) {
            struct Dirent64* d = (struct Dirent64*)(buf + at);
            if (sameNoCase(name, d->name, n)) { memcpy(name, d->name, n); found = 1; }
        }
    }
    sys1(NR_close, fd);
    return found;
}

// AmigaDOS name -> host path. out holds 1024.
static void hostPath(const char* in, char* out) {
    u32 i = 0, o = 0, colon = 0;
    struct Stat64 st;
    while (in[colon] && in[colon] != ':') ++colon;
    if (in[colon] == ':') {
        if (!sameNoCase(in, "PROGDIR", colon)) {
            for (i = 0; i < colon; ++i) out[o++] = in[i];
            out[o++] = '/';
        }
        i = colon + 1;
    }
    while (in[i] && o < 1022) out[o++] = in[i++];
    if (!o) out[o++] = '.';
    out[o] = 0;
    while (o > 1 && out[o - 1] == '/') out[--o] = 0;
    if (statHost(out, &st) == 0) return;
    for (i = out[0] == '/' ? 1 : 0; i < o;) {   // component by component, in the case the disk has
        char dir[1024];
        u32 e = i, k;
        while (e < o && out[e] != '/') ++e;
        for (k = 0; k < i; ++k) dir[k] = out[k];
        if (!k) dir[k++] = '.';
        dir[k] = 0;
        if (e > i && !foldEntry(dir, out + i, e - i)) return;
        i = e + 1;
    }
}

// ---------------------------------------------------------------- dos.library
struct Handle { u32 kind; long fd; char path[1024]; u32 pos, got; char ents[4096] __attribute__((aligned(8))); };
static s32 g_ioErr = 0;
static struct Handle g_out = {1, 1}, g_in = {1, 0};
#define BP(h) ((u32)(h) >> 2)
#define HP(b) ((struct Handle*)((b) << 2))

static s32 fromLinux(long e) {   // -> IoErr
    switch (-e) {
        case ENOENT: return 205;       // ERROR_OBJECT_NOT_FOUND
        case EEXIST: return 203;       // ERROR_OBJECT_EXISTS
        case ENOTDIR: return 212;      // ERROR_OBJECT_WRONG_TYPE
        default: return 209;           // ERROR_ACTION_NOT_KNOWN
    }
}
static struct Handle* newHandle(u32 kind) {
    struct Handle* h = allocMem(sizeof *h);
    h->kind = kind;
    h->fd = -1;
    return h;
}
static u32 dosOpen(const char* name, s32 mode) {
    struct Handle* h;
    long fd;
    if (same(name, "*") || same(name, "CONSOLE:") || same(name, "console:")) return BP(&g_out);
    if (same(name, "NIL:")) name = "/dev/null";
    h = newHandle(1);
    hostPath(name, h->path);
    // MODE_OLDFILE 1005, MODE_NEWFILE 1006, MODE_READWRITE 1004
    fd = sys3(NR_open, h->path, mode == 1006 ? 01102 : mode == 1004 ? 0102 : 2, 0644);
    if (fd < 0 && mode == 1005) fd = sys3(NR_open, h->path, 0, 0);
    if (fd < 0) { g_ioErr = fromLinux(fd); freeMem(h); return 0; }
    h->fd = fd;
    return BP(h);
}
static void dosClose(struct Handle* h) {
    if (!h || h == &g_out || h == &g_in) return;
    if (h->fd >= 0) sys1(NR_close, h->fd);
    freeMem(h);
}
static u32 dosLock(const char* name) {
    struct Stat64 st;
    struct Handle* h = newHandle(2);
    const int e = (hostPath(name, h->path), statHost(h->path, &st));
    if (e) { g_ioErr = fromLinux(e); freeMem(h); return 0; }
    return BP(h);
}
static void put32(u8* p, u32 v) { p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }
static void dateStamp(u8* ds, s32 secs, s32 nsec) {   // since 1978, 1/50 s
    const u32 s = (u32)secs - 252460800u;
    put32(ds, s / 86400u);
    put32(ds + 4, s % 86400u / 60u);
    put32(ds + 8, s % 60u * 50u + (u32)nsec / 20000000u);
}
// struct FileInfoBlock with the 68k's 2-byte packing
static s32 fillFib(u8* fib, const char* path, const char* name) {
    struct Stat64 st;
    const int e = statHost(path, &st);
    u32 i;
    if (e) { g_ioErr = fromLinux(e); return 0; }
    memset(fib, 0, 260);
    put32(fib, (u32)st.ino);
    put32(fib + 4, (st.mode & 0170000) == 0040000 ? 2u : (u32)-3);
    for (i = 0; name[i] && i < 107; ++i) fib[8 + i] = (u8)name[i];
    memcpy(fib + 120, fib + 4, 4);
    put32(fib + 124, (u32)st.size);
    put32(fib + 128, (u32)((st.size + 511) / 512));
    dateStamp(fib + 132, st.mtime, st.mtimen);
    return -1;
}
static s32 exNext(struct Handle* h, u8* fib) {
    char full[1300];
    if (h->fd < 0) {
        h->fd = sys3(NR_open, h->path, 0200000, 0);
        if (h->fd < 0) { g_ioErr = fromLinux(h->fd); return 0; }
    }
    for (;;) {
        struct Dirent64* d;
        u32 n;
        if (h->pos >= h->got) {
            const long got = sys3(NR_getdents64, h->fd, h->ents, sizeof h->ents);
            if (got <= 0) { g_ioErr = 232; return 0; }   // ERROR_NO_MORE_ENTRIES
            h->got = (u32)got;
            h->pos = 0;
        }
        d = (struct Dirent64*)(h->ents + h->pos);
        h->pos += d->reclen;
        if (same(d->name, ".") || same(d->name, "..")) continue;
        n = len(h->path);
        memcpy(full, h->path, n);
        full[n++] = '/';
        memcpy(full + n, d->name, len(d->name) + 1);
        return fillFib(fib, full, d->name);
    }
}
static const char* env(const char* name) {
    char** e;
    const u32 n = len(name);
    for (e = g_env; *e; ++e) {
        u32 i = 0;
        while (i < n && (*e)[i] == name[i]) ++i;
        if (i == n && (*e)[n] == '=') return *e + n + 1;
    }
    return 0;
}
static s32 getVar(const char* name, char* buf, s32 size) {
    const char* v = env(name);
    s32 i = 0;
    if (!v) { g_ioErr = 205; return -1; }
    while (v[i] && i < size - 1) { buf[i] = v[i]; ++i; }
    buf[i] = 0;
    return i;
}
static s32 done(long r) {
    if (r >= 0) return -1;
    g_ioErr = fromLinux(r);
    return 0;
}

struct PPCArgs { u32 code; s32 offset; u32 flags, stack, stackSize, r[15]; double f[8]; };
static u8 g_sysBase[1024] __attribute__((aligned(16))), g_dosBase[256] __attribute__((aligned(16)));
static u8 g_otherBase[1024] __attribute__((aligned(16)));   // opens; any call stops the run
static u8 g_task[512] __attribute__((aligned(16)));

static u32 dosCall(s32 lvo, u32* r) {   // d1 = r[1], d2 = r[2], d3 = r[3]
    char path[1024], path2[1024];
    struct Handle* h = HP(r[1]);
    switch (lvo) {
        case -30: return dosOpen((char*)r[1], (s32)r[2]);
        case -36: dosClose(h); return (u32)-1;
        case -42: { const long n = sys3(NR_read, h->fd, r[2], r[3]); if (n < 0) { g_ioErr = fromLinux(n); return (u32)-1; } return (u32)n; }
        case -48: { const long n = sys3(NR_write, h->fd, r[2], r[3]); if (n < 0) { g_ioErr = fromLinux(n); return (u32)-1; } return (u32)n; }
        case -54: return BP(&g_in);
        case -60: return BP(&g_out);
        case -66: {   // the position before; an error past the end, where Linux would allow it
            const long was = sys3(NR_lseek, h->fd, 0, 1), end = sys3(NR_lseek, h->fd, 0, 2);
            const long to = (s32)r[2] + ((s32)r[3] < 0 ? 0 : (s32)r[3] ? end : was);
            if (was < 0 || to < 0 || to > end) { if (was >= 0) sys3(NR_lseek, h->fd, was, 0); g_ioErr = 219; return (u32)-1; }
            sys3(NR_lseek, h->fd, to, 0);
            return (u32)was;
        }
        case -72: { long e; hostPath((char*)r[1], path); e = sys1(NR_unlink, path); if (e < 0) e = sys1(NR_rmdir, path) == 0 ? 0 : e; return (u32)done(e); }
        case -78: hostPath((char*)r[1], path); hostPath((char*)r[2], path2); return (u32)done(sys2(NR_rename, path, path2));
        case -84: return dosLock((char*)r[1]);
        case -90: dosClose(h); return 0;
        case -96: return dosLock(h->path);
        case -102: {
            const char* name = h->path;
            const char* p;
            for (p = name; *p; ++p) if (*p == '/' && p[1]) name = p + 1;
            return (u32)fillFib((u8*)r[2], h->path, name);
        }
        case -108: return (u32)exNext(h, (u8*)r[2]);
        case -120: { long e; hostPath((char*)r[1], path); e = sys2(NR_mkdir, path, 0755); if (e < 0) { g_ioErr = fromLinux(e); return 0; } return dosLock((char*)r[1]); }
        case -126: return 0;                    // CurrentDir: the one directory there is
        case -132: return (u32)g_ioErr;
        case -186: return (u32)-1;              // SetProtection
        case -192: { s32 t[2]; sys2(NR_clock_gettime, 0, t); dateStamp((u8*)r[1], t[0], t[1]); return r[1]; }
        case -216: return 0;                    // IsInteractive
        case -228: return (u32)allocFor(512, 0x10000);   // AllocDosObject: zeroed, large enough for any of them
        case -234: if (r[2]) freeMem((void*)r[2]); return 0;
        case -378: {                            // OpenFromLock: the lock becomes the handle
            long fd = sys3(NR_open, h->path, 2, 0);
            if (fd < 0) fd = sys3(NR_open, h->path, 0, 0);
            if (fd < 0) { g_ioErr = fromLinux(fd); return 0; }
            h->kind = 1;
            h->fd = fd;
            return r[1];
        }
        case -390: {                            // ExamineFH
            const char* name = h->path;
            const char* p;
            for (p = name; *p; ++p) if (*p == '/' && p[1]) name = p + 1;
            return (u32)fillFib((u8*)r[2], h->path, name);
        }
        case -402: {                            // NameFromLock
            const u32 n = len(h->path) + 1;
            if (n > r[3]) { g_ioErr = 120; return 0; }
            memcpy((void*)r[2], h->path, n);
            return (u32)-1;
        }
        case -456: {                            // SetFileSize
            const long was = sys3(NR_lseek, h->fd, 0, 1), end = sys3(NR_lseek, h->fd, 0, 2);
            const long to = (s32)r[2] + ((s32)r[3] < 0 ? 0 : (s32)r[3] ? end : was);
            const long e = sys2(NR_ftruncate, h->fd, to);
            sys3(NR_lseek, h->fd, was < to ? was : to, 0);
            if (e < 0) { g_ioErr = fromLinux(e); return (u32)-1; }
            return (u32)to;
        }
        case -462: { const s32 was = g_ioErr; g_ioErr = (s32)r[1]; return (u32)was; }
        case -576: {                            // GetProgramName
            const char* n = g_program;
            const char* p;
            for (p = n; *p; ++p) if (*p == '/') n = p + 1;
            if (len(n) + 1 > r[2]) { g_ioErr = 120; return 0; }
            memcpy((void*)r[1], n, len(n) + 1);
            return (u32)-1;
        }
        case -906: return (u32)getVar((char*)r[1], (char*)r[2], (s32)r[3]);
        case -912: return (u32)-1;              // DeleteVar
        default: break;
    }
    missing("dos.library", lvo);
    return 0;
}
static u8 g_ahiBase[256] __attribute__((aligned(16)));
static void startTimer(void);
static u32 execCall(s32 lvo, u32* r) {   // a0 = r[8], a1 = r[9]
    switch (lvo) {
        case -132: case -138: return 0;         // Forbid, Permit
        case -198: return (u32)allocFor(r[0], r[1]);
        case -210: if (r[9]) freeMem((void*)r[9]); return 0;
        case -216: return 128u << 20;           // AvailMem
        case -294: return (u32)g_task;          // FindTask
        case -306: return 0;                    // SetSignal
        case -414: return 0;                    // CloseLibrary
        case -444:                              // OpenDevice: d0 = 0 is success, io_Device at 20
            if (!same((char*)r[8], "ahi.device")) return (u32)-1;
            *(u32*)(r[9] + 20) = (u32)g_ahiBase;
            startTimer();
            return 0;
        case -450: return 0;                    // CloseDevice
        case -654: return (u32)allocFor(r[0], 0x10000);   // CreateIORequest
        case -666: return (u32)allocFor(64, 0x10000);     // CreateMsgPort
        case -660: if (r[8]) freeMem((void*)r[8]); return 0;   // DeleteIORequest
        case -672: if (r[8]) freeMem((void*)r[8]); return 0;   // DeleteMsgPort
        case -552: case -408: return same((char*)r[9], "dos.library") ? (u32)g_dosBase
            : same((char*)r[9], "intuition.library") || same((char*)r[9], "graphics.library") ? (u32)g_otherBase : 0;
        case -636: return 0;                    // CacheClearU
        case -684: return (u32)allocFor(r[0], r[1]);
        case -690: if (r[9]) freeMem((void*)r[9]); return 0;
        default: break;
    }
    missing("exec.library", lvo);
    return 0;
}

// ---------------------------------------------------------------- ahi.device
static struct { u32 ring, frames, freq, pos, hook; int playing; long out; s32 t0[2]; } g_ahi;

void ahiTick(void) {   // SIGALRM
    s32 t[2];
    u32 now;
    if (!g_ahi.playing || !g_ahi.hook) return;
    sys2(NR_clock_gettime, 1, t);
    if (t[1] < g_ahi.t0[1]) { --t[0]; t[1] += 1000000000; }
    now = (u32)(t[0] - g_ahi.t0[0]) * g_ahi.freq + (u32)(t[1] - g_ahi.t0[1]) / 100000 * g_ahi.freq / 10000;
    while (g_ahi.pos != now) {
        const u32 at = g_ahi.pos % g_ahi.frames;
        u32 n = now - g_ahi.pos;
        if (n > g_ahi.frames - at) n = g_ahi.frames - at;
        if (g_ahi.out > 0) sys3(NR_write, g_ahi.out, g_ahi.ring + at * 4, n * 4);
        g_ahi.pos += n;
    }
    *(volatile u32*)(g_ahi.hook + 16) = now % g_ahi.frames;   // h_Data
}
static u32 tag(const u32* t, u32 want, u32 otherwise) {
    for (; t[0]; t += 2) if (t[0] == 0x80000000u + want) return t[1];
    return otherwise;
}
static u32 ahiCall(s32 lvo, u32* r) {   // d0 = r[0], d1 = r[1], a0 = r[8], a1 = r[9], a2 = r[10]
    static const u8 hookCode[] = {0x48,0xe7,0,0x20,0x24,0x48,0x20,0x29,0,0x0c,0x25,0x40,0,0x10,0x70,0,0x24,0x5f,0x4e,0x75};
    u32 i;
    switch (lvo) {
        case -42: return tag((u32*)r[9], 3, 0) == 1 && tag((u32*)r[9], 4, 0) == 1 ? (u32)g_ahiBase : 0;   // AllocAudio
        case -48: g_ahi.playing = 0; return 0;  // FreeAudio
        case -60:                               // ControlAudio: AHIC_Play
            g_ahi.playing = (int)tag((u32*)r[9], 80, 0);
            sys2(NR_clock_gettime, 1, g_ahi.t0);
            g_ahi.pos = 0;
            return 0;
        case -84: {                             // SetEffect: a2 the control, a0 the AHIEffChannelInfo (2-byte packed)
            const u32* e = (u32*)r[8];
            if (e[0] & 0x80000000u) { g_ahi.hook = 0; return 0; }
            if (e[0] != 5 || *(u16*)(e + 2) != 1) return 1;
            for (i = 0; i < sizeof hookCode; ++i)
                if (((u8*)((u32*)e[1])[2])[i] != hookCode[i]) die("the AHI hook is not the code this stands in for", 0);
            g_ahi.hook = e[1];
            return 0;
        }
        case -90: {                             // LoadSound: AHIST_DYNAMICSAMPLE, {type, address, length}
            const u32* i3 = (u32*)r[8];
            if (r[1] != 1 || i3[0] != 3) return 1;
            g_ahi.ring = i3[1];
            g_ahi.frames = i3[2];
            return 0;
        }
        case -96: g_ahi.ring = 0; return 0;     // UnloadSound
        case -138: g_ahi.freq = tag((u32*)r[9], 50, 0); return 0;   // Play
        default: break;
    }
    missing("ahi.device", lvo);
    return 0;
}
static void startTimer(void) {
    static const s32 every5ms[4] = {0, 5000, 0, 5000};
    const char* name = env("WOSRUN_AHIOUT");
    if (name && *name) g_ahi.out = sys3(NR_open, name, 01101, 0644);
    sys3(NR_setitimer, 0, every5ms, 0);
}

// ---------------------------------------------------------------- powerpc.library
static u32 ppcRun68K(void* base, struct PPCArgs* a) {
    (void)base;
    if (a->code == (u32)g_dosBase) a->r[0] = dosCall(a->offset, a->r);
    else if (a->code == (u32)g_sysBase) a->r[0] = execCall(a->offset, a->r);
    else if (a->code == (u32)g_ahiBase) a->r[0] = ahiCall(a->offset, a->r);
    else { say("wosrun: Run68K of code at "); sayHex(a->code); say(", offset "); sayNum(a->offset); say("\n"); quit(125); }
    return 0;
}
static void* ppcAllocVec(void* base, u32 size, u32 flags, u32 align) {
    (void)base;
    if (align > 32) die("AllocVecPPC: alignment over 32", 0);
    return allocFor(size, flags);
}
static void ppcFreeVec(void* base, void* p) { (void)base; if (p) freeMem(p); }
static void* ppcFindTask(void* base, const char* name) { (void)base; (void)name; return g_task; }
static u32 ppcSetExcHandler(void* base, void* tags) { (void)base; (void)tags; return 1; }
static u32 ppcOne(void* base) { (void)base; return 1; }
static u32 ppcZero(void* base) { (void)base; return 0; }

void unknownPPC(s32 lvo) { missing("powerpc.library", lvo); }

enum { kLast = 900 };
static u8 g_ppcArea[kLast + 64] __attribute__((aligned(16)));

static void* powerPCBase(void) {   // an entry's address is the longword at base + LVO + 2
    u8* base = g_ppcArea + kLast + 4;
    s32 i;
    base = (u8*)(((u32)base + 3) & ~3u);
#define PPC_ENTRY(lvo, f) put32(base + (lvo) + 2, (u32)(f))
    for (i = 6; i <= kLast; i += 6) {   // li r3,-i ; lis/ori r12 ; mtctr ; bctr
        u32* c = pages(4096, 1);
        const u32 f = (u32)unknownPPC;
        c[0] = 0x38600000u | ((u32)-i & 0xffffu);
        c[1] = 0x3d800000u | f >> 16;
        c[2] = 0x618c0000u | (f & 0xffffu);
        c[3] = 0x7d8903a6u;
        c[4] = 0x4e800420u;
        PPC_ENTRY(-i, c);
    }
    PPC_ENTRY(-300, ppcRun68K);
    PPC_ENTRY(-324, ppcAllocVec);
    PPC_ENTRY(-330, ppcFreeVec);
    PPC_ENTRY(-348, ppcFindTask);
    PPC_ENTRY(-354, ppcOne);     // InitSemaphorePPC: there is one task
    PPC_ENTRY(-360, ppcZero);    // FreeSemaphorePPC
    PPC_ENTRY(-378, ppcZero);    // ObtainSemaphorePPC
    PPC_ENTRY(-384, ppcOne);     // AttemptSemaphorePPC
    PPC_ENTRY(-390, ppcZero);    // ReleaseSemaphorePPC
    PPC_ENTRY(-510, ppcZero);    // SetCache
    PPC_ENTRY(-516, ppcSetExcHandler);
    PPC_ENTRY(-522, ppcZero);    // RemExcHandler
    put32(base + 34, (u32)g_sysBase);
    put32(base + 38, (u32)g_dosBase);
    return base;
}

// ---------------------------------------------------------------- the program file
static u32 rd(const u8* p) { return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }

static void relocate(u8** hunk, const u8* t) {
    for (;;) {
        const u32 patch = rd(t);
        u8* h;
        t += 4;
        if (!patch) return;
        h = hunk[patch];
        for (;;) {
            u32 n = rd(t), b;
            t += 4;
            if (!n) break;
            b = (u32)hunk[rd(t)];
            t += 4;
            while (n--) {
                const u32 e = rd(t), off = e & 0x0fffffffu;
                t += 4;
                if (!(e & 0x80000000u)) put32(h + e, rd(h + e) + b);                    // ADDR32
                else if (!(e & 0x40000000u)) die("packed relocation pair (Elf2Exe2 file)", 0);
                else if (e & 0x20000000u) {                                             // REL24
                    const u32 insn = rd(h + off);
                    const s32 disp = (s32)((insn & 0x03fffffcu) << 6) >> 6;
                    const s32 to = (s32)((u32)disp + b - (u32)(h + off));
                    if (to < -0x2000000 || to > 0x1fffffc) die("branch out of range", 0);
                    put32(h + off, (insn & 0xfc000003u) | ((u32)to & 0x03fffffcu));
                } else {
                    u32 v;
                    if (e & 0x10000000u) v = ((u32)h[off] << 8 | h[off + 1]) + b;       // ADDR16_LO
                    else { v = rd(t) + b; t += 4; v = (v + 0x8000u) >> 16; }            // ADDR16_HA
                    h[off] = (u8)(v >> 8);
                    h[off + 1] = (u8)v;
                }
            }
        }
    }
}

static void* load(const char* path) {
    struct Stat64 st;
    u8* f;
    u32 at = 0, n, first, last, i, got = 0, code = 0;
    u8** hunk;
    long fd;
    if (statHost(path, &st) || (fd = sys3(NR_open, path, 0, 0)) < 0) die("cannot open ", path);
    f = pages((u32)st.size + 8, 0);
    while (got < (u32)st.size) {
        const long r = sys3(NR_read, fd, f + got, (u32)st.size - got);
        if (r <= 0) die("cannot read ", path);
        got += (u32)r;
    }
    sys1(NR_close, fd);
#define U() (at += 4, rd(f + at - 4))
    if (U() != 0x3f3 || U() != 0) die("not a hunk executable: ", path);
    U(); first = U(); last = U();
    if (first || last < 3) die("not a WarpOS executable: ", path);
    hunk = pages((last + 1) * sizeof *hunk, 0);
    at += (last + 1) * 4;
    for (i = 0; i <= last;) {
        const u32 t = U() & 0x3fffffffu;
        if (t == 0x3f2) { ++i; continue; }                       // HUNK_END
        if (t != 0x3e9 && t != 0x3ea && t != 0x3eb) die("unexpected hunk type in ", path);
        n = U() * 4;
        // the hunk loader gives 8-byte alignment and no more: keep it so here
        hunk[i] = (u8*)pages(n + 32, 1) + 8;
        if (t != 0x3eb) { memcpy(hunk[i], f + at, n); at += n; }
        if (i == 2) code = n;
        if (at >= got && i < last) die("truncated: ", path);
    }
    relocate(hunk, hunk[last]);
    sys2(NR_munmap, f, (u32)st.size + 8);
    if (env("WOSRUN_VERBOSE")) { say("wosrun: _start at "); sayHex((u32)hunk[2]); say(", "); sayNum((s32)code); say(" bytes of code\n"); }
    g_text = (u32)hunk[2];
    g_textBytes = code;
    return hunk[2];
}

static u8 g_sigStack[16384] __attribute__((aligned(16)));
void onSignal(int sig, u32* info, u32* uc) {
    const u32* r = (u32*)uc[12];   // uc_regs: r0..r31, nip, msr, orig r3, ctr, lr
    u32 i;
    say("wosrun: signal "); sayNum(sig);
    say(", address "); sayHex(info[3]);
    where("\n  pc ", r[32]); where(", lr ", r[36]); where(", ctr ", r[35]);
    for (i = 0; i < 32; ++i) { say(i % 8 ? " " : "\n  r"); if (!(i % 8)) { sayNum((s32)i); say(": "); } sayHex(r[i]); }
    say("\n");
    calledFrom(r[1]);
    quit(128 + sig);
}
static void catchSignals(void) {
    struct { void* sp; int flags; u32 size; } st = {g_sigStack, 0, sizeof g_sigStack};
    struct { void* handler; u32 flags; void* restorer; u32 mask[2]; } sa = {(void*)onSignal, 0x08000004, 0, {0, 0}};   // ONSTACK, SIGINFO
    static const u8 sigs[] = {4, 5, 7, 8, 11};   // ILL, TRAP, BUS, FPE, SEGV
    u32 i;
    sys2(185, &st, 0);
    sa.flags |= 0x10000000;                      // RESTART
    sa.handler = (void*)ahiTick;
    sys(173, 14, (long)&sa, 0, 8, 0, 0);         // ALRM
    sa.handler = (void*)onSignal;
    for (i = 0; i < sizeof sigs; ++i) sys(173, sigs[i], (long)&sa, 0, 8, 0, 0);
}

// exit() comes back through startupwos.o's _exit, which restores the stack pointer and the return address only: the
// registers a function has to keep are kept here.
s32 callProgram(void* start, const char* line, void* ppcBase, void* wbMsg, u32 lineLen);
u32 g_kept[20];
__asm(".globl callProgram\ncallProgram:\n\tlis 11,g_kept@ha\n\taddi 11,11,g_kept@l\n\tstmw 13,0(11)\n\tmflr 0\n"
      "\tstw 0,76(11)\n\tstwu 1,-32(1)\n\tmtctr 3\n\tmr 3,4\n\tmr 4,5\n\tmr 5,6\n\tmr 6,7\n\tli 2,0\n\tli 8,0\n"
      "\tli 13,0\n\tli 31,0\n\tbctrl\n\taddi 1,1,32\n\tlis 11,g_kept@ha\n\taddi 11,11,g_kept@l\n\tlwz 0,76(11)\n"
      "\tmtlr 0\n\tlmw 13,0(11)\n\tblr\n");

void run(u32* sp) {
    const u32 argc = sp[0];
    char** argv = (char**)(sp + 1);
    static char line[8192];
    u32 i, o = 0;
    s32 rc;
    g_env = argv + argc + 1;
    if (argc < 2) die("usage: wosrun PROGRAM [arguments]", 0);
    for (i = 2; i < argc; ++i) {   // one command line, as the Shell gives it: quoted where it has to be
        const char* a = argv[i];
        u32 k, q = !*a;
        for (k = 0; a[k]; ++k) if (a[k] == ' ' || a[k] == '"') q = 1;
        if (o + 2 * k + 4 > sizeof line) die("command line too long", 0);
        if (i > 2) line[o++] = ' ';
        if (q) line[o++] = '"';
        for (; *a; ++a) line[o++] = *a;
        if (q) line[o++] = '"';
    }
    line[o++] = '\n';
    line[o] = 0;
    catchSignals();
    g_program = argv[1];
    g_task[8] = 13;   // NT_PROCESS
    rc = callProgram(load(argv[1]), line, powerPCBase(), 0, o);
    if (env("WOSRUN_VERBOSE")) { say("wosrun: "); sayNum((s32)(g_mapped >> 10)); say(" KB still allocated at the end\n"); }
    quit(rc);
}

// Linux enters with the arguments at r1; the program gets a 4-byte aligned stack, as WarpOS tasks have (sp mod 16 = 12)
__asm(".globl _start\n_start:\n\tmr 3,1\n\tclrrwi 1,1,4\n\taddi 1,1,-52\n\tli 0,0\n\tstw 0,0(1)\n\tbl run\n");
