// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// The SDL audio calls the game's mixer uses (port/src/audio/audio.cpp), for AmigaOS on top of ahi.device:
// SDL_OpenAudioDevice, SDL_CloseAudioDevice, SDL_PauseAudioDevice, SDL_LockAudioDevice, SDL_UnlockAudioDevice.
//
// Build: compile and link with -pthread. That links newlib-threads.o, which gives libc real locks (malloc, stdio, files),
// a _reent per thread and, with libgcc's gthread layer, per-thread C++ exception globals and thread-locals. Without
// it the toolchain's libc locks are empty calls and the callback below would corrupt the heap and stdio.
//
// Design
//  * One device (id 1). Open starts a std::thread (a DOS process made by libgcc's __gthread_create, which is what
//    newlib-threads and the C++ runtime know about; a raw CreateNewProc would share the main task's _reent and EH state).
//    The thread owns ahi.device: it opens it, with its own message port and IO requests (a device is used through the
//    port of the task that opened it), then loops
//        fill buffer -> SendIO -> wait for the oldest request -> refill it -> SendIO ...
//    with kBufs AHIRequests in a ring chained through ahir_Link, so AHI starts the next buffer the moment the previous
//    ends.
//  * Thread stack: __gthread_create gives the thread the CREATING task's stack size (SPUpper - SPLower, 32 KB at least);
//    there is no knob. Open therefore refuses (SDL_SetError) when the opening task's stack is under 64 KB (the mixer and
//    minimp3 need it): start the game with `stack 65536` or more, or the icon's stack field.
//  * Every CMD_WRITE input (command, data, length, offset, type, frequency, volume, position, link) is rewritten right
//    before each SendIO: AHI may alter a request in place (it divides io_Length by the frame size), so a reaped
//    request is never resent as it was.
//  * The mixer lock is an exec SignalSemaphore, not a std::mutex: it must be recursive (the game's Audio_* functions
//    call each other under SDL_LockAudioDevice), it is held by the callback and by whichever task calls
//    SDL_LockAudioDevice, and SignalSemaphore needs no thread-pointer setup, so it works from any task. It is a plain
//    exec object, i.e. the thread's own libc locks (newlib-threads, benaphores) are separate from it.
//    The callback runs in the thread with it held. Do not call SDL_CloseAudioDevice while holding it.
//  * Pause: the thread keeps feeding AHI with silence and does not call the callback (the timing still comes from
//    AHI, so unpausing needs no re-sync and a paused thread does not spin). `paused` is written and tested only with
//    the semaphore held, so SDL_PauseAudioDevice is a barrier: once it returns, no callback is running or will run.
//  * An exception leaving the callback (std::bad_alloc ...) is caught in the thread: the semaphore is released, the
//    device goes silent for good and the normal teardown stays reachable (Close still works).
//  * Close: `stop` is set under the mixer lock, the thread is woken with an exec signal, and joined. The thread
//    AbortIO/WaitIOs the outstanding requests (the queued ones first, the playing one last), closes the device and frees
//    its resources before it returns. Close refuses, with a message, if the caller holds the mixer lock.
//  * The first successful open registers atexit(close) and a std::terminate handler that closes the device and then
//    calls the previous handler / abort(): a device left open by a program that just exits would leave AHI with
//    requests whose buffers are gone.
//  * Function-local statics with destructors that are first constructed AFTER the device was opened are destroyed
//    before the atexit close runs (atexit/__cxa_atexit run in reverse order of registration): the callback must not
//    touch such objects, or the device must be closed first (Host_Shutdown calls AudioAhi_CloseAll).
//  * Known limit: abort(), _exit() or a crash in the AUDIO thread itself cannot close the device (no task can join or
//    AbortIO for it); AHI is left with requests whose buffers are freed. SIGABRT and std::terminate raised in the
//    opener's task do close it (see below); the audio thread's callback must not throw out of the mixer or abort.
//  * FPCR: a new process may not inherit it, so the thread sets it to the opener's value before any float code.
//  * errno is per thread (newlib-threads); the stack-size and locking facts above are why -pthread is required.
//  * If AHI is missing or the unit cannot be opened, SDL_OpenAudioDevice returns 0 and the game runs silent.
//
// Latency: the game asks for 44100 Hz, 2048-frame buffers. One buffer is 2048 / 44100 = 46.4 ms. kBufs = 2 are in
// flight (double buffering, the most AHI's ahir_Link chains): a sound started by the game is heard 46 to 93 ms later
// and the thread has one buffer (46 ms) of slack to run the mixer. More slack would need bigger buffers, not more
// of them (underruns are audible as clicks). On a 68060 at 75 MHz the mixer should need well under 46 ms per 2048 frames. AHI mixes 44100 Hz
// natively on most Amiga sound cards; on Paula it resamples (CPU cost, set the unit in Prefs/AHI).
#include <SDL.h>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <csignal>
#include <cstdio>
#include <time.h>
#include <exception>
#include <thread>
#include <exec/types.h>
#include <exec/memory.h>
#include <exec/semaphores.h>
#include <exec/io.h>
#include <exec/ports.h>
#include <devices/ahi.h>
#include <proto/exec.h>

#include "audio_ahi.h"

namespace {

const ULONG kMinStack = 64 * 1024;
const int kChildPri = 2;   // just above the game's main task (0)
// Two, not more: AHI starts a linked request only if the request it links to is playing. A third request linked to
// one that is itself still waiting is never started and everything queued behind it stalls (measured on the CA0106
// unit: 2 callbacks, then silence; with 2 requests 43 callbacks in 2 s). See features/hardware-acceptance/problem.md.
const int kBufs = 2;       // ring of AHI requests (see Latency above)

struct Dev {
    volatile double callbackSeconds = 0;   // the mixer's time (AudioAhi_TakeCallbackSeconds)
    bool open;                       // the device exists (thread running)
    bool semInit;
    bool hooks;                      // atexit / terminate handler registered
    std::thread* thread;
    SignalSemaphore lock;
    // set by the opener before the thread starts
    struct Task* parent;
    ULONG parentSig;                 // start-up handshake only
    SDL_AudioCallback callback;
    void* userdata;
    ULONG freq;
    ULONG bytes;                     // bytes per buffer
    ULONG fpcr;                      // the opener's FPCR
    // shared with the thread
    struct Task* volatile child;     // set while it can be signalled
    volatile LONG status;            // 0 starting, 1 running, -1 failed to start
    const char* volatile error;
    volatile LONG stopSig;           // thread's stop signal number
    volatile bool stop;
    volatile bool paused;            // read and written with `lock` held
    bool closing;                    // Close in progress (opener's task only)
    // why the device went quiet, written by the thread, printed by Close
    volatile LONG ioError;           // AHI io_Error of a failed request, 0 if none
    volatile bool dead;              // AHI reported an error: the thread stopped feeding it
    volatile bool silent;            // the callback threw: the thread feeds silence
    char what[96];                   // what() of that exception if it was a std::exception
};

Dev g;
const char kNoDev[] = "ahi.device could not be opened (is AHI installed?)";

// The calling task is inside SDL_LockAudioDevice.
bool holdsLock() { return g.lock.ss_NestCount > 0 && g.lock.ss_Owner == FindTask(nullptr); }

// Close from a handler that may run with the mixer lock held by this task: release it first (Close refuses otherwise).
// Never from the audio thread itself (it cannot join itself) and only on the opener's task (the thread is its child).
void closeFromHandler() {
    if (!g.open || g.closing || FindTask(nullptr) == g.child || FindTask(nullptr) != g.parent) return;
    while (holdsLock()) ReleaseSemaphore(&g.lock);
    AudioAhi_CloseAll();
}

std::terminate_handler g_prevTerminate;

void onTerminate() {
    closeFromHandler();
    if (g_prevTerminate && g_prevTerminate != onTerminate) g_prevTerminate();
    std::abort();
}

void onAbort(int) { closeFromHandler(); }   // returning lets abort() carry on and exit

// The audio thread. Everything it allocates it frees; reports through g.status.
void run() {
#ifdef __HAVE_68881__
    asm volatile("fmove.l %0,%%fpcr" : : "d"(g.fpcr));
#endif
    struct Task* me = FindTask(nullptr);
    SetTaskPri(me, kChildPri);
    MsgPort* port = nullptr;
    AHIRequest* req[kBufs] = {};
    UBYTE* buf[kBufs] = {};
    bool devOpen = false;
    bool sent[kBufs] = {};
    LONG stopSig = AllocSignal(-1);
    const char* err = nullptr;

    if (stopSig < 0) err = "no free signal";
    else {
        g.stopSig = stopSig;
        port = CreateMsgPort();
        if (!port) err = "no message port";
        else {
            req[0] = (AHIRequest*)CreateIORequest(port, sizeof(AHIRequest));
            if (!req[0]) err = "no IO request";
        }
    }
    if (!err) {
        req[0]->ahir_Version = 4;
        if (OpenDevice((CONST_STRPTR)AHINAME, AHI_DEFAULT_UNIT, (struct IORequest*)req[0], 0) != 0) err = kNoDev;
        else devOpen = true;
    }
    if (!err) {
        for (int i = 1; i < kBufs && !err; ++i) {
            req[i] = (AHIRequest*)AllocVec(sizeof(AHIRequest), MEMF_PUBLIC | MEMF_CLEAR);
            if (!req[i]) err = "no memory";
            else CopyMem(req[0], req[i], sizeof(AHIRequest));   // same device, unit and reply port
        }
        for (int i = 0; i < kBufs && !err; ++i) {
            buf[i] = (UBYTE*)AllocVec(g.bytes, MEMF_PUBLIC | MEMF_CLEAR);
            if (!buf[i]) err = "no memory for buffers";
        }
    }

    if (err) {
        g.error = err;
        g.status = -1;
        Signal(g.parent, 1UL << g.parentSig);
    } else {
        g.child = me;
        g.status = 1;
        Signal(g.parent, 1UL << g.parentSig);

        const ULONG portMask = 1UL << port->mp_SigBit;
        const ULONG stopMask = 1UL << stopSig;
        bool dead = false;      // the device reported an error: stop feeding it, wait for Close
        bool silent = false;    // the callback threw: feed silence from now on
        g.ioError = 0; g.dead = false; g.silent = false; g.what[0] = 0;

        // Fill buffer i and queue it behind the newest request still in flight. All inputs of the request are set here,
        // every time.
        auto feed = [&](int i) {
            bool played = false;
            ObtainSemaphore(&g.lock);
            if (!silent && !g.paused && !g.stop && g.callback) {
                try {
                    timespec t0{}, t1{};
                    clock_gettime(CLOCK_MONOTONIC, &t0);
                    g.callback(g.userdata, buf[i], (int)g.bytes);
                    clock_gettime(CLOCK_MONOTONIC, &t1);
                    g.callbackSeconds += (double)(t1.tv_sec - t0.tv_sec) + (double)(t1.tv_nsec - t0.tv_nsec) * 1e-9;
                    played = true;
                } catch (const std::exception& e) {
                    silent = true;
                    strncpy(g.what, e.what(), sizeof g.what - 1);
                    g.what[sizeof g.what - 1] = 0;
                    g.silent = true;
                } catch (...) {
                    silent = true;
                    strcpy(g.what, "(not a std::exception)");
                    g.silent = true;
                }
            }
            ReleaseSemaphore(&g.lock);
            if (!played) memset(buf[i], 0, g.bytes);
            const int prev = (i + kBufs - 1) % kBufs;
            AHIRequest* r = req[i];
            r->ahir_Std.io_Command = CMD_WRITE;
            r->ahir_Std.io_Flags = 0;
            r->ahir_Std.io_Error = 0;
            r->ahir_Std.io_Data = buf[i];
            r->ahir_Std.io_Length = g.bytes;
            r->ahir_Std.io_Offset = 0;
            r->ahir_Type = AHIST_S16S;
            r->ahir_Frequency = g.freq;
            r->ahir_Volume = 0x10000;     // unity
            r->ahir_Position = 0x8000;    // centre
            r->ahir_Link = sent[prev] ? req[prev] : nullptr;
            SendIO((struct IORequest*)r);
            sent[i] = true;
        };

        int cur = 0;            // the oldest request in flight (the one playing)
        for (int i = 0; i < kBufs; ++i) feed(i);
        while (!g.stop) {
            ULONG got = Wait(dead ? stopMask : (portMask | stopMask));
            if (got & stopMask) break;
            while (!dead && !g.stop && sent[cur] && CheckIO((struct IORequest*)req[cur])) {
                WaitIO((struct IORequest*)req[cur]);
                sent[cur] = false;
                if (req[cur]->ahir_Std.io_Error != 0) {
                    dead = true;
                    g.ioError = (LONG)(BYTE)req[cur]->ahir_Std.io_Error;
                    g.dead = true;
                    break;
                }
                feed(cur);
                cur = (cur + 1) % kBufs;
            }
        }

        // From here nobody may signal this task.
        Forbid();
        g.child = nullptr;
        Permit();

        // Every outstanding submission is aborted (if not already done) and reaped: the newest queued buffer first, the
        // playing one last.
        for (int k = kBufs - 1; k >= 0; --k) {
            const int i = (cur + k) % kBufs;
            if (sent[i]) {
                if (!CheckIO((struct IORequest*)req[i])) AbortIO((struct IORequest*)req[i]);
                WaitIO((struct IORequest*)req[i]);
                sent[i] = false;
            }
        }
    }

    for (int i = 0; i < kBufs; ++i) if (buf[i]) FreeVec(buf[i]);
    for (int i = 1; i < kBufs; ++i) if (req[i]) FreeVec(req[i]);
    if (devOpen) CloseDevice((struct IORequest*)req[0]);
    if (req[0]) DeleteIORequest((struct IORequest*)req[0]);
    if (port) DeleteMsgPort(port);
    if (stopSig >= 0) FreeSignal(stopSig);
}

void failOpen(const char* why) {
    SDL_SetError("audio: %s", why);   // Audio_Init prints SDL_GetError()
}

}  // namespace

// Closes the device if it is open (safe to call any time, from the opener's task). Also the atexit handler.
void AudioAhi_CloseAll() { SDL_CloseAudioDevice(1); }

double AudioAhi_TakeCallbackSeconds() {   // seconds spent in the game's mixer since the last call (10 s report)
    const double s = g.callbackSeconds;
    g.callbackSeconds = 0;
    return s;
}

SDL_AudioDeviceID SDL_OpenAudioDevice(const char*, int iscapture, const SDL_AudioSpec* want, SDL_AudioSpec* have, int) {
    if (g.open) { failOpen("device already open"); return 0; }
    if (const char* off = std::getenv("CTW_NOAUDIO")) {   // a silent run (measuring what the mixer costs)
        if (off[0] && off[0] != '0') { failOpen("CTW_NOAUDIO is set"); return 0; }
    }
    if (iscapture || !want || !want->callback || want->channels != 2 || want->format != AUDIO_S16SYS ||
        want->freq <= 0 || want->samples <= 0) {
        failOpen("only 16-bit stereo playback with a callback is supported");
        return 0;
    }
    struct Task* me = FindTask(nullptr);
    if ((ULONG)me->tc_SPUpper - (ULONG)me->tc_SPLower < kMinStack) {
        failOpen("stack under 64 KB (the audio thread gets the opener's stack size): run 'stack 65536' or more");
        return 0;
    }
    if (!g.semInit) { InitSemaphore(&g.lock); g.semInit = true; }

    g.callback = want->callback;
    g.userdata = want->userdata;
    g.freq = (ULONG)want->freq;
    g.bytes = (ULONG)want->samples * 2 /*channels*/ * 2 /*bytes*/;
    g.status = 0;
    g.error = nullptr;
    g.stop = false;
    g.paused = true;                     // SDL opens paused; the game unpauses
    g.child = nullptr;
    g.parent = me;
#ifdef __HAVE_68881__
    unsigned fpcr;
    asm volatile("fmove.l %%fpcr,%0" : "=d"(fpcr));
    g.fpcr = fpcr;
#else
    g.fpcr = 0;
#endif
    LONG sig = AllocSignal(-1);          // start-up handshake: the thread signals exactly once, in every path
    if (sig < 0) { failOpen("no free signal"); return 0; }
    g.parentSig = (ULONG)sig;
    SetSignal(0, 1UL << sig);

    try {
        g.thread = new std::thread(run);
    } catch (...) {
        g.thread = nullptr;
    }
    if (!g.thread) {
        FreeSignal(sig);
        failOpen("cannot start the audio thread");
        return 0;
    }
    Wait(1UL << sig);
    FreeSignal(sig);
    if (g.status < 0) {
        g.thread->join();
        delete g.thread;
        g.thread = nullptr;
        failOpen(g.error ? g.error : "failed");
        return 0;
    }
    if (have) { *have = *want; have->size = g.bytes; have->silence = 0; }
    g.open = true;
    if (!g.hooks) {
        g.hooks = true;
        std::atexit(AudioAhi_CloseAll);
        g_prevTerminate = std::set_terminate(onTerminate);
        std::signal(SIGABRT, onAbort);
    }
    return 1;
}

void SDL_CloseAudioDevice(SDL_AudioDeviceID dev) {
    if (dev != 1 || !g.open) return;
    if (holdsLock()) {
        SDL_SetError("audio: SDL_CloseAudioDevice called while holding the audio lock (would deadlock); ignored");
        return;
    }
    g.closing = true;
    ObtainSemaphore(&g.lock);
    g.stop = true;                      // no callback starts after this
    ReleaseSemaphore(&g.lock);
    Forbid();
    struct Task* c = g.child;
    if (c) Signal(c, 1UL << g.stopSig);
    Permit();
    g.thread->join();
    delete g.thread;
    g.thread = nullptr;
    if (g.dead) fprintf(stderr, "audio: AHI reported error %ld; the device was silent from then on\n", (long)g.ioError);
    if (g.silent) fprintf(stderr, "audio: the mixer callback threw (%s); the device was silent from then on\n", g.what);
    g.open = false;
    g.closing = false;
    g.callback = nullptr;
}

void SDL_PauseAudioDevice(SDL_AudioDeviceID dev, int pause) {
    if (dev != 1 || !g.open) return;
    ObtainSemaphore(&g.lock);           // waits for a callback in progress: a barrier
    g.paused = pause != 0;
    ReleaseSemaphore(&g.lock);
}

void SDL_LockAudioDevice(SDL_AudioDeviceID dev) {
    if (dev == 1 && g.open) ObtainSemaphore(&g.lock);
}

void SDL_UnlockAudioDevice(SDL_AudioDeviceID dev) {
    if (dev == 1 && g.open) ReleaseSemaphore(&g.lock);
}
