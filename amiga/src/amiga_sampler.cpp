// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// A sampling profiler for the real machine (CTW_SAMPLE=1, off by default; features/render-perf). A task at
// priority 10 wakes every 2 ms on timer.device and, with interrupts off, reads where the game's task stands:
//  - preempted (ready): the PC exec saved on its stack, and the first return address into the game's own code
//    above it (so time inside minigl68k or the ROM is charged to the game function that called it);
//  - waiting (a GPU fence, the vertical blank): only that return address.
// Exec's saved frame differs with the CPU and FPU, so the PC's place in it is found at start-up: the game's task
// spins in a known function while the sampler looks for the highest stack offset whose values fall inside it and
// vary (the lowest is the FPU's FPIAR, which stays put through integer code). A frame saved in another layout (its
// first long, exec's flag, differs from the calibration's: the FPU's registers not saved) is kept as PC 1, unknown. The samples
// go to T:ctw.samples at shutdown; amiga/tools/samples.py turns them into a profile with nm.
#include "amiga_sampler.h"
#include <cstdio>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <exec/memory.h>
#include <exec/tasks.h>
#include <devices/timer.h>
#include <dos/dosextens.h>
#include <proto/dos.h>
#include <proto/exec.h>

namespace {
constexpr int kFrameBytes = 384;          // how much of the saved frame calibration looks at
constexpr ULONG kScanBytes = 2048;        // how far up the stack the caller in the game's code is looked for
constexpr ULONG kMaxSamples = 1UL << 19;  // 2 ms each: about 17 minutes (4 MB)
constexpr ULONG kCalibrationSamples = 300;
constexpr ULONG kSpinBytes = 256;         // the calibration spin's code lies within this many bytes

struct Sample { ULONG pc, caller; };
struct Shared {
    struct Task* main = nullptr;
    volatile bool stop = false, calibrating = true, exited = false;
    volatile long spinStop = 0;
    volatile ULONG codeLo = 0, codeHi = 0;   // the calibration spin's code, then the game's
    volatile long pcOffset = -1;             // bytes from tc_SPReg to the saved PC (-1: not known yet)
    ULONG layout = 0;                        // the first long of the frames calibration saw
    Sample* samples = nullptr;
    volatile ULONG count = 0, waits = 0, calibrated = 0;
    ULONG fromSec = 0, toSec = 0xFFFFFFFFUL;   // CTW_SAMPLE_FROM / _TO: the window kept, by the system clock
    UWORD inside[kFrameBytes / 2];           // calibration, per 2-byte offset: samples inside the spin
    ULONG first[kFrameBytes / 2];
    UBYTE varied[kFrameBytes / 2];           // ... and whether the value there changed between samples
};
Shared g;
struct Task* g_task;
UBYTE* g_stack;
ULONG g_mglProbe;

ULONG callerIn(ULONG sp, ULONG top, ULONG lo, ULONG hi) {   // the first long on the stack inside [lo, hi)
    for (ULONG a = sp; a + 4 <= top && a < sp + kScanBytes; a += 2) {
        const ULONG v = *(const ULONG*)a;
        if (v >= lo && v < hi && !(v & 1)) return v;
    }
    return 0;
}

void samplerTask() {
    struct MsgPort* port = CreateMsgPort();
    auto* tr = port ? (struct timerequest*)CreateIORequest(port, sizeof(struct timerequest)) : nullptr;
    if (!tr || OpenDevice((CONST_STRPTR)TIMERNAME, UNIT_MICROHZ, (struct IORequest*)tr, 0)) {
        if (tr) DeleteIORequest((struct IORequest*)tr);
        if (port) DeleteMsgPort(port);
        g.spinStop = 1;
        g.exited = true;
        return;
    }
    ULONG startSec = 0;   // (the loop runs below 500 a second: the window is timed by the clock, not counted)
    while (!g.stop) {
        tr->tr_node.io_Command = TR_GETSYSTIME;
        DoIO((struct IORequest*)tr);
        if (!startSec) startSec = tr->tr_time.tv_secs ? tr->tr_time.tv_secs : 1;
        const ULONG elapsed = tr->tr_time.tv_secs - startSec;
        tr->tr_node.io_Command = TR_ADDREQUEST;
        tr->tr_time.tv_secs = 0;
        tr->tr_time.tv_micro = 2000;
        DoIO((struct IORequest*)tr);
        UBYTE frame[kFrameBytes] = {};
        ULONG caller = 0;
        const long offset = g.pcOffset;
        Disable();
        const UBYTE state = g.main->tc_State;
        const ULONG sp = (ULONG)g.main->tc_SPReg, top = (ULONG)g.main->tc_SPUpper;
        Enable();
        // (the game's task cannot run while this one does: its stack stays as it is; never read past its top)
        const ULONG copy = sp < top ? std::min<ULONG>(kFrameBytes, top - sp) : 0;
        if (state == TS_READY) std::memcpy(frame, (const void*)sp, copy);
        if (offset >= 0) caller = callerIn(sp + (ULONG)offset + 4, top, g.codeLo, g.codeHi);   // (above the saved registers)
        if (g.calibrating) {
            if (state != TS_READY) continue;
            if (!g.calibrated) std::memcpy(&g.layout, frame, 4);   // (the spin's FPU state stays saved: one layout)
            for (int o = 0; o + 4 <= kFrameBytes; o += 2) {
                ULONG v;
                std::memcpy(&v, frame + o, 4);
                if (v < g.codeLo || v >= g.codeHi) continue;
                if (!g.inside[o / 2]++) g.first[o / 2] = v;
                else if (v != g.first[o / 2]) g.varied[o / 2] = 1;
            }
            if (++g.calibrated == kCalibrationSamples) { g.calibrating = false; g.spinStop = 1; }
            continue;
        }
        if (offset < 0 || g.count >= kMaxSamples || elapsed < g.fromSec || elapsed >= g.toSec) continue;
        Sample& s = g.samples[g.count];
        if (state == TS_READY) {
            ULONG layout;
            std::memcpy(&layout, frame, 4);
            if (layout == g.layout) std::memcpy(&s.pc, frame + offset, 4);
            else s.pc = 1;
        } else { s.pc = 0; ++g.waits; }   // waiting
        s.caller = caller;
        ++g.count;
    }
    CloseDevice((struct IORequest*)tr);
    DeleteIORequest((struct IORequest*)tr);
    DeleteMsgPort(port);
    g.exited = true;   // (exec removes the task when this returns; it outranks the game's task, so before it runs)
}

// The calibration spin: floating point and integer work, no calls, so its PC stays within its own code.
__attribute__((noinline)) double calibrationSpin(volatile long* stop) {
    double x = 1.0001;
    long n = 0;
    while (!*stop) {
        x = x * 1.0000001 + 0.5;
        if (x > 1e6) x = 1.0001;
        ++n;
    }
    return x + (double)n;
}
}

bool AmigaSampler_Start(const void* mglProbe) {
    g.main = FindTask(nullptr);
    auto* cli = (struct CommandLineInterface*)BADDR(((struct Process*)g.main)->pr_CLI);
    if (!cli || !cli->cli_Module) { printf("sampler: no CLI module (run it from a Shell)\n"); return false; }
    const ULONG seg = (ULONG)BADDR(cli->cli_Module);   // the first hunk: .text
    const ULONG codeLo = seg + 4, codeHi = seg - 4 + *(const ULONG*)(seg - 4);
    g.samples = (Sample*)AllocVec(kMaxSamples * sizeof(Sample), MEMF_ANY | MEMF_CLEAR);
    g_task = (struct Task*)AllocVec(sizeof(struct Task), MEMF_PUBLIC | MEMF_CLEAR);
    const ULONG stackBytes = 8192;
    g_stack = (UBYTE*)AllocVec(stackBytes, MEMF_ANY | MEMF_CLEAR);
    if (!g.samples || !g_task || !g_stack) {
        FreeVec(g.samples); FreeVec(g_task); FreeVec(g_stack);
        g.samples = nullptr; g_task = nullptr; g_stack = nullptr;
        return false;
    }
    g_mglProbe = (ULONG)mglProbe;
    if (const char* e = getenv("CTW_SAMPLE_FROM")) g.fromSec = (ULONG)atol(e);
    if (const char* e = getenv("CTW_SAMPLE_TO")) g.toSec = std::max(g.fromSec, (ULONG)atol(e));
    g.codeLo = (ULONG)&calibrationSpin;
    g.codeHi = g.codeLo + kSpinBytes;
    g_task->tc_Node.ln_Type = NT_TASK;
    g_task->tc_Node.ln_Pri = 10;
    g_task->tc_Node.ln_Name = (char*)"ctw sampler";
    g_task->tc_SPLower = g_stack;
    g_task->tc_SPUpper = g_stack + stackBytes;
    g_task->tc_SPReg = g_stack + stackBytes;
    struct List* mem = &g_task->tc_MemEntry;   // NewList (amiga.lib): RemTask walks it when the task ends
    mem->lh_Head = (struct Node*)&mem->lh_Tail;
    mem->lh_Tail = nullptr;
    mem->lh_TailPred = (struct Node*)&mem->lh_Head;
    AddTask(g_task, (APTR)&samplerTask, nullptr);
    atexit(AmigaSampler_Stop);       // an exit that skips Host_Shutdown must not leave the task running
    (void)calibrationSpin(&g.spinStop);   // until the sampler has seen kCalibrationSamples of it
    // The highest such offset: on the A4000's 68060 the frame starts with exec's flag (-1: the FPU's registers
    // saved), FPCR, FPSR and FPIAR (the address of the last FPU instruction, which also follows the spin), and ends
    // with the exception frame's PC (dumped 2026-12-21: +12 FPIAR, +124 the PC).
    long best = -1;
    for (int o = 0; o < kFrameBytes / 2; ++o)
        if (g.inside[o] * 10 >= g.calibrated * 9 && g.varied[o]) best = o * 2;
    printf("sampler: %lu calibration samples, the saved PC at tc_SPReg + %ld; game code %08lx-%08lx\n",
           (unsigned long)g.calibrated, best, (unsigned long)codeLo, (unsigned long)codeHi);
    g.codeLo = codeLo;
    g.codeHi = codeHi;
    if (best < 0) { g.stop = true; return false; }
    g.pcOffset = best;
    return true;
}

void AmigaSampler_Stop() {
    if (!g_task) return;
    g.stop = true;
    while (!g.exited) Delay(1);
    Delay(2);
    FreeVec(g_stack);
    FreeVec(g_task);
    g_task = nullptr;
    if (g.pcOffset < 0) { FreeVec(g.samples); g.samples = nullptr; return; }
    // only the CTW_SAMPLE_FROM .. _TO window (seconds since Host_Init) was kept
    const ULONG count = g.count, from = 0, to = count;
    if (FILE* f = fopen("T:ctw.samples", "wb")) {
        const ULONG header[9] = {0x43545753UL /* CTWS */, 2, (ULONG)g.pcOffset, g.codeLo, g.codeHi, g_mglProbe,
                                 g.fromSec * 500, to - from, g.waits};
        fwrite(header, sizeof header, 1, f);
        fwrite(g.samples + from, sizeof(Sample), to - from, f);
        fclose(f);
        printf("sampler: %lu samples (%lu waiting in all), %lu from %lu s in T:ctw.samples\n", (unsigned long)count,
               (unsigned long)g.waits, (unsigned long)(to - from), (unsigned long)g.fromSec);
    } else printf("sampler: cannot write T:ctw.samples\n");
    FreeVec(g.samples);
    g.samples = nullptr;
}
