# On-screen frame-rate meter

## Goal
A one-line counter in the top-right corner, `NN fps  MM.M ms`, on by default in the Amiga build, so frame time can
be read on the real machine while playing (the minigl-renderer plan's stage-2 acceptance asks for "frame time ... in
an on-screen counter"; the 30 fps target is checked with it). Off by default on the PC: the PC build's frames stay
identical.

## What exists
- `Game::render` already measures the display frame rate (`Game::fps`, exponentially smoothed, factor 0.05, from
  `OS_TimeAccurate`) for the F3 debug overlay (`port/game/debughud.cpp`, `Game::drawDebug`).
- `Hud_Text`, `Hud_TextWidth`, `Hud_LineHeight`, `Hud_Rect` draw text and a backing box inside `Hud_Begin/Hud_End`.

## Change
1. `port/game/game.h`: `bool showFps = CTW_SHOW_FPS;` next to `showDebug`; `CTW_SHOW_FPS` defaults to `false` when
   not defined (PC). New `void drawFps(int width, int height);`.
2. `port/game/fpslabel.h` (header only): `CTW_SHOW_FPS` default 0 and `FpsLabel(char*, size_t, float fps)`:
   `"%3.0f fps %5.1f ms"` (fixed widths), `"-- fps"` when fps <= 0. ms is 1000 / the smoothed mean, not the worst
   frame; after a stall the reading settles over ~60 frames.
3. `port/game/debughud.cpp`: `Game::drawFps` draws it top-right over a dark box, scale 0.8. The label is rebuilt
   twice a second into a kept `std::u16string` (`Game::fpsText_`) and drawn with `Hud_Text16`; the box width is
   measured once. `Hud_Text` / `Hud_TextWidth` would build a u16string on every call.
4. `port/game/game.cpp`: after `renderPause(W, H)`, directly before `Hud_End()`:
   `if (showFps && !showDebug) drawFps(W, H);` (on top of the pause menu; the F3 panel already shows fps).
5. `amiga/Makefile`: `DEFS += -DCTW_SHOW_FPS=1` for the Amiga builds only (not `HOST=1`), so every translation unit
   that includes game.h agrees.
6. `amiga/src/host_amiga.cpp` untouched (the meter is drawn by the game, before `OS_ScreenSwapBuffers`).

No per-frame heap allocation (see 3).

## Test
`tests/fps_label_test.cpp`: `FpsLabel` for 30, 14.6, 205, 0, a negative value and a truncating buffer. Registered in
ctest (`fps_label`, links nothing) and in the Amiga `make test` (vamos).

## Verification
PC build + ctest (unchanged frames: the flag is off). Amiga: `make -j16 dist`, `make test`, then on the A4000 the
game shows the counter; screenshot/photo in `features/hardware-acceptance/results.md`. Both 68000 and 68020 FS-UAE
configs cannot run the MiniGL path (no Radeon in any emulator); the headless build is unaffected (no HUD).

## Review log
### 2026-12-19, plan review by a Claude Sonnet subagent (the GLM/Sol reviewers were not reachable from this session) - applied
- major: draw it after `renderPause`, directly before `Hud_End`, to be over the pause menu (was ambiguous).
- major: `Hud_Text` converts to UTF-16 on every call (allocates whatever the length): kept u16string + `Hud_Text16`;
  the box width (Hud_TextWidth also converts) measured once.
- major: the test must not construct `Game`: `FpsLabel` is header-only, the test links nothing; also in the Amiga
  `make test`.
- minor: ms is a smoothed mean (said in fpslabel.h); fixed-width label so the box does not jump; `-DCTW_SHOW_FPS`
  through `DEFS` so all units agree.
