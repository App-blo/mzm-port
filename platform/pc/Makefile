# PC port build (run from the repository root, inside WSL/Linux):
#   make -f platform/pc/Makefile -j
#
# The game code is compiled as 32-bit, since the decomp assumes 4-byte pointers.

# REGION=eu (default): the European ROM, with its five languages. Its data is extracted apart
# from the US data, which the GBA build uses:
#   cp <eu rom> mzm_eu_baserom.gba && python3 tools/extractor.py -r eu --root build/eu
# REGION=us: the US ROM, data extracted the usual way (make extract).
REGION ?= eu
TARGET ?= linux

BUILD_DIR := build/pc_$(TARGET)_$(REGION)

ifeq ($(TARGET),win32)
	CC := i686-w64-mingw32-gcc
	AS := i686-w64-mingw32-as
	SOUND_ASM_FLAGS := --underscore
	EXE := mzm.exe
	PLATFORM_LIBS := -lmingw32 -lSDL2main -lSDL2 -mwindows -Wl,--disable-dynamicbase -Wl,--image-base=0x400000
	SDL_CFLAGS := -Iplatform/pc/sdl2/i686-w64-mingw32/include/SDL2 -Dmain=SDL_main
	SDL_LDFLAGS := -Lplatform/pc/sdl2/i686-w64-mingw32/lib
else
	CC := gcc -m32
	AS := as --32
	SOUND_ASM_FLAGS :=
	EXE := mzm
	PLATFORM_LIBS := $(shell pkg-config --libs sdl2 2>/dev/null) -lm
	SDL_CFLAGS := $(shell pkg-config --cflags sdl2 2>/dev/null)
endif

ifeq ($(REGION),us)
	REGION_FLAGS := -DREGION_US
endif
ifeq ($(REGION),eu)
	REGION_FLAGS := -DREGION_EU
	EXTRACT_ROOT := build/eu
endif
ifeq ($(REGION),jp)
	REGION_FLAGS := -DREGION_JP
endif

# Data extracted to its own folder: searched before the repository's include/ and sound/
ifneq ($(EXTRACT_ROOT),)
ifeq ($(wildcard $(EXTRACT_ROOT)/include/extracted),)
$(error $(EXTRACT_ROOT) is missing, extract the $(REGION) ROM first (see the top of this file))
endif
	REGION_FLAGS += -I$(EXTRACT_ROOT)/include
	SOUND_ASM_FLAGS += --root $(EXTRACT_ROOT)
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

PLAT_CFLAGS := -O2 -g -std=gnu99 -Wall -Wno-unused -fno-strict-aliasing -funsigned-char -fno-common \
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

# Song data (ARM assembly), converted for the host assembler. Same order as linker.ld.
SOUND_SRC := sound/voice_groups.s sound/programmable_wave_data.s sound/sound_entries.s 	sound/tracks/track_0.s sound/direct_sound_data.s sound/track_data.s
SOUND_OBJ := $(SOUND_SRC:%.s=$(BUILD_DIR)/%.o)
SOUND_DEPS := $(wildcard sound/tracks/*.s sound/voicegroups/*.inc) sound/m_play_def.s asm/music_voice.inc
PLAT_OBJ := $(PLAT_SRC:%.c=$(BUILD_DIR)/%.o)

# Markers around the game's variables, for the suspend point (pc_suspend.c): linked right before
# and right after the game's objects, so their .data and .bss sit in between
STATE_BEGIN_OBJ := $(BUILD_DIR)/platform/pc/markers/pc_state_begin.o
STATE_END_OBJ := $(BUILD_DIR)/platform/pc/markers/pc_state_end.o

# A suspend file is only valid for the build that wrote it: pc_suspend.o gets a new id whenever
# anything else is rebuilt
.DEFAULT_GOAL := all
SUSPEND_OBJ := $(BUILD_DIR)/platform/pc/pc_suspend.o
$(SUSPEND_OBJ): $(GAME_OBJ) $(SOUND_OBJ) $(filter-out $(SUSPEND_OBJ), $(PLAT_OBJ))
$(SUSPEND_OBJ): PLAT_CFLAGS += -DPC_BUILD_ID=$(shell date +%s)

all: $(EXE)

$(EXE): $(STATE_BEGIN_OBJ) $(GAME_OBJ) $(SOUND_OBJ) $(STATE_END_OBJ) $(PLAT_OBJ)
	@echo "  LD $@"
	@$(CC) $(if $(filter win32,$(TARGET)),,-no-pie) -o $@ $^ $(DEFSYMS) $(SDL_LDFLAGS) $(PLATFORM_LIBS)
	@$(if $(filter win32,$(TARGET)),cp platform/pc/sdl2/i686-w64-mingw32/bin/SDL2.dll .,true)

$(BUILD_DIR)/sound/%.o: sound/%.s $(SOUND_DEPS) platform/pc/sound_asm.py
	@mkdir -p $(dir $@)
	@echo "  AS $<"
	@$(PYTHON) platform/pc/sound_asm.py $< $(BUILD_DIR)/sound/$*.x86.s $(SOUND_ASM_FLAGS)
	@$(AS) $(BUILD_DIR)/sound/$*.x86.s -o $@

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
