# Plan: the Amiga host - screen, input, timing (rest of step 6)

## Goal
`GTACTW` for the real machine: a MiniGL screen (P96/RTG, Radeon9200.chip), keyboard and mouse
input, frame timing, and the audio backend (feature ahi-audio), all behind port/src/os/os.h so the
game code stays unchanged.

## Design
- `amiga/src/host_amiga.cpp`:
  - Host_Init(title, w, h): MiniGLOpen() (minigl68k_open.c, PROGDIR:Libs first), mglChooseWindowMode
    (fullscreen default, window with an option), mglChoosePixelDepth(16), mglCreateContext(0,0,w,h)
    at 640x480 by default (`CTW_SCREEN=WxH` / tooltypes later); install the MiniGL GL table (feature
    minigl-renderer). OS_ScreenGetWidth/Height return the context size.
  - OS_ScreenSwapBuffers: mglSwitchDisplay. Host_SetVSync: mglEnableSync.
  - Host_PumpEvents: drain the IDCMP port of mglGetInputWindowHandle() (fallback
    mglGetWindowHandle): RAWKEY -> SDL scancode table (Amiga raw keycodes 0x00-0x67, up-codes |0x80),
    held state + press queue + text through MapRawKey (keymap.library) for typed text; MOUSEMOVE
    with DELTAMOVE while the game asks for relative mouse (Host_SetRelativeMouse), absolute
    otherwise; MOUSEBUTTONS (SELECT/MENU/MIDDLE), NM_WHEEL_UP/DOWN rawkeys (0x7A/0x7B) as wheel;
    CLOSEWINDOW -> quit. Pointer hidden in relative mode (mglSetPointer / clear pointer).
  - Fullscreen toggle: recreate the context (or no-op with a message on the first version).
- Raw key table unit-tested on the host (synthetic codes -> scancodes).
- Joystick/pad: lowlevel.library ReadJoyPort -> HostPad (CD32 pad buttons) in a second step.

## Acceptance
- The user runs `GTACTW` on the real machine: the menu shows, keys and mouse work, the game starts
  and the player walks and drives; quitting returns to Workbench with all resources freed.
- Headless and real hosts share host_input.cpp: the headless trace test still passes.

## Risks
- MiniGL owns the screen/window: input must come from its window's port (check the IDCMP flags
  MiniGL sets; ModifyIDCMP if needed).
- Keymaps: scancodes from raw keys are positional (as SDL scancodes are), text through the keymap.
- Untestable in vamos/FS-UAE without a Radeon: needs the user.

## Review log
### 2026-12-19, glm53-plan-reviewer (GLM-5.3) - applied
- major: windowed 16-bit on a 32-bit Workbench is a ~180 ms/frame P96 conversion trap: fullscreen 16-bit by
  default; windowed uses depth 32.
- minor: intermediate acceptance independent of the renderer: context opens, clear colour cycles, keys/mouse echo
  to the log, clean quit. Full acceptance jointly with minigl-renderer stage 1.
- minor: mglChooseNumberOfBuffers(3 fullscreen / 2 windowed). Default 640x480 is 4:3 while the game lays out for
  16:9: offer 640x360 / 800x450 (16:9) modes; the HUD layout follows OS_ScreenGetWidth/Height.
- minor: ModifyIDCMP replaces the flags: OR RAWKEY|MOUSEBUTTONS|MOUSEMOVE|DELTAMOVE into win->IDCMPFlags, set
  WFLG_REPORTMOUSE. Never skip GetMsg when draining. Frame limiter: no sub-20 ms Delay.
- minor: touch stays off (Host_TouchActive false); documented.
