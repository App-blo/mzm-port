# PC port build (run from the repository root, inside WSL/Linux):
#   make -f platform/pc/Makefile -j
#
# The game code is compiled as 32-bit, since the decomp assumes 4-byte pointers.

REGION ?= us
TARGET ?= linux

BUILD_DIR := build/pc_$(TARGET)

ifeq ($(TARGET),win32)
	CC := i686-w64-mingw32-gcc
	EXE := mzm.exe
	PLATFORM_LIBS := -lmingw32 -lSDL2main -lSDL2 -mwindows -Wl,--disable-dynamicbase -Wl,--image-base=0x400000
	SDL_CFLAGS := -Iplatform/pc/sdl2/i686-w64-mingw32/include/SDL2 -Dmain=SDL_main
	SDL_LDFLAGS := -Lplatform/pc/sdl2/i686-w64-mingw32/lib
else
	CC := gcc -m32
	EXE := mzm
	PLATFORM_LIBS := $(shell pkg-config --libs sdl2 2>/dev/null) -lm
	SDL_CFLAGS := $(shell pkg-config --cflags sdl2 2>/dev/null)
endif

ifeq ($(REGION),us)
	REGION_FLAGS := -DREGION_US
endif
ifeq ($(REGION),eu)
	REGION_FLAGS := -DREGION_EU
endif
ifeq ($(REGION),jp)
	REGION_FLAGS := -DREGION_JP
endif

# Without SDL2 available, build the headless runner (writes BMP screenshots)
ifeq ($(NO_SDL),1)
	SDL_CFLAGS := -DPC_NO_SDL
	PLATFORM_LIBS := -lm
endif

PYTHON := python3
PREPROC := $(PYTHON) tools/preproc.py

# -fno-toplevel-reorder / -malign-data=abi: keep data in source order without extra padding.
# Some copies read past the end of an array into the next one, as the ROM layout allows
# (e.g. the pause screen copies 0x3000 bytes from the 0x1400 byte sMinimapTilesGfx).
GAME_CFLAGS := -O2 -g -std=gnu99 -fno-strict-aliasing -fwrapv -funsigned-char \
	-fno-pie -fcommon -fpermissive -w -fno-toplevel-reorder -malign-data=abi \
	-DPLATFORM_PC $(REGION_FLAGS) -Iinclude/

PLAT_CFLAGS := -O2 -g -std=gnu99 -Wall -Wno-unused -fno-strict-aliasing -funsigned-char \
	-DPLATFORM_PC $(REGION_FLAGS) $(SDL_CFLAGS) -Iplatform/pc -Iinclude/

# Fixed-address EWRAM/IWRAM symbols from linker.ld, pointed into the PC memory arrays
DEFSYMS := $(shell awk -v prefix=$(if $(filter win32,$(TARGET)),_,) -f platform/pc/defsyms.awk linker.ld)

# Files replaced by the platform layer (hand written asm / link cable / embedded NES rom)
EXCLUDED := src/dma.c src/multiboot.c src/data/nes_metroid.c

GAME_SRC := $(filter-out $(EXCLUDED), $(wildcard src/*.c) $(wildcard src/**/*.c) $(wildcard src/**/**/*.c) $(wildcard src/**/**/**/*.c))
# Files that need the text preprocessor (INCTEXT / SHIFT_JIS)
PREPROC_SRC := $(shell grep -l "INCTEXT\|SHIFT_JIS" $(GAME_SRC))

PLAT_SRC := $(wildcard platform/pc/*.c)

GAME_OBJ := $(GAME_SRC:%.c=$(BUILD_DIR)/%.o)
PLAT_OBJ := $(PLAT_SRC:%.c=$(BUILD_DIR)/%.o)

all: $(EXE)

$(EXE): $(GAME_OBJ) $(PLAT_OBJ)
	@echo "  LD $@"
	@$(CC) $(if $(filter win32,$(TARGET)),,-no-pie) -o $@ $^ $(DEFSYMS) $(SDL_LDFLAGS) $(PLATFORM_LIBS)
	@$(if $(filter win32,$(TARGET)),cp platform/pc/sdl2/i686-w64-mingw32/bin/SDL2.dll .,true)

$(BUILD_DIR)/platform/%.o: platform/%.c $(wildcard platform/pc/*.h)
	@mkdir -p $(dir $@)
	@echo "  CC $<"
	@$(CC) $(PLAT_CFLAGS) -c $< -o $@

$(filter $(PREPROC_SRC:%.c=$(BUILD_DIR)/%.o), $(GAME_OBJ)): $(BUILD_DIR)/%.o: %.c
	@mkdir -p $(dir $@)
	@echo "  CC $< (preproc)"
	@$(PREPROC) $< charmap.txt > $(BUILD_DIR)/$*.pp.c
	@$(CC) $(GAME_CFLAGS) -iquote $(dir $<) -c $(BUILD_DIR)/$*.pp.c -o $@

$(BUILD_DIR)/src/%.o: src/%.c
	@mkdir -p $(dir $@)
	@echo "  CC $<"
	@$(CC) $(GAME_CFLAGS) -c $< -o $@

clean:
	rm -rf $(BUILD_DIR) $(EXE)

.PHONY: all clean
