# CTW-Native for AmigaOS 3.x on a 68060 with its FPU, cross-compiled with AmigaPorts m68k-amigaos-gcc 16.2.
# See amiga/README.md. Run from amiga/: `./fetch-deps.sh` once, then `make`.
#
#   make             the engine and game libraries (build/libctw_engine.a, build/libctw_gameplay.a)
#   make test        the m68k builds of the tests in TESTS, run under vamos
#   make link-check  links GTACTW against them and lists what is still undefined (build/undefined.txt)

TOOLCHAIN ?= $(HOME)/amiga/toolchains/m68k-amigaos-gcc-16.2-rc28
PREFIX    := $(TOOLCHAIN)/bin/m68k-amigaos-
CXX       := $(PREFIX)g++
CC        := $(PREFIX)gcc
AR        := $(PREFIX)ar
VAMOS     ?= vamos
PYTHON    ?= python3

PORT  := ../port
DEPS  := deps
BUILD ?= build

CPU := -m68060 -mhard-float
# int32_t and uint32_t are long on m68k-amigaos and int on the port's hosts. The port mixes them with int in
# std::min / max / clamp, which deduce one type, so it only compiles where they are int. Same size, alignment and
# argument passing; only C++ overloads and name mangling see the difference, and the libraries linked here
# (newlib, libstdc++) have no int32_t in an exported C++ signature (their `long`s are ptrdiff_t / streamsize).
INT32 := -U__INT32_TYPE__ -D__INT32_TYPE__=int -U__UINT32_TYPE__ '-D__UINT32_TYPE__=unsigned int'
OPT   ?= -O2
DEFS  := -DNDEBUG
INCS  := -I$(PORT)/src -I$(PORT)/game -I$(PORT)/third_party/stb -I$(PORT)/third_party/minimp3 \
         -I$(PORT)/third_party/glad/include -I$(DEPS)/SDL2/include -I$(DEPS)/brotli/c/include
WARN  := -Wall -Wno-unused-function

CXXFLAGS := -std=gnu++17 $(CPU) $(OPT) $(INT32) $(DEFS) $(INCS) $(WARN) -MMD -MP
CFLAGS   := -std=gnu11 $(CPU) $(OPT) $(INT32) $(DEFS) $(INCS) -MMD -MP
LDFLAGS  := $(CPU)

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

TESTS := mulhigh64

.PHONY: all test link-check clean
all: $(BUILD)/libctw_engine.a $(BUILD)/libctw_gameplay.a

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
$(BUILD)/tests/%: ../tests/%_test.cpp
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) $< -o $@

test: $(addprefix $(BUILD)/tests/,$(TESTS))
	@for t in $^; do \
		$(VAMOS) -C 68040 $$t > $$t.out 2> $$t.err; rc=$$?; cat $$t.out; \
		if [ $$rc -ne 0 ]; then echo "$$t: FAILED ($$rc)"; tail -5 $$t.err; exit 1; fi; \
	done

# ---- link-check: what the Amiga layer still has to provide
link-check: $(MAIN_OBJ) $(BUILD)/libctw_gameplay.a $(BUILD)/libctw_engine.a
	@-$(CXX) $(LDFLAGS) $^ -o $(BUILD)/GTACTW 2> $(BUILD)/link.log
	@grep -oE "undefined reference to \`[^']+'" $(BUILD)/link.log | sed -E "s/undefined reference to \`//; s/'$$//" \
		| sort | uniq -c | sort -rn > $(BUILD)/undefined.txt || true
	@echo "$$(wc -l < $(BUILD)/undefined.txt) undefined symbols, by number of references: $(BUILD)/undefined.txt"

clean:
	rm -rf $(BUILD)

FORCE:

-include $(shell find $(BUILD) -name '*.d' 2>/dev/null)
