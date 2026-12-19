# Plan: AHI audio backend (part of step 6)

> **Superseded design (code review 2):** the callback runs in a `std::thread` built with `-pthread`; the
> CreateNewProc child, amiga_locks.cpp and the --wrap stdio lock below were removed. See the review log at the end
> and implementation-details.md.

## Goal
Sound and music through AHI with the game's mixer (port/src/audio/audio.cpp) unchanged, by
implementing the SDL audio subset it uses: SDL_OpenAudioDevice (callback, S16 native, stereo,
44100 Hz, 2048 frames), Pause, Lock/Unlock, Close.

## Design
- `amiga/src/audio_ahi.cpp`: a child process (CreateNewProc, 64 KB stack, pri 2) opens ahi.device
  (its own port/IO requests), double-buffers CMD_WRITE with ahir_Link, calls the callback under an
  exec SignalSemaphore that Lock/Unlock share. Paused -> silence. Close: stop signal, AbortIO/WaitIO,
  CloseDevice, final signal inside Forbid.
- `amiga/src/amiga_locks.cpp`: newlib's malloc locks are no-ops in this toolchain (`__retarget_lock_*`
  are `rts`), and the callback allocates (MP3 refill). Override `__malloc_lock/__malloc_unlock` with
  a lazily initialised SignalSemaphore.
- Missing AHI -> open fails -> the game runs silent (already handled by audio.cpp).

## Acceptance
- Compiles warning-free; `amiga/tests/ahitone` plays 2 s of 440 Hz L/R on the user's machine with
  allocations in both tasks (lock test).
- In-game: music and effects; no heap corruption over a long session.
- Code review: amiga-code-reviewer + amiga-code-reviewer-sol (cross-task, OS resources).

## Risks
- MP3 decoding (minimp3, float) in the callback on a 75 MHz 68060: measure; if too slow, decode
  ahead in the main task or lower the radio quality (step 3 converter).
- Shared newlib state (_impure_ptr / errno, stdio FILE from the child).
- AHI unit 0 mode chosen by the user (Paula 14-bit mixing costs CPU).

## Review log
### 2026-12-19, glm53-plan-reviewer (GLM-5.3)
- blocker: nothing built it -> the Makefile gets the ahitone target and the real host links audio_ahi + amiga_locks.
- major: "no stdio in the child" is false (MP3 refill reads the music FILE in the child) -> stdio lock (below).
- major: lazy semaphore init could race -> eager init before the child exists, lazy under Forbid only while one
  task exists (startup).
- minors: Permit after the final Signal, SDL_SetError for open failures (done), close hang if the child crashed.
### Code reviews (amiga-code-reviewer GLM-5.3-Flash, amiga-code-reviewer-sol GPT-6.2 Sol)
- Sol blocker: AHI may clobber io_Length of a reused request -> set every CMD_WRITE input before each SendIO.
- Sol blocker: the game never calls Audio_Shutdown on exit -> the real host's Host_Shutdown closes the device.
- GLM major: an exception out of the callback kills the child with the lock held -> try/catch in the child.
- Sol major: parent signal bit freed after open and reused by close -> one bit reserved open..close.
- Sol major: newlib stdio/descriptor state shared with the child -> a recursive stdio lock via ld --wrap.
- minors: pause as a callback barrier, CheckIO before AbortIO, volatile fields, ahitone return codes, FPCR in child.
- Malloc/stdio (superseded, see below): the hand-made heap lock and the --wrap stdio lock were replaced.
### Code review 2 (amiga-code-reviewer on Claude Opus; Sol/GLM out of quota)
- major M1: the toolchain ships real newlib locks behind -pthread (newlib-threads.o: __retarget_lock_*, per-FILE
  locks, locked _malloc_r, per-thread _reent); a raw CreateNewProc child shares the main task's _reent and C++ EH
  globals; --wrap misses the exit flush and libc-internal calls -> everything built with -pthread, the child is a
  std::thread (DOS process via __gthread_create), amiga_locks.cpp / amiga_stdio_lock.cpp / --wrap deleted.
  Verified: newlib-threads.o's ___retarget_lock_acquire_recursive in GTACTW; make test and traces still identical.
- m3: atexit(AudioAhi_CloseAll) + terminate handler. m4: 3 AHI buffers (measure on hardware). Nits applied.
- Thread stack = creator's stack (no knob): $STACK cookie 1 MB in the executable; open refuses below 64 KB.
