# Implementation details: display and input host on minigl68k

- `amiga/src/host_amiga.cpp`: the real host (same symbols as host_headless.cpp). MiniGLOpen (PROGDIR:Libs first),
  mode from CTW_SCREEN / CTW_WINDOW, fullscreen 16-bit with 3 buffers or a 32-bit window with 2, GlMiniGL_Install,
  IDCMP input on MiniGL's window (flags OR'ed and restored, SetMouseQueue 32, REPORTMOUSE + RMBTRAP saved and
  restored), chip-RAM blank sprite for relative mouse, focus events in queue order, 1:1 mouse coordinates, Ctrl-C
  and close gadget quit. Host_Shutdown order: AudioAhi_CloseAll, pointer, IDCMP, texture stats, GlMiniGL_Shutdown,
  mglDeleteContext, MiniGLClose.
- `amiga/src/amiga_keys.{h,cpp}`: raw key -> SDL scancode table, wheel codes, MapRawKey text filter (no OS headers).
- Tests: `make test` amiga_keys (100 keys, text filter: accents, CSI sequences, backspace); `make hosttest` for the
  real machine (colour cycle + input echo, amiga/HARDWARE-TEST.md step 1).
- Quirks: docs/platform-specific.md, "Display and input host".
- Reviews: plan glm53-plan-reviewer; code Sol (pointer sprite, focus/coords majors), Claude Opus (wheel major). Fixed.
- Not verified: no run on the real machine yet; extended USB key codes unverified; fullscreen toggle needs a
  restart; no joystick.
