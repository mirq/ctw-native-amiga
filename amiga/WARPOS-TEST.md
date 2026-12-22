# First session with the WarpOS build (A4000, MPC7410, Radeon 9200)

Everything here needs the machine. On the PC the same executables already ran under `tools/wosrun`: the game logic is
line for line the PC build's, and the GL bridge, sound feed, allocator and file tests pass (`make -f Makefile.warpos
test trace`). wosrun has coherent caches and free 68k calls, and no MiniGL, display or input.

## Prepare

`make -f Makefile.warpos dist` fills `build-warpos/dist/`. Copy it into the game drawer (the 68k build's, e.g.
`DH1:ctw`; its converted `data/` is used as it is). `minigl.library` (12.0) goes to `LIBS:`, only if the one there is
older. **The Radeon 9200 has to be in the machine** with its driver (`Radeon9200.chip`): since 2026-12-19 the slot
holds the HD 5450, which this MiniGL does not drive.

`minigl_ppc.dll` here was converted on the PC by `elf2warpos.py`; it loads under wosrun but has not run on the Amiga.
If the OpenCMR2 drawer has `minigl_ppc.dll` and `minigl_ppc_host` that work, keep them at hand: a context that does not
open with ours and does with those is the converter's fault, not the game's.

Never Ctrl-C a PowerPC program. A failed MiniGL run can leave the card stuck until a cold power cycle.

## 1. Runtime: `wostest` (once per cold boot: `C:InitPPC` first; its rc 1 is normal)

`SetEnv CTW_WOSTEST yes`, `Stack 1048576`, `wostest a "b c" >T:wostest.log`. Expected: `28 checks, 0 failed`, and the
2.5 s wait is 2.5 s by a watch. This is the converter, the real powerpc.library, files, clock and memory.

## 2. Game logic: `CTW-headlessWOS`

`CTW-headlessWOS --data PROGDIR:data --shot RAM:x.bmp --frames 600 --walk 0 1 --trace >T:walk.log`, compare with the
PC's (`make -f Makefile.warpos trace` keeps it as `build-warpos/trace/walk.pc.raw`); `SetEnv CTW_BENCH 1` before it prints the tick
time.

## 3. The game: `Execute CTW-WOS`

In `ctw-wos.log`: `Host_Init` lines (mode, "GL lighting ... by MiniGL", the texture limits), then a frame report every
few seconds. Look for, in this order:

1. The loading screen, then the menu: colours right (red and blue not swapped), text readable, no tearing worth fixing.
2. In the city: textures, lit cars and people, shadows, the HUD, the minimap, the fps label.
3. Keyboard, mouse position (the bridge reads `Window->MouseX` from the PPC: a pointer that lags or sticks is a stale
   cache line), window close, Esc.
4. Sound: music without gaps while driving. `sound gaps` in the log counts them; `SetEnv CTW_AUDIOLEAD 300` if there
   are any. `CTW_NOAUDIO 1` rules sound out. No sound: `CTW_AHIMODE <mode id in hex>`.
5. Quit from the menu, start again, `SetEnv CTW_QUIT 1` from another Shell: the Workbench is back both times.

## 4. Speed

Same save, standing still for 30 s, then driving. Send the frame reports of each:

- as it is (MiniGL lights);
- `SetEnv CTW_CPULIGHT 1` (the bridge lights and sends fewer, larger draws).

The faster becomes the default.

## If it crashes

The log's first line has the run-time addresses of the exception record and of `main`. Read 160 bytes at the record
(`mem_read`): `0xe5c0` once it is set, then exception id, pc, srr1, dar, dsisr, lr, ctr, r0..r31. With
`M` = `main` in `ppc-amigaos-nm build-warpos/GTACTW-WOS.debug.elf`,
`addr2line -Cf -j .text -e build-warpos/GTACTW-WOS.debug.elf <pc - run-time main + M>`. Keep the `.debug.elf` of the
build that ran.
