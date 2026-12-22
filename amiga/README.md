# CTW-Native for the Amiga

The m68k AmigaOS build of CTW-Native: a 68060 with its FPU, AmigaOS 3.x, 256 MB of RAM, an R200 Radeon (9200)
drawn through `minigl68k` on `Radeon9200.chip`. It is a fork: the port is upstream's, unchanged where possible, and
everything that is only the Amiga's lives in this directory.

Not playable yet. See *Status*.

## Building

Needs the AmigaPorts toolchain **m68k-amigaos-gcc 16.2-rc28** (GCC 6.5 lacks the C++17 library the port uses), git,
Python 3, GNU make, and amitools' `vamos` for the tests.

```sh
# the toolchain, once: x86_64 Linux release, unpacked where the Makefile looks for it
mkdir -p ~/amiga/toolchains && cd ~/amiga/toolchains
curl -LO https://github.com/AmigaPorts/m68k-amigaos-gcc/releases/download/v16.2-rc28/m68k-amigaos-gcc-16.2-rc28-x86_64-linux.tar.xz
tar xf m68k-amigaos-gcc-16.2-rc28-x86_64-linux.tar.xz && mv m68k-amigaos-gcc-16.2 m68k-amigaos-gcc-16.2-rc28

cd amiga
./fetch-deps.sh          # SDL2 2.30.9 headers and brotli 1.1.0, the versions port/CMakeLists.txt pins
make -j8                 # build/libctw_engine.a, build/libctw_gameplay.a
make test                # m68k tests under vamos
make game hosttest ahitone   # the real programs (needs MINIGL=path to the minigl68k tree for its headers and client stub)
make dist                 # build/dist/ for the hardware tests (HARDWARE-TEST.md)
make link-check           # links the port with only the platform layer; build/undefined.txt lists what is missing
```

`TOOLCHAIN=...` points the Makefile at another install, `OPT=...` changes `-O2`, and `UIFONTS_EMBED=1` embeds the
Porter's Teletext interface font (off by default: it is licensed to Kryoto and not covered by the project's licence,
see `THIRD_PARTY.md`; without it the interface uses the game's own font).

### WarpOS (PowerPC card, Radeon 9200)

```sh
make -f Makefile.warpos -j8 all              # build-warpos/: GTACTW-WOS, GTACTW-headless, the tests' runner
make -f Makefile.warpos test QEMU=qemu-ppc-static    # the unit tests as WarpOS executables, on the PC
make HOST=1 headless && make -f Makefile.warpos trace QEMU=qemu-ppc-static   # game logic against the PC build
make -f Makefile.warpos dist                 # build-warpos/dist/ for the machine (WARPOS-TEST.md)
```

Needs ppc-amigaos-gcc 11.5 (`WOS_TOOLCHAIN_BIN`), the MOS2WOS SDK (`MOS2WOS_ROOT`), the PPC MiniGL tree
(`MINIGL=~/amiga/R200_MiniGL_PPC`) and, for the tests, user-mode QEMU: `tools/wosrun` loads the executable and stands in
for powerpc.library, exec, dos and ahi.device. Platform code is in `warpos/`, the plan in `features/warpos-port/`.
Not run on the Amiga yet.

## How the build differs from the PC one

- **`int32_t` is `int`.** On m68k-amigaos it is `long`; the port mixes it with `int` in `std::min`, `max` and
  `clamp`, which compiles only where the two are one type. The Makefile redefines `__INT32_TYPE__` and
  `__UINT32_TYPE__` for every file. Both are 32 bits with the same alignment, and nothing linked has `int32_t` in an
  exported C++ signature; `make link-check` resolves all of libstdc++ and newlib with it.
- **No `__int128`.** The game's divisions by a constant are the A64 `SMULH`; `MulHigh64` in `port/game/fixedmath.h`
  computes it from 32-bit partial products where `__int128` is missing. `tests/mulhigh64_test.cpp` checks it in
  upstream's `ctest` and here under `vamos`.
- **Not built:** `port/src/os/os_sdl.cpp` (the PC's SDL host; the Amiga layer replaces it) and the PC's tools and tests.

## Status

| Step | State |
| --- | --- |
| 1. Fork and build layer (`amiga/`) | done |
| 2. Compile fixes: everything in `port/src` and `port/game` compiles for the 68060 | done |
| 3. Host-side converter `tools/prepare_amiga.py`: 16-bit textures, no DXT/PVRTC, world textures capped | done |
| 4. Endian and alignment pass on the loaders: m68k traces identical to the PC in 5 scenarios | done |
| 5. Headless logic benchmark (`CTW_BENCH`, HARDWARE-TEST.md) | built, needs the real 68060 |
| 6. Amiga platform layer: MiniGL screen and input (`host_amiga.cpp`), AHI audio, newlib locks | done, untested on hardware |
| 7. Renderer: stage 1 GL bridge onto minigl68k (`gl_minigl_emul.cpp`); stage 2 culling + resident buffers | stage 1 done |
| 8. Tuning on the hardware | needs the real machine |

`make dist` collects the four programs for the machine; HARDWARE-TEST.md says what to run and what to send back.
Platform quirks: `docs/platform-specific.md`. Feature plans and review logs: `features/`.

## Following upstream

```sh
git fetch upstream
git merge upstream/main
cd amiga && make -j8 && make test
```

The Makefile globs `port/src/*/*.cpp` and `port/game/*.cpp`, as `port/CMakeLists.txt` lists every file there, so
new upstream sources are picked up without changes here.
