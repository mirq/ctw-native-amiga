// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// getenv() that sees AmigaDOS variables. The toolchain's newlib getenv() only searches `environ`, which its startup
// leaves empty: `setenv CTW_WINDOW 1` (ENV:) or `set CTW_WINDOW 1` (the Shell's local variable) were invisible to the
// programs (measured on the A4000: ENV:CTWX=1, getenv("CTWX") == NULL). Linked with -Wl,--wrap=getenv, every
// getenv() call in the port lands here: newlib's own answer first, else dos.library GetVar (local, then global).
//
// Each name is looked up once and the answer kept, found or not: callers such as port/game/sound.cpp ask for the
// same debug switch per sound event, which must not become a DOS call (and a heap allocation) each time. So a
// variable changed while the program runs is not seen; the documented switches are all read at start. The cache is
// shared by all tasks of the program: a Shell-local variable is seen as the first asking process saw it.
#include <cstdlib>
#include <cstring>
#include <proto/dos.h>
#include <proto/exec.h>

extern "C" char* __real_getenv(const char* name);

namespace {

struct Entry {
    char name[32];
    char* value;      // nullptr: not set
};

const int kEntries = 32;
const int kValueMax = 256;
Entry g_cache[kEntries];
int g_used;
SignalSemaphore g_lock;   // the AHI audio thread may call getenv too
bool g_lockInit;

}  // namespace

extern "C" char* __wrap_getenv(const char* name) {
    if (char* v = __real_getenv(name)) return v;
    if (!name || !*name || strlen(name) >= sizeof g_cache[0].name) return nullptr;
    // GetVar needs dos.library (a static constructor may run before the startup opened it) and a Process caller
    // (it reads pr_LocalVars). Otherwise answer "unset" without caching, so a later call can still find it.
    if (!DOSBase || FindTask(nullptr)->tc_Node.ln_Type != NT_PROCESS) return nullptr;
    Forbid();
    if (!g_lockInit) { InitSemaphore(&g_lock); g_lockInit = true; }
    Permit();
    ObtainSemaphore(&g_lock);
    char* result = nullptr;
    int i = 0;
    for (; i < g_used; ++i)
        if (strcmp(g_cache[i].name, name) == 0) break;
    if (i < g_used) {
        result = g_cache[i].value;
    } else if (g_used < kEntries) {   // shortcut: past 32 distinct names the rest read as unset; the port asks for ~12
        char buf[kValueMax];
        LONG n = GetVar((CONST_STRPTR)name, (STRPTR)buf, sizeof buf, 0);   // local variable first, then ENV:
        if (n >= 0) {
            result = (char*)malloc((size_t)n + 1);
            if (result) { memcpy(result, buf, (size_t)n); result[n] = 0; }
        }
        strcpy(g_cache[g_used].name, name);
        g_cache[g_used].value = result;
        ++g_used;
    }
    ReleaseSemaphore(&g_lock);
    return result;
}
