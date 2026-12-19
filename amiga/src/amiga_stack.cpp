// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// A big stack on every AmigaOS version. newlib's startup runs main on the stack the Shell or Workbench gave the
// program (Shell default 4 KB) and has no stack-size knob; the "$STACK:" cookie in amiga_os.cpp is not honoured
// everywhere. Linked with -Wl,--wrap=main, __wrap_main moves the program onto kStackBytes of its own with
// exec's StackSwap when the current stack is smaller, runs the real main there and swaps back.
// StackSwap updates tc_SPLower / tc_SPUpper, so std::thread (__gthread_create gives a thread the creator's stack
// size) and the audio backend's 64 KB check see the new size too.
#include <exec/memory.h>
#include <exec/tasks.h>
#include <proto/exec.h>

namespace {
constexpr ULONG kStackBytes = 1024 * 1024;

// Everything the swapped section touches is static: after the first StackSwap the stack pointer is on the new
// stack, so no local of the caller's frame may be addressed through it.
struct StackSwapStruct s_swap;
int s_argc;
char** s_argv;
int s_result;
}

extern "C" int __real_main(int argc, char** argv);

// The call to main sits in its own function so that the code between the two StackSwap calls pushes nothing:
// GCC would otherwise pop main's arguments after the second swap, from the old stack (seen in the disassembly).
__attribute__((noinline)) static void callMain() {
    s_result = __real_main(s_argc, s_argv);
}

// noinline, no locals, no arguments: between the two StackSwap calls only statics are used and nothing is pushed or
// popped, and the second swap restores the stack pointer the first saved, so this frame is intact on return.
__attribute__((noinline)) static void runOnNewStack() {
    StackSwap(&s_swap);
    callMain();
    StackSwap(&s_swap);
}

extern "C" int __wrap_main(int argc, char** argv) {
    struct Task* me = FindTask(nullptr);
    const ULONG have = (ULONG)me->tc_SPUpper - (ULONG)me->tc_SPLower;
    if (have >= kStackBytes) return __real_main(argc, argv);
    APTR mem = AllocVec(kStackBytes, MEMF_ANY);
    if (!mem) return __real_main(argc, argv);   // run on what we have rather than not at all
    s_swap.stk_Lower = mem;
    s_swap.stk_Upper = (ULONG)mem + kStackBytes;
    s_swap.stk_Pointer = (APTR)s_swap.stk_Upper;
    s_argc = argc;
    s_argv = argv;
    runOnNewStack();
    FreeVec(mem);
    return s_result;
}
