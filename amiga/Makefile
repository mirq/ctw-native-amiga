# CTW-Native for AmigaOS 3.x on a 68060 with its FPU, cross-compiled with AmigaPorts m68k-amigaos-gcc 16.2.
# See amiga/README.md. Run from amiga/: `./fetch-deps.sh` once, then `make`.
#
#   make             the engine and game libraries (build/libctw_engine.a, build/libctw_gameplay.a)
#   make test        the m68k builds of the tests in TESTS, run under vamos
#   make link-check  links GTACTW against them and lists what is still undefined (build/undefined.txt)

TOOLCHAIN ?= $(HOME)/amiga/toolchains/m68k-amigaos-gcc-16.2-rc28
PYTHON    ?= python3
# vamos with amitools 0.8.1's lock-slot leak fixed (tools/vamos.py says why)
VAMOS     ?= $(PYTHON) tools/vamos.py

PORT  := ../port
DEPS  := deps

ifeq ($(HOST),1)
# HOST=1: the same programs built for this PC with its own compiler (build-host/), the reference for the trace
# comparison (tools/compare_trace.sh).
CXX   := g++
CC    := gcc
AR    := ar
BUILD ?= build-host
CPU   :=
INT32 :=
else
PREFIX := $(TOOLCHAIN)/bin/m68k-amigaos-
CXX    := $(PREFIX)g++
CC     := $(PREFIX)gcc
AR     := $(PREFIX)ar
BUILD  ?= build
CPU := -m68060 -mhard-float
# int32_t and uint32_t are long on m68k-amigaos and int on the port's hosts. The port mixes them with int in
# std::min / max / clamp, which deduce one type, so it only compiles where they are int. Same size, alignment and
# argument passing; only C++ overloads and name mangling see the difference, and the libraries linked here
# (newlib, libstdc++) have no int32_t in an exported C++ signature (their `long`s are ptrdiff_t / streamsize).
INT32 := -U__INT32_TYPE__ -D__INT32_TYPE__=int -U__UINT32_TYPE__ '-D__UINT32_TYPE__=unsigned int'
endif
# VAMOS=1 (build-vamos/): the m68k build for running under vamos, whose 68k core executes the 68040/060 FPU square
# roots as moves (src/vamos_sqrt.cpp says how this build avoids them). Only for the trace comparison and tests.
VAMOS_FIX :=
ifeq ($(VAMOS),1)
ifneq ($(HOST),1)
BUILD     := build-vamos
CPU       += -fno-builtin-sqrt -fno-builtin-sqrtf -include $(CURDIR)/src/vamos_sqrt.h
VAMOS_FIX := src/vamos_sqrt.cpp
endif
endif
OPT   ?= -O2
DEFS  := -DNDEBUG
ifneq ($(HOST),1)
DEFS  += -DCTW_SHOW_FPS=1   # the on-screen frame-rate meter (port/game/fpslabel.h), off in the PC builds
endif
INCS  := -I$(PORT)/src -I$(PORT)/game -I$(PORT)/third_party/stb -I$(PORT)/third_party/minimp3 \
         -I$(PORT)/third_party/glad/include -I$(DEPS)/SDL2/include -I$(DEPS)/brotli/c/include
WARN  := -Wall -Wno-unused-function

CXXFLAGS := -std=gnu++17 $(CPU) -pthread $(OPT) $(INT32) $(DEFS) $(INCS) $(WARN) -MMD -MP
CFLAGS   := -std=gnu11 $(CPU) -pthread $(OPT) $(INT32) $(DEFS) $(INCS) -MMD -MP
LDFLAGS  := $(CPU) -pthread

# The same files as port/CMakeLists.txt's ctw_engine and ctw_gameplay (it lists every .cpp in src/ and game/),
# without the SDL host (os_sdl.cpp), which the Amiga layer will replace, and main.cpp, which is the program.
ENGINE_SRC := $(filter-out $(PORT)/src/os/os_sdl.cpp,$(sort $(wildcard $(PORT)/src/*/*.cpp)))
GAME_SRC   := $(filter-out $(PORT)/game/main.cpp,$(sort $(wildcard $(PORT)/game/*.cpp)))
C_SRC      := $(PORT)/third_party/glad/src/gl.c \
              $(sort $(wildcard $(DEPS)/brotli/c/common/*.c $(DEPS)/brotli/c/dec/*.c))
UIFONTS    := $(BUILD)/generated/uifonts.cpp
# UIFONTS_EMBED=1 embeds porter/public/fonts (see tools/gen_uifonts.py for why it is off by default).
UIFONTS_ARGS := $(if $(filter 1,$(UIFONTS_EMBED)),--embed,)

obj = $(patsubst $(PORT)/%,$(BUILD)/port/%.o,$(patsubst $(DEPS)/%,$(BUILD)/deps/%.o,$(1)))
ENGINE_OBJ := $(call obj,$(ENGINE_SRC)) $(call obj,$(C_SRC))
GAME_OBJ   := $(call obj,$(GAME_SRC)) $(BUILD)/generated/uifonts.o
MAIN_OBJ   := $(call obj,$(PORT)/game/main.cpp)

# The Amiga layer (src/): what every program shares, and the headless host with the null GL.
PLATFORM_SRC := src/amiga_os.cpp src/host_input.cpp src/amiga_sdl.cpp
HEADLESS_SRC := src/host_headless.cpp src/gl_null_state.cpp $(VAMOS_FIX)
GLNULL       := $(BUILD)/generated/gl_null.cpp
PLATFORM_OBJ := $(patsubst %,$(BUILD)/amiga/%.o,$(PLATFORM_SRC))
# Programs (not the unit tests) run main on a 1 MB stack of their own (src/amiga_stack.cpp: StackSwap through
# ld --wrap=main), whatever stack the Shell or Workbench gave them, and see AmigaDOS variables through getenv
# (src/amiga_env.cpp, ld --wrap=getenv), read files through a 64 KB stdio buffer (src/amiga_stdio.cpp,
# ld --wrap=fopen), and allocate through their own malloc (src/amiga_malloc.c, ld --wrap of malloc & co. and of
# newlib's _r entry points; features/amiga-malloc/plan.md).
MALLOC_LD := $(foreach f,malloc free realloc calloc _malloc_r _free_r _realloc_r _calloc_r,-Wl,--wrap=$(f))
ifeq ($(HOST),1)
STACK_OBJ :=
STACK_LD  :=
else
STACK_OBJ := $(BUILD)/amiga/src/amiga_stack.cpp.o $(BUILD)/amiga/src/amiga_env.cpp.o $(BUILD)/amiga/src/amiga_stdio.cpp.o \
             $(BUILD)/amiga/src/amiga_malloc.c.o
STACK_LD  := -Wl,--wrap=main -Wl,--wrap=getenv -Wl,--wrap=fopen $(MALLOC_LD)
endif
HEADLESS_OBJ := $(patsubst %,$(BUILD)/amiga/%.o,$(HEADLESS_SRC)) $(BUILD)/generated/gl_null.o
# The game's programs: world streaming timed through ld --wrap (src/amiga_prof.cpp), a 10 s line on stderr.
PROF_OBJ := $(BUILD)/amiga/src/amiga_prof.cpp.o
PROF_LD  := $(foreach f,_ZN13WorldRenderer6streamEffi _ZNK3Pak4readEjRSt6vectorIhSaIhEE \
            _ZNK8WorldMap5buildEiiRKSt3mapISt5arrayIiLm7EEiSt4lessIS2_ESaISt4pairIKS2_iEEEiR14WorldBlockMesh,-Wl,--wrap=$(f))
LIBS         := -Wl,--start-group $(BUILD)/libctw_gameplay.a $(BUILD)/libctw_engine.a -Wl,--end-group

# The AHI audio callback runs in a std::thread. newlib's locks (heap, stdio, per FILE) and per-thread _reent are
# real only with -pthread (newlib-threads.o); without it every lock is an empty rts. Everything is built with it
# (docs/platform-specific.md).
AUDIO_SRC  := src/audio_ahi.cpp
AUDIO_OBJ  := $(patsubst %,$(BUILD)/amiga/%.o,$(AUDIO_SRC))

TESTS := mulhigh64 le datalist savegame_le garages_le amiga_keys gl_bridge fps_label gamefs_index amiga_malloc

.PHONY: all headless game dist hosttest drawbench ahitone test link-check clean
all: $(BUILD)/libctw_engine.a $(BUILD)/libctw_gameplay.a $(BUILD)/GTACTW-headless
headless: $(BUILD)/GTACTW-headless

# ---- the real program: MiniGL screen + input (host_amiga), the GL bridge onto minigl68k, AHI audio
MINIGL     ?= $(HOME)/MiniGL_WOS_V19_mglQ3
MGL_SRC    := $(MINIGL)/classic_68k/dev/MiniGL_Library_Source_Code
GLTHUNKS   := $(BUILD)/generated/gl_minigl_thunks.c
GLINST     := $(BUILD)/generated/gl_minigl_install.cpp
GLBRIDGE_OBJ := $(BUILD)/amiga/src/gl_minigl_emul.cpp.o $(BUILD)/generated/gl_minigl_install.o \
              $(BUILD)/generated/gl_minigl_thunks.o $(BUILD)/generated/gl_null.o
MGLCLIENT_OBJ := $(BUILD)/minigl/minigl68k_open.o $(BUILD)/minigl/minigl_dispatch_stub_gcc.o
REAL_OBJ   := $(patsubst %,$(BUILD)/amiga/%.o,src/host_amiga.cpp src/amiga_keys.cpp src/amiga_sampler.cpp) $(GLBRIDGE_OBJ) \
              $(MGLCLIENT_OBJ) $(AUDIO_OBJ)

game: $(BUILD)/GTACTW
$(BUILD)/GTACTW: $(MAIN_OBJ) $(PLATFORM_OBJ) $(STACK_OBJ) $(PROF_OBJ) $(REAL_OBJ) $(BUILD)/libctw_gameplay.a $(BUILD)/libctw_engine.a
	$(CXX) $(LDFLAGS) $(STACK_LD) $(PROF_LD) $(MAIN_OBJ) $(PLATFORM_OBJ) $(STACK_OBJ) $(PROF_OBJ) $(REAL_OBJ) $(LIBS) -o $@

# One grouped rule (&:): the generator writes both files in one run. It scans the port's sources for gl* names.
GL_SCAN := $(PORT)/third_party/glad/include/glad/gl.h $(ENGINE_SRC) $(GAME_SRC) $(wildcard $(PORT)/src/*/*.h $(PORT)/game/*.h)
$(GLTHUNKS) $(GLINST) &: tools/gen_gltable.py $(MINIGL)/include/libraries/minigl_dispatch.h $(GL_SCAN)
	@mkdir -p $(@D)
	$(PYTHON) tools/gen_gltable.py --minigl $(MINIGL)/include/libraries/minigl_dispatch.h $(GLTHUNKS) $(GLINST)
# C against MiniGL's headers only (no glad, no INT32 override, no port includes)
$(BUILD)/generated/gl_minigl_thunks.o: $(GLTHUNKS)
	$(CC) -std=gnu11 $(CPU) -pthread $(OPT) $(DEFS) -I$(MINIGL)/include -Wall -c $< -o $@
$(BUILD)/generated/gl_minigl_install.o: $(GLINST)
	$(CXX) $(CXXFLAGS) -Isrc -c $< -o $@
$(BUILD)/minigl/minigl68k_open.o: $(MGL_SRC)/client68k/minigl68k_open.c
	@mkdir -p $(@D)
	$(CC) -std=gnu99 $(CPU) -pthread $(OPT) -I$(MINIGL)/include -DMINIGL68K_PROGDIR '-DMINIGL68K_NAME="minigl68k.library"' -c $< -o $@
$(BUILD)/minigl/minigl_dispatch_stub_gcc.o: $(MGL_SRC)/client/minigl_dispatch_stub_gcc.s
	@mkdir -p $(@D)
	$(CC) $(CPU) -c $< -o $@
$(BUILD)/amiga/src/host_amiga.cpp.o: CXXFLAGS += -I$(MINIGL)/include

# dist: everything the hardware tests need (HARDWARE-TEST.md), in build/dist/
dist: $(BUILD)/GTACTW $(BUILD)/GTACTW-headless $(BUILD)/hosttest $(BUILD)/ahitone
	@mkdir -p $(BUILD)/dist
	cp $^ HARDWARE-TEST.md $(BUILD)/dist/

# hosttest: the display/input host and the GL bridge on the real machine (clear colour cycles, input echoed, ESC quits)
hosttest: $(BUILD)/hosttest
$(BUILD)/hosttest: $(BUILD)/amiga/tests/hosttest.cpp.o $(PLATFORM_OBJ) $(STACK_OBJ) \
                   $(patsubst %,$(BUILD)/amiga/%.o,src/host_amiga.cpp src/amiga_keys.cpp src/amiga_sampler.cpp) $(GLBRIDGE_OBJ) \
                   $(MGLCLIENT_OBJ) $(BUILD)/libctw_engine.a
	$(CXX) $(LDFLAGS) $(STACK_LD) $^ -o $@

# gl_bridge: the GL bridge against a recording fake of MiniGL's dispatch table (limits enforced), under vamos
$(BUILD)/tests/gl_bridge_fake.o: tests/gl_bridge_fake.c tests/gl_bridge_fake.h
	@mkdir -p $(@D)
	$(CC) -std=gnu11 $(CPU) -pthread $(OPT) $(DEFS) -I$(MINIGL)/include -Itests -Wall -c $< -o $@
$(BUILD)/tests/gl_bridge: tests/gl_bridge_test.cpp $(GLBRIDGE_OBJ) $(BUILD)/tests/gl_bridge_fake.o $(BUILD)/libctw_engine.a
	$(CXX) $(CXXFLAGS) -Isrc -Itests -I$(MINIGL)/include $< $(GLBRIDGE_OBJ) $(BUILD)/tests/gl_bridge_fake.o $(BUILD)/libctw_engine.a -o $@
# amiga_malloc: the programs' allocator (src/amiga_malloc.c) with its wraps and its chunk walk
$(BUILD)/tests/amiga_malloc.c.o: src/amiga_malloc.c src/amiga_malloc.h
	@mkdir -p $(@D)
	$(CC) -std=gnu11 $(CPU) -pthread $(OPT) -fno-builtin -Wall -DAMIGA_MALLOC_CHECK -c $< -o $@
$(BUILD)/tests/amiga_malloc: tests/amiga_malloc_test.cpp $(BUILD)/tests/amiga_malloc.c.o
	$(CXX) $(CXXFLAGS) -Isrc $< $(BUILD)/tests/amiga_malloc.c.o $(MALLOC_LD) -o $@
# amiga_keys: the raw key table
$(BUILD)/tests/amiga_keys: tests/amiga_keys_test.cpp src/amiga_keys.cpp
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -Isrc $(filter %.cpp,$^) -o $@

# drawbench: the world draw (VBO, lighting, texture) through the bridge and minigl68k, timed on the real machine
drawbench: $(BUILD)/drawbench
$(BUILD)/drawbench: $(BUILD)/amiga/tests/drawbench.cpp.o $(PLATFORM_OBJ) $(STACK_OBJ) \
                    $(patsubst %,$(BUILD)/amiga/%.o,src/host_amiga.cpp src/amiga_keys.cpp src/amiga_sampler.cpp) $(GLBRIDGE_OBJ) \
                    $(MGLCLIENT_OBJ) $(BUILD)/libctw_engine.a
	$(CXX) $(LDFLAGS) $(STACK_LD) $^ -o $@

# ahitone: the AHI backend's hardware test (two open/play/close cycles, allocations and file reads in both tasks).
# Run it on the real machine: exit 0 = pass.
ahitone: $(BUILD)/ahitone
$(BUILD)/ahitone: $(BUILD)/amiga/tests/ahitone.cpp.o $(AUDIO_OBJ) $(STACK_OBJ)
	$(CXX) $(LDFLAGS) $(STACK_LD) $^ -o $@

# GTACTW-headless: the game (port/game/main.cpp, its --shot test mode) on the headless host. No screen, input or
# sound; the logic and the CPU side of drawing run. tools/compare_trace.sh runs it here and on the PC.
$(BUILD)/GTACTW-headless: $(MAIN_OBJ) $(PLATFORM_OBJ) $(STACK_OBJ) $(PROF_OBJ) $(HEADLESS_OBJ) $(BUILD)/libctw_gameplay.a $(BUILD)/libctw_engine.a
	$(CXX) $(LDFLAGS) $(STACK_LD) $(PROF_LD) $(MAIN_OBJ) $(PLATFORM_OBJ) $(STACK_OBJ) $(PROF_OBJ) $(HEADLESS_OBJ) $(LIBS) -o $@

$(BUILD)/amiga/%.cpp.o: %.cpp | $(DEPS)/SDL2/include/SDL.h
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -Isrc -c $< -o $@

# C without -malign-int or the port's includes (the allocator's block headers are its own layout)
$(BUILD)/amiga/%.c.o: %.c
	@mkdir -p $(@D)
	$(CC) -std=gnu11 $(CPU) -pthread $(OPT) -fno-builtin -Wall -c $< -o $@

$(GLNULL): tools/gen_gltable.py FORCE
	@$(PYTHON) tools/gen_gltable.py $@

$(BUILD)/generated/gl_null.o: $(GLNULL)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(DEPS)/SDL2/include/SDL.h $(DEPS)/brotli/c/include/brotli/decode.h:
	@echo "missing $@: run ./fetch-deps.sh first" && false

$(BUILD)/port/%.cpp.o: $(PORT)/%.cpp | $(DEPS)/SDL2/include/SDL.h $(DEPS)/brotli/c/include/brotli/decode.h
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(BUILD)/port/%.c.o: $(PORT)/%.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/deps/%.c.o: $(DEPS)/%.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -c $< -o $@

$(UIFONTS): tools/gen_uifonts.py FORCE
	@$(PYTHON) tools/gen_uifonts.py $(UIFONTS_ARGS) $@

$(BUILD)/generated/uifonts.o: $(UIFONTS)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(BUILD)/libctw_engine.a: $(ENGINE_OBJ)
	@rm -f $@
	$(AR) rcs $@ $^

$(BUILD)/libctw_gameplay.a: $(GAME_OBJ)
	@rm -f $@
	$(AR) rcs $@ $^

# ---- tests: the port's synthetic-data tests that need no host, built for the 68060 and run under vamos (68040
# emulation; it prints the program's stderr on its stdout, and newlib's stdout needs a seekable file).
$(BUILD)/tests/%: ../tests/%_test.cpp $(PLATFORM_OBJ) $(HEADLESS_OBJ) $(BUILD)/libctw_gameplay.a $(BUILD)/libctw_engine.a
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) $< $(PLATFORM_OBJ) $(HEADLESS_OBJ) $(LIBS) -o $@

# Per-test vamos volumes and arguments: datalist lists a drawer on an AmigaOS volume (vol:drawer paths).
TESTDIR := $(abspath $(BUILD))/tests/run
VAMOS_ARGS_datalist := -V ctwtest:$(TESTDIR)
ARGS_datalist := ctwtest:datalist
VAMOS_ARGS_gamefs_index := -V ctwtest:$(TESTDIR)
ARGS_gamefs_index := ctwtest:gamefs_index

test: $(addprefix $(BUILD)/tests/,$(TESTS))
	@rm -rf $(TESTDIR) && mkdir -p $(TESTDIR)/datalist $(TESTDIR)/gamefs_index
	@for t in $(TESTS); do b=$(BUILD)/tests/$$t; \
		case $$t in datalist) va="$(VAMOS_ARGS_datalist)"; a="$(ARGS_datalist)";; gamefs_index) va="$(VAMOS_ARGS_gamefs_index)"; a="$(ARGS_gamefs_index)";; gl_bridge) va=""; a="";; *) va=""; a="";; esac; \
		$(VAMOS) -C 68040 -H disable -m 65536 $$va -- $$b $$a > $$b.out 2> $$b.err; rc=$$?; cat $$b.out; \
		if [ $$rc -ne 0 ]; then echo "$$t: FAILED ($$rc)"; grep -v WARNING $$b.err | tail -5; exit 1; fi; \
	done

# ---- link-check: what the Amiga layer still has to provide
link-check: $(MAIN_OBJ) $(PLATFORM_OBJ) $(BUILD)/libctw_gameplay.a $(BUILD)/libctw_engine.a
	@-$(CXX) $(LDFLAGS) $(MAIN_OBJ) $(PLATFORM_OBJ) $(LIBS) -o $(BUILD)/link-check.out 2> $(BUILD)/link.log
	@grep -oE "undefined reference to \`[^']+'" $(BUILD)/link.log | sed -E "s/undefined reference to \`//; s/'$$//" \
		| sort | uniq -c | sort -rn > $(BUILD)/undefined.txt || true
	@echo "$$(wc -l < $(BUILD)/undefined.txt) undefined symbols, by number of references: $(BUILD)/undefined.txt"

clean:
	rm -rf $(BUILD)

FORCE:

-include $(shell find $(BUILD) -name '*.d' 2>/dev/null)
