// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// The C++ runtime without exceptions: the WarpOS executable has no unwind tables, so nothing can be caught. A throw
// (the C++ library's own checks: vector::at, bad_alloc ...) says what it was and ends the program.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <new>
#include <typeinfo>

[[noreturn]] static void fatal(const char* what, const char* detail, const void* from) {
    fprintf(stderr, "fatal: %s%s (called from %p, operator new at %p)\n", what, detail, from,
            (void*)(void* (*)(std::size_t)) & ::operator new);
    fflush(stderr);
    exit(20);   // (not abort: the atexit closes of the sound and the display have to run)
}

void* operator new(std::size_t n) {
    void* p = malloc(n ? n : 1);
    if (!p) {
        char b[48];
        snprintf(b, sizeof b, "%lu bytes", (unsigned long)n);
        fatal("out of memory: ", b, __builtin_return_address(0));
    }
    return p;
}
void* operator new[](std::size_t n) { return operator new(n); }
void* operator new(std::size_t n, const std::nothrow_t&) noexcept { return malloc(n ? n : 1); }
void* operator new[](std::size_t n, const std::nothrow_t&) noexcept { return malloc(n ? n : 1); }
void operator delete(void* p) noexcept { free(p); }
void operator delete[](void* p) noexcept { free(p); }
void operator delete(void* p, std::size_t) noexcept { free(p); }
void operator delete[](void* p, std::size_t) noexcept { free(p); }
void operator delete(void* p, const std::nothrow_t&) noexcept { free(p); }
void operator delete[](void* p, const std::nothrow_t&) noexcept { free(p); }

extern "C" {
// "Is this program threaded?": no. The C++ library then takes no locks (each one is a powerpc.library semaphore).
int __gthr_morphos_active_p() { return 0; }

void __cxa_pure_virtual() { fatal("pure virtual call", "", __builtin_return_address(0)); }

// ld --wrap=__cxa_throw: what was thrown, while it can still be said (the library throws only std::exception's kinds)
void __wrap___cxa_throw(void* obj, std::type_info* type, void (*)(void*)) {
    const char* name = type ? type->name() : "?";
    const bool std = strncmp(name, "St", 2) == 0 || strncmp(name, "NSt", 3) == 0;
    fprintf(stderr, "fatal: exception %s\n", name);
    fatal("what: ", std ? static_cast<std::exception*>(obj)->what() : "?", __builtin_return_address(0));
}

// The library's transaction-safe exception classes (cow-stdexcept.o) refer to GCC's transactional memory runtime, weakly.
// Nothing runs them, but the converter takes no undefined symbol.
#define NEVER(name) void name() { fatal(#name, "", __builtin_return_address(0)); }
NEVER(_ITM_addUserCommitAction)
NEVER(_ITM_memcpyRnWt)
NEVER(_ITM_memcpyRtWn)
NEVER(_ITM_RU1)
NEVER(_ITM_RU4)
NEVER(_ZGTtdlPv)
NEVER(_ZGTtnaj)
}
