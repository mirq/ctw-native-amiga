# Tests on the real machine (68060 + Radeon HD 5450 or 9200)

What can only be checked on the Amiga: the screen and input host, AHI audio, the renderer, and the tick time
(steps 5 and 8). The emulator-free checks (`make test`, `tools/compare_trace.sh`) do not cover these.

## Prepare (on the PC)

```sh
cd amiga
make -j16 dist                                   # build/dist/: GTACTW, GTACTW-headless, hosttest, ahitone
python3 tools/prepare_amiga.py ../port/data /path/to/amiga-data    # converted data (16-bit textures, no DXT)
```

Copy `build/dist/` to the Amiga, e.g. as `DH1:ctw/`, and the converted data into `DH1:ctw/data/` (a drawer, not a
volume root). Put the `minigl68k.library` that matches the card into `DH1:ctw/Libs/` or `LIBS:` (the game
looks in `PROGDIR:Libs/` first), and build with the same tree's headers (`make dist MINIGL=...`):
- Radeon HD 5450 (`Evergreen.chip`, PCI 1002:68F9, the card in the A4000 since December 2026): `~/amiga/Evergreen_MiniGL`,
  `make -C classic_68k/dev/MiniGL_Library_Source_Code -f Makefile_dispatch_e68k.gcc LIBNAME=minigl68k.library`;
- Radeon 9200 (`Radeon9200.chip`): the R200 tree's `Makefile_dispatch_r68k.gcc`.
The wrong one opens nothing (`Host_Init: cannot open minigl68k.library`). `C:PrmScan` names the card's driver. Make
sure AHI and `68060.library` are installed.

Every program makes its own 1 MB stack at start (no `stack` command needed). Every program writes its messages to
the Shell. Fullscreen hides the Shell, so redirect to a file:
`prog >T:prog.log`, then read the file afterwards.

## 1. Screen and input: `hosttest`

```
cd DH1:ctw
hosttest >T:hosttest.log
```
Expected: a screen whose clear colour changes for 10 seconds (red follows time, green/blue follow the mouse). Keys,
typed text, wheel and clicks are written to the log. ESC quits, F1 toggles relative mouse. Try windowed as well:
`setenv CTW_WINDOW 1` (then `unsetenv CTW_WINDOW`). `setenv CTW_SCREEN 800x450` picks another mode.
Send: the log, and whether the colour cycled and the input lines look right.

## 2. Audio: `ahitone`

```
ahitone >T:ahitone.log
echo $RC
ahitone exit >T:ahitone-exit.log
echo $RC
ahitone >T:ahitone2.log
echo $RC
```
Expected for `ahitone`: a 440 Hz tone, left channel for one second and right for the next, then silence, twice
(the device is closed and reopened). The log ends with `PASSED`; each cycle line shows about 43 callbacks, corrupt 0,
after pause 0, after close 0, and some exceptions caught in the audio thread. Exit codes: 0 pass, 5 AHI could not be
opened, 6 stack too small (should not happen: the program makes its own 1 MB stack), 10 cannot read its own file,
20 failed (the `FAIL:` lines say why).
`ahitone exit` plays about a second and quits with the device still open: exit 0, no guru, no AHI error, and the
following `ahitone` run passes again.
Send: the three logs and exit codes, and what you heard (clicks or gaps too).

## 3. Tick time (step 5): `GTACTW-headless`

```
setenv CTW_BENCH 1
GTACTW-headless --data DH1:ctw/data --shot T:b0.bmp --frames 0 --walk 0 1 >T:b0.log
GTACTW-headless --data DH1:ctw/data --shot T:b1.bmp --frames 600 --walk 0 1 >T:b1.log
unsetenv CTW_BENCH
```
Each log ends with `bench: N s from Host_Init to Host_Shutdown`. The time per game tick is
`(b1 - b0) / 600`; the first run is the loading time. Send both numbers.

## 4. The game: `GTACTW`

```
GTACTW --data DH1:ctw/data >T:game.log
```
Expected: the game's loading and title screens, then the city. Quit with the close gadget, Ctrl-C, or the game's
menu. The log ends with `textures: L live, H most at once, F names refused (limit 2047)`. The top-right corner shows the
frame rate, `NN fps  MM.M ms` (smoothed, updated twice a second; F3 replaces it with the full debug panel).
Send: the log, a description or photo of the screen, and how smooth it feels. Then once more with
`setenv MINIGL_PERF 1`: minigl68k writes its counters to `T:mglperf.txt` when the game quits (timing fields need a
PERF_TIMING=1 build of the library). Send that file too; it sets the frame budget for the renderer's stage 2.

Problems: a crash or hang, and where it happened (the last lines of the log).
