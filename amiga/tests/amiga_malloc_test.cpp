// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// The programs' allocator (src/amiga_malloc.c), linked with its ld --wraps as the programs are, under vamos:
// contents survive random malloc/realloc/calloc/free across every size class, the chunk walk stays consistent,
// freeing everything gives the chunks back, new/delete go through it, and newlib's own blocks pass through.
#include "amiga_malloc.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

extern "C" {
int am_host_check(void);
void *__real_malloc(size_t);
}

namespace {
int failures;
void check(bool ok, const char *what)
{
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

uint32_t rng = 12345;
uint32_t next() { rng = rng * 1103515245u + 12345u; return rng >> 8; }

struct Slot { unsigned char *p; size_t n; unsigned char seed; };
const int kSlots = 120;   // at most ~25 MB live: vamos runs with 64 MB
Slot slots[kSlots];

void fill(Slot &s) { for (size_t i = 0; i < s.n; ++i) s.p[i] = (unsigned char)(s.seed + i * 7); }
bool intact(const Slot &s, size_t n)
{
    for (size_t i = 0; i < n; ++i)
        if (s.p[i] != (unsigned char)(s.seed + i * 7)) return false;
    return true;
}

size_t randomSize()
{
    switch (next() % 4) {   // small classes, medium blocks, blocks of their own
    case 0: return next() % 257;
    case 1: return next() % 8193;
    case 2: return 8193 + next() % (500 * 1024);
    default: return 600 * 1024 + next() % (300 * 1024);
    }
}
}  // namespace

int main()
{
    AmigaMallocStats st;
    unsigned long held[2] = {0, 0}, peak[2] = {0, 0};
    for (int pass = 0; pass < 2; ++pass) {   // the same workload twice: the second reuses what the first freed
        rng = 12345;
        for (int round = 0; round < 3000; ++round) {
            Slot &s = slots[next() % kSlots];
            const uint32_t op = next() % 3;
            if (s.p && op == 0) {
                check(intact(s, s.n), "contents before free");
                std::free(s.p);
                s.p = nullptr;
            } else if (s.p && op == 1) {
                const size_t n = randomSize() + 1;   // realloc(p, 0) frees
                unsigned char *q = (unsigned char *)std::realloc(s.p, n);
                check(q != nullptr, "realloc");
                if (!q) continue;
                s.p = q;
                check(intact(s, n < s.n ? n : s.n), "realloc keeps the contents");
                s.n = n;
                fill(s);
            } else if (!s.p) {
                s.n = randomSize();
                s.seed = (unsigned char)next();
                s.p = (unsigned char *)(op == 2 ? std::calloc(1, s.n) : std::malloc(s.n));
                check(s.p != nullptr || s.n == 0, "malloc");
                if (op == 2 && s.p) {
                    bool zero = true;
                    for (size_t i = 0; i < s.n; ++i) zero = zero && s.p[i] == 0;
                    check(zero, "calloc zeroes");
                }
                if (s.p) {
                    // exec's AllocMem gives 8-byte alignment and so do the blocks; vamos's AllocMem only 4
                    check(((uintptr_t)s.p & 3) == 0, "4-byte aligned");
                    fill(s);
                }
            }
            if (round % 500 == 0) {
                check(am_host_check() == 0, "chunk walk");
                AmigaMalloc_TakeStats(&st);
                if (st.systemBytes > peak[pass]) peak[pass] = st.systemBytes;
            }
        }
        check(am_host_check() == 0, "chunk walk at the end");
        for (Slot &s : slots) {
            if (s.p) { check(intact(s, s.n), "contents at the end"); std::free(s.p); s.p = nullptr; }
        }
        check(am_host_check() == 0, "chunk walk after freeing everything");
        AmigaMalloc_TakeStats(&st);
        held[pass] = st.systemBytes;
        std::printf("pass %d: peak %lu bytes held from the system, %lu after freeing everything\n", pass, peak[pass],
                    held[pass]);
    }
    // small-class slabs stay with their class (by design), so what is held after a pass is what a second pass
    // reuses: it must not take more
    check(held[1] <= held[0], "a second pass takes nothing more from the system");
    check(peak[1] <= peak[0] + 2u * 1024u * 1024u, "a second pass peaks no higher (one chunk of slack)");

    // operator new and delete come through the wrap too
    AmigaMalloc_TakeStats(&st);
    int *volatile arr = new int[1000];   // volatile: -O2 may drop an unused new/delete pair
    arr[999] = 7;
    delete[] arr;
    AmigaMalloc_TakeStats(&st);
    std::printf("new[]/delete[]: %lu allocs, %lu frees\n", st.allocs, st.frees);
    check(st.allocs == 1 && st.frees == 1, "new[] and delete[] go through it");

    // newlib's own malloc forwards to _malloc_r, which is wrapped: its blocks are ours too (so the wrap must never
    // hand a pointer to __real_free: it would come back here)
    AmigaMalloc_TakeStats(&st);
#ifdef __WARPOS__   // (no wraps there: src/amiga_malloc.c is the C library's malloc)
    char *volatile own = (char *)std::malloc(100);   // volatile: -O2 drops an unused malloc/free pair
#else
    char *own = (char *)__real_malloc(100);
#endif
    char *dup = strdup("strdup goes through _malloc_r");
    AmigaMalloc_TakeStats(&st);
    check(st.allocs == 2, "newlib's malloc and strdup land here");
    check(dup && std::strcmp(dup, "strdup goes through _malloc_r") == 0, "strdup");
    std::free(own);
    std::free(dup);
    // a pointer that is not a block (no tag before it): free ignores it, realloc refuses it
    uint32_t stray[4] = {0, 0, 0, 0};
    void *volatile strayPtr = &stray[2];   // volatile: the misuse is the point, not a compiler warning
    std::free(strayPtr);
    check(std::realloc(strayPtr, 64) == nullptr, "realloc of a stray pointer");
    AmigaMalloc_TakeStats(&st);
    check(st.frees == 2 && stray[2] == 0, "the stray pointer was left alone");
    check(am_host_check() == 0, "chunk walk after the stray pointer");

    std::printf("amiga_malloc: %s (%d failed)\n", failures ? "FAILED" : "ok", failures);
    return failures ? 1 : 0;
}
