# Amiga port: instructions

This directory is the Amiga build of the fork. The repository root's `AGENTS.md` and `CONTRIBUTING.md` still hold for
everything in `port/`; its porting protocol is for porting routines of the original game, which this work is not.
Read `README.md` here for the build and the status.

## Target

- 68060 at 75 MHz with its FPU, AmigaOS 3.x, 256 MB of fast RAM.
- Radeon 9200 (RV280) through `Radeon9200.chip` and the `minigl68k` library (owner's trees:
  `github.com/mirq/r200-p96-driver`, `~/MiniGL_WOS_V19_mglQ3`). Transform and lighting run on the card: keep
  static geometry resident in its memory and draw it indexed. No Voodoo target.
- First goal 15 fps, then optimise.
- Toolchain: AmigaPorts m68k-amigaos-gcc 16.2-rc28 (`~/amiga/toolchains/m68k-amigaos-gcc-16.2-rc28`), newlib,
  `-m68060 -mhard-float`, exceptions and RTTI on (the port uses both).

## Rules

- Amiga-only code goes in `amiga/`. A change under `port/` must be portable, keep the PC build's behaviour
  bit for bit, be as small as possible (upstream is merged often), and come with a test that upstream's `ctest`
  runs. Keep the arithmetic exactly as the root `AGENTS.md` says.
- Big-endian: every multi-byte value read from game data, saves or tables goes through an explicit little-endian
  read. Never `memcpy` file bytes into a struct or an integer, never cast a byte pointer to a wider type.
- Alignment: m68k-amigaos aligns `int`, `float`, `double` and pointers to 2 bytes, so a struct can be smaller than on
  the PC. Do not assume the PC's layout of any struct; read fields one by one.
- 32-bit: `size_t`, `long` and pointers are 32 bits. Use `uint64_t` for anything that can exceed 4 GB.
- Memory: no per-frame heap churn on hot paths; textures and vertex data live on the card, not twice in fast RAM.
- Verify: `make -j8` with no new warnings, `make test` under `vamos`, and for changes under `port/` also the PC build
  and `ctest` (`cmake -S . -B <dir> -G Ninja -DCMAKE_BUILD_TYPE=Release` then `ctest --test-dir <dir>`).
- Game data is never committed: not the APK, not anything converted from it.
- Commits and pushes only when the owner asks.
- Rebooting the real Amiga (`amiga_reboot`, or the smart-socket power cycle when it does not answer) is always allowed; no need to ask first.
