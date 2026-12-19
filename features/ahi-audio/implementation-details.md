# Implementation details: AHI audio

- `amiga/src/audio_ahi.{h,cpp}`: the SDL audio subset port/src/audio/audio.cpp uses (SDL_OpenAudioDevice,
  Pause/Lock/Unlock/Close, SDL_WasInit) on ahi.device. The mixer callback runs in a `std::thread` (a DOS process
  from libgcc's __gthread_create, own _reent and C++ EH globals), priority 2, which owns its message port, IO
  requests and device. 3 buffers of ~46 ms chained with ahir_Link; every CMD_WRITE input rewritten before SendIO.
  Mixer lock: a recursive exec SignalSemaphore (Lock/Pause are callback barriers). Close: stop under the lock,
  signal, join; teardown aborts the newest request first. AHI missing -> open fails, the game runs silent.
- Exit paths: Host_Shutdown -> AudioAhi_CloseAll; atexit close; terminate and SIGABRT handlers close from the
  opener's task. A reason is printed when the device went quiet (AHI error, callback exception).
- Build: everything with -pthread (newlib-threads.o: real heap/stdio/FILE locks, per-thread _reent). Programs run
  main on a 1 MB stack (amiga_stack.cpp, StackSwap via ld --wrap=main) because the thread inherits the stack size;
  open refuses below 64 KB.
- Test: `make ahitone` (amiga/HARDWARE-TEST.md step 2): two open/play/close cycles, allocations, file reads and
  exceptions in both tasks, `ahitone exit` for the atexit close. Exit codes 0/5/6/10/20.
- Reviews: plan glm53-plan-reviewer; code GLM-5.3-Flash + Sol (round 1), Claude Opus x2 (-pthread redesign, then
  ahitone reporting / stack / handlers). All blockers and majors fixed.
- Not verified: nothing has run with AHI; underruns with 3 buffers during loading must be measured on the machine.
