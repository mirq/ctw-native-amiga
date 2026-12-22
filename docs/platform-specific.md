# Platform specifics: AmigaOS 68060 (+ Radeon 9200) port

Quirks of the target, the toolchain and the test tools that the Amiga port (amiga/) works around. Keep this list
current: every workaround in amiga/ points here or says the same thing next to the code.

**Card (2026-12-19):** the A4000's Prometheus slot now holds a Radeon HD 5450 (PCI 1002:68F9, Evergreen.chip 1.6),
not the Radeon 9200. Build with `MINIGL=~/amiga/Evergreen_MiniGL` and ship that tree's `minigl68k.library`
(`make -f Makefile_dispatch_e68k.gcc LIBNAME=minigl68k.library`, 29.1, dispatch ABI 5) in `PROGDIR:Libs/`. The R200
library loads but its init fails (`Radeon9200.chip` is not resident), so `OpenLibrary` returns NULL.

## Target and toolchain (m68k-amigaos-gcc 16.2-rc28, newlib)
- **Big-endian.** All game data and our own tables are little-endian: every loader converts with port/src/os/le.h
  (feature endian-loaders). Saves, radio.dat and BMP screenshots stay little-endian on disk, so PC and Amiga files
  are interchangeable.
- **2-byte alignment** of int/float/double/int64/pointers in structs: struct {int16; int32} is 6 bytes. Every struct
  read in bulk from a file keeps a static_assert(sizeof); the m68k build compiling is the layout check.
- **int32_t is long** on m68k-amigaos. The build forces it to int (amiga/Makefile, INT32) because the port mixes
  int32_t and int in std::min/max. Same size and ABI; GCC's own __INT32_MAX__ / INT32_C stay long-typed.
- **newlib locking needs -pthread.** The toolchain's newlib has real locks only with `-pthread`: gcc then links
  `newlib-threads.o`, which replaces the empty `__retarget_lock_*`, `__retarget_flockfile` / `__retarget_stdio_lock`
  and `_malloc_r` / `_free_r`, and gives each libgcc thread its own `_reent` (errno included). Without it every lock
  is a bare rts. amiga/ builds everything with `-pthread`. The audio callback runs in a `std::thread` (a DOS process
  from libgcc's `__gthread_create`), never a raw CreateNewProc: only gthreads get their own `_reent`, C++ exception
  globals and thread-locals. Lock order: mixer semaphore, then libc locks; nothing takes the mixer lock inside libc.
- **Stack:** newlib's startup runs main on whatever stack the Shell / Workbench gave (Shell default 4 KB) and has no
  knob. Every program links src/amiga_stack.cpp with `-Wl,--wrap=main`: below 1 MB it StackSwaps onto 1 MB of its
  own (AllocVec) and runs the real main there. StackSwap updates tc_SPLower/Upper, which `__gthread_create` copies
  for a new thread (at least 32 KB, no knob) and the audio open checks (refuses below 64 KB). The swapped section
  must not push anything (GCC popped main's arguments after the second swap: the call is in its own function). A
  direct exit() from inside main leaves the 1 MB block allocated (the port returns from main). The `$STACK:` cookie
  in amiga_os.cpp is kept for systems that honour it (then no swap happens). Under vamos give `-H disable -m 65536`
  (its default RAM cannot hold the stack).
- **getenv does not see AmigaDOS variables.** newlib's getenv() searches only `environ`, which the startup leaves
  empty: `setenv X 1` (ENV:) and `set X 1` were invisible (measured on the A4000, 2026-12-19). Every program links
  src/amiga_env.cpp with `-Wl,--wrap=getenv`: newlib first, else dos.library GetVar (local, then global), each name
  read once and cached (a variable changed while the program runs is not seen).
- **AHI links one level only.** A CMD_WRITE whose ahir_Link names a request that is itself still waiting is never
  started, and everything queued behind it stalls (CA0106 unit, 2 callbacks then silence). audio_ahi.cpp keeps 2
  requests in flight (classic double buffering).
- **`assign ENV:` with no target removes the assign** (AmigaDOS): use `assign ENV: exists` / `list RAM:Env` to look.
- **usleep is Delay(ceil(us / 20000))**: 20 ms granularity. Never rely on sub-tick sleeps.
- **CLOCK_MONOTONIC** reads timer.device (microsecond class); CLOCK_REALTIME has 20 ms resolution.
- **std::filesystem::relative / canonical** do not understand volume paths (PROGDIR:data, DH1:x): they treat them as
  relative to the current directory and fail. Data_List uses lexically_relative.
- **Volume roots**: the game appends "/file" to its data directory, so the data must be in a drawer
  (PROGDIR:data), not a bare volume root ("DH1:" + "/file" means the parent).
- **No threads API**: OS_Thread*/Mutex*/Semaphore* (os.h) are not implemented for AmigaOS; nothing outside
  os_sdl.cpp calls them today. `make link-check` reports the first upstream use.
- **No mods**: SDL_LoadObject fails (mods are PC DLLs).
- **68060 FPU**: GCC uses the single/double-rounding forms (fsadd/fdmul/fssqrt...), so float results match the PC's
  SSE arithmetic. The 68060 lacks the transcendental FPU instructions: libm computes sin/cos/atan2 in software
  (68060.library traps the rest). Per-task FPU context switching needs 68060.library (standard on the target).

## Test tools
- **vamos (amitools 0.8.1)**, used for `make test` and tools/compare_trace.sh:
  - leaks a lock slot per Lock/UnLock (LockKey.no_locks inverted; frees through a missing attribute): after ~1,024
    every Lock fails. amiga/tools/vamos.py patches it in memory; always run vamos through it.
  - executes FSSQRT / FDSQRT (68040/68060 square roots) as moves: sqrt(x) == x. `make VAMOS=1` builds a test
    variant (build-vamos/) that routes __builtin_sqrt/sqrtf to FSQRT.X (src/vamos_sqrt.h/.cpp). Release builds keep
    the hardware instructions.
  - a program's stdout must be a file (a pipe makes newlib's writes fail with "Illegal seek"); it prints the
    program's stderr on its stdout.
  - never run two vamos instances at once: they share the temp volume ~/.vamos/volumes/ram and the second fails
    with "path setup failed" (empty output).
  - `-H disable` allows the game's large allocations; `--` separates vamos' options from the program's.
  - Amiga paths of the host: map volumes with `-V name:/host/dir`; mkdir under PROGDIR: fails in vamos (it has no
    host path for PROGDIR:), which only affects the save directory at exit.
- **Frame sections** (port/src/os/prof.h, features/game-logic-perf): `PROF_LAP` / `PROF_SCOPE` marks in
  `Game::run`, `tick`, `render` and `updateWorldObjects`. Off unless a host sets `prof::g_on` (the PC never does:
  one bool test a mark). The Amiga host turns them on (`CTW_PROF=0`: off) and prints them in the 10 s report, largest
  first, as ms and calls per rendered frame; Host_Init prints one clock read's cost: 33.4 us on the A4000
  (`clock_gettime`, timer.device), so the ~60 marks a tick cost ~14 ms a frame at 7 ticks. `tick (all)` at 7 calls a frame
  means the logic runs at the catch-up cap: `Game::run` simulates at most 0.25 s a frame, 7 ticks of 1/30 s.
- **Loaded collision cells are never unloaded** (`Collision::cells_` only grows over a session). A per-tick loop over
  all their props grew with play time: the garage door scan took 21 ms a tick (150 ms a frame) in KEN_A01. It now
  visits only kind-1 placements, indexed per cell at load (`visitLoadedDoorProps`). Any new code that walks
  `cells_` per frame has the same problem.
- **The sampling profiler** (`CTW_SAMPLE=1`, amiga/src/amiga_sampler.cpp, features/render-perf): a priority-10 task
  reads the game task's saved PC every ~2 ms; its place in exec's saved frame is found at start-up by calibration.
  On the A4000's 68060 the frame starts with exec's flag (-1: FPU registers saved), FPCR, FPSR and **FPIAR** (the
  address of the last FPU instruction) at `tc_SPReg + 12`, and the PC is at +124. Until 2026-12-21 calibration took
  FPIAR for the PC, so every integer stretch (most of MiniGL) was charged to the FPU instruction before it, as piles
  on single instructions; it now takes the highest qualifying offset, and a frame with another flag is counted as
  unknown. `CTW_SAMPLE_FROM`/`_TO` (seconds) pick the window written to `T:ctw.samples`; post it to the PC with
  `wget --post-file` and read it with `amiga/tools/samples.py` and the link maps (`-Wl,-Map`: the hunk linker drops
  static functions' symbols). **Every timer.device clock read wakes the sampler early**, so samples pile up right
  after clock reads: profile with `CTW_PROF=0`, which also turns off the GL bridge's own timers. Double-precision
  FPU immediates are not trapped on this 68060 (timed).
- **World draws are culled in WorldRenderer on the Amiga** (`WorldRenderer_SetDrawCulling`, `CTW_DRAWCULL=0`
  off): the renderer issues every draw of every loaded block, and 14 of 15 lie outside the view; each still made
  ~7 state calls into MiniGL before the bridge dropped it. Each draw's box is kept from upload; the test is the
  bridge's (wholly outside one clip plane). The PC leaves it off.
- **glBegin blocks are merged in the GL bridge** (`CTW_MERGE=0` off; features/render-perf step 6): a batched block
  is held back at glEnd and joins the next one when nothing between them reaches MiniGL; the state the game
  switches around blocks (texturing, blending, depth mask, culling, alpha/depth test, unit 0's binding) is deferred
  until something needs it. Every generated thunk except the pure queries calls `MglBridge_Touch()` first; host code
  that calls MiniGL itself must call `GlMiniGL_Sync()` before (the display swap does). The fake driver of
  gl_bridge_test needs every MiniGL entry the bridge or a test reaches (it had no glTranslatef).
- **No emulator has the Radeon**: the renderer and the display host run only on the real machine. The workspace
  rule "FS-UAE run on 68000 and 68020 configs" cannot apply to this program (68060 + FPU + 256 MB + RTG only).

## Display and input host (amiga/src/host_amiga.cpp, amiga_keys.*)
- **Screen:** minigl68k (`MiniGLOpen`, `PROGDIR:Libs` first). Fullscreen 16-bit with 3 buffers by default;
  `CTW_WINDOW=1` gives a 32-bit window with 2 buffers (16-bit in a window costs ~180 ms a frame in P96's
  conversion). Size `CTW_SCREEN=WxH`, default 640x360 if a P96 mode of that size exists, else 640x480.
  `OS_ScreenGetWidth/Height` are the input window's inner size, not the requested size.
- **Input window:** MiniGL's own window (`mglGetInputWindowHandle`), opened with IDCMP_RAWKEY (fullscreen) or
  IDCMP_CLOSEWINDOW (window) only. `ModifyIDCMP` replaces the flags, so the host ORs in RAWKEY | MOUSEBUTTONS |
  MOUSEMOVE | DELTAMOVE | ACTIVEWINDOW | INACTIVEWINDOW and restores the original value at shutdown; a failing
  `ModifyIDCMP` fails `Host_Init`. `SetMouseQueue(32)`: the default queue of 5 loses DELTAMOVE deltas at a low frame
  rate. `WFLG_REPORTMOUSE` and `WFLG_RMBTRAP` are set under Forbid (the right button must reach the game in a window
  too) and restored at shutdown. Every message is replied to; the queue is drained before the window goes.
- **Hidden pointer:** MiniGL's `mglSetPointer` passes two static words, not a valid sprite (a 1-row sprite needs 6
  words in chip RAM). The host allocates 6 zeroed words in MEMF_CHIP and calls `SetPointer` / `ClearPointer`
  itself; `ClearPointer` runs before the window goes, then the sprite is freed.
- **Focus:** ACTIVEWINDOW / INACTIVEWINDOW are processed in queue order; deactivation releases all held keys and
  buttons and drops relative mode.
- **Mouse position:** 1:1 with the drawable, clamped, never scaled (MiniGL presents with an unscaled ClipBlit). A
  window is locked to its size with `WindowLimits`.
- **Keys:** positional table (raw code -> SDL scancode, up-code = code | 0x80), autorepeat ignored. Text from
  `MapRawKey` (Latin-1 -> UTF-8); CSI sequences (0x9B ...) and control codes are no text; backspace is '\b'.
- **Wheel:** NewMouse sends 0x7A / 0x7B as a press and a release (0xFA / 0xFB) per notch; only the press counts.
- **Unverified:** extended codes of USB/Poseidon keyboards (0x47 Insert, 0x48 PgUp, 0x49 PgDn, 0x4B F11, 0x6B-0x6F,
  0x70 Home, 0x71 End). 0x00-0x67 are the standard Amiga keyboard.
- **Fullscreen toggle needs a restart:** recreating the context loses every texture, so the toggle prints a note and
  changes nothing; `CTW_WINDOW=1` selects the window at start.
- **Not done:** joystick / CD32 pad (lowlevel.library); touch is off.
- **Build quirk:** `minigl_dispatch.h` declares `atexit` with C++ linkage, which conflicts with newlib;
  `host_amiga.cpp` includes it under `#define atexit mgl_unused_atexit`.

## minigl68k (backend_r200) behaviour the GL bridge handles
minigl68k.library is built from backend_r200/library. amiga/src/gl_minigl_emul.cpp hides these from the game; the
fake in amiga/tests/gl_bridge_fake.c enforces them in `make test`.
- **16-bit textures:** R5G6B5 for GL_UNSIGNED_SHORT_5_6_5, and ARGB4444 (A in the top nibble, r200_texture.c
  ConvertPixel) for MiniGL's 4444, where GL's GL_UNSIGNED_SHORT_4_4_4_4 is RGBA. The bridge rotates RGBA4444 into
  ARGB, converts 5551 to ARGB4444 and decodes DXT on the CPU (DXT1 RGB -> 565, DXT1 alpha/3/5 -> ARGB4444), following
  GL_UNPACK_ALIGNMENT, uploading packed and restoring the game's alignment.
- **Data files** (amiga/tools/prepare_amiga.py) hold GL-standard RGBA4444 (0x8033) / RGB565 (0x8363), little-endian;
  texload.cpp swaps them to host order, the bridge rotates 4444 to ARGB.
- **Vertex limits:** the backend takes 8192 vertices per Begin/End block and per glDrawArrays (4096 in the classic_68k
  copy) and drops or refuses more. The bridge keeps to 4096, splitting at primitive boundaries (strips repeat 2
  vertices, fans the first and last, line strips the last).
- **No stencil buffer:** glStencil* are no-ops, GL_STENCIL_TEST is shadowed (the HUD minimap is not clipped).
- **Colour mask:** MiniGL refuses a FALSE flag. All FALSE is emulated with GL_BLEND + glBlendFunc(GL_ZERO, GL_ONE), so
  depth is still written; the game's own blend state is shadowed and restored at the unmask. Partial masks are dropped.
- **Wrap mode:** GL_CLAMP_TO_EDGE (0x812F) is refused: mapped to GL_CLAMP. GL_TEXTURE_MAX_LEVEL is dropped.
- **GL_VIEWPORT** is not answered by glGetIntegerv (glGetFloatv answers it): the bridge answers from its shadow.
- **Current colour** is stored packed 8-bit: the bridge answers glGetFloatv(GL_CURRENT_COLOR) with the value set.
- **Textures:** at most 2047 live names; glGenTextures leaves outputs untouched when they run out (the bridge zeroes
  them and counts failures, printed at exit). Largest level 2048x2048. 2 texture units.
- **No glGetTexImage, shaders, framebuffer objects or VBOs:** emulated or failed as the null GL does (VBOs are
  fast-RAM copies behind client pointers).
- **Vertex bytes cost more than vertex arithmetic** (features/gpu-vertex-work, measured on the A4000 + HD 5450):
  every vertex MiniGL streams is copied into its VRAM ring over the Prometheus PCI bridge. A batched Begin/End
  vertex costs ~5 us there, and 10-35 us in total with the game's own per-vertex loop. So, on the Amiga host:
  - static model batches (props, vehicles) are buffer objects drawn with their node matrix
    (`port/src/gfx/modelgpu.cpp`, `CTW_RESIDENT=0` to turn off). They stay resident in VRAM under the Evergreen
    static hint.
  - water tiles wholly outside the view are not sent (`WorldRenderer_SetWaterCulling`).
  - lit glDrawArrays (one directional light, float normal array, a modelview that is a rotation times a scale) are
    lit in the vertex shader. The minigl68k of Evergreen_MiniGL `ctw-dynamic-colors` since 2026-12-20 offers it:
    `EG_HINT_OBJECT_LIGHT`, probed at start. Without it, or with `CTW_GPULIGHT=0`, the bridge lights on the CPU as
    before. The 10 s log shows the CPU lighting time and the lit draws left on the CPU, by reason.
  - inside a batched Begin/End block, glColor/glTexCoord/glNormal stay in the bridge; MiniGL gets the last values at
    glEnd.
  - every 10 s the log names the 8 glBegin call sites that cost most (`glBegin site w_Begin+N`). Resolve N with
    `m68k-amigaos-nm` relative to `GlMiniGL_SiteStats` (the binary has no local symbols; w_Begin's offset comes from
    `build/amiga/src/gl_minigl_emul.cpp.o`).
- **fetch resumes:** `PI0:ctw/fetch` runs `wget -c`; delete an old `DH1:ctw/GTACTW.new` first, or the new file is
  the old one's head plus the new one's tail. Check `DH1:ctw/crc32` against the PC.

## Texture data (amiga/tools/prepare_amiga.py)
- **16-bit contract:** the converted game.pak holds textures as 565 (0x8363, opaque) or 4444 (0x8033, alpha), plus
  8-bit luminance (0x1909 / 0x190A) and PNG (0xBEEF) where the size budget left them. Texels are GL-standard
  (GL_UNSIGNED_SHORT_5_6_5, GL_UNSIGNED_SHORT_4_4_4_4 = RGBA), little-endian like every game file; texload.cpp swaps
  them to host order and the bridge rotates 4444 to minigl68k's ARGB. 5551, DXT, PVRTC are removed; dxt.bin is an
  empty table and the loader falls through to game.pak.
- **Sizes:** never above 2048 (R200). World/model textures (UVs normalised) at most 512 (256 with --halve-world);
  every texture whose pixel size the game reads keeps its size (gGameDir entries 7, 9, 10, 12, 13, 22, 23, 26).
- **game.pak addressing:** u16 page offsets, 4 segments: at most 1 GiB, a resource under 65536 pages. A 0xFFFF entry
  makes the previous id unreadable (pak.cpp sizeBytes), so absent ids are written as zero-size resources.

## WarpOS (amiga/warpos, amiga/Makefile.warpos): ppc-amigaos-gcc 11.5 + MOS2WOS SDK
Found on the PC (qemu-ppc under tools/wosrun) unless a line says otherwise.
- **`-maix-struct-return`.** The SDK's libraries return small structs through a hidden pointer (seen in the code of
  libstdc++'s `_M_need_rehash` and newlib's `div`), whatever their `.gnu.attributes` say.
- **`-ffp-contract=off`.** gcc's default fuses `a*b+c`: another rounding than the PC's, so other traces.
- **The library calls are macros of statements** (`Lock`, `Open`, ...): a temporary in an argument, such as
  `Lock(path(p).c_str(), ...)`, is destroyed before the call. Short strings survive it by luck. Name the string first.
- **`size_t` is `unsigned int`** (`unsigned long` on the 68k and the PC): mangled names differ (`--wrap`, amiga_prof.cpp).
- **newlib holes:** `%lld` prints 32 bits; `getenv` never sees ENV:; `stat`, `opendir`, `pathconf`, `getcwd` missing or
  unusable: replaced in wos_os.cpp. `getcwd` fails on purpose, so `Data_List` takes its volume-name path as on the 68k.
- **No thread-locals** (`-DSTBI_NO_THREAD_LOCALS`), no locks, no sound thread: one task. The mixer is fed from the frame
  swap, `usleep` and `Pak::read`; what was played is cleared, so a long frame is silence instead of a repeat.
- **AmigaOS headers inside `#pragma pack(2)`** (warpos/wos_amiga.h), or every structure shared with the 68k is wrong.
- **An AmigaOS call costs 0.4 ms and more** (measured on the A4000 with OpenCMR2): the frame loop looks at the window
  port's list itself, asks ENV:CTW_QUIT once a second, and re-reads DateStamp once a second for the clock.
- **MiniGL's R200 stack** (OpenCMR2, on the A4000): two buffers, sync off, the display locked while drawing and across
  `mglSwitchDisplay`. `MiniGLBase` is a DLL handle: no `lib_IdString`.
