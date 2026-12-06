# 3DS port build (run from the repository root, inside WSL), with the Windows devkitARM:
#   make -f platform/3ds/Makefile -j12          -> mzm.3dsx
#   make -f platform/3ds/Makefile -j12 cia      -> mzm.cia
#
# The game and the PC platform layer (platform/pc) are built as for the PC port; the host
# (window, input, sound output) is platform/3ds. The data is extracted as for the PC port
# (REGION=eu by default, see platform/pc/Makefile).
REGION ?= eu

DEVKITPRO_WIN ?= C:/devkitPro
DEVKITPRO_WSL ?= /mnt/c/devkitPro
BIN := $(DEVKITPRO_WSL)/devkitARM/bin/arm-none-eabi-
TOOLS := $(DEVKITPRO_WSL)/tools/bin
CC := $(BIN)gcc.exe
AS := $(BIN)as.exe
CTRULIB := $(DEVKITPRO_WIN)/libctru
# Started from WSL, the Windows gcc cannot work out where it lives (it looks for cc1 next to the
# current folder): give it its prefix, passed on to Windows programs through WSLENV
export GCC_EXEC_PREFIX := $(DEVKITPRO_WIN)/devkitARM/lib/gcc/
export WSLENV := GCC_EXEC_PREFIX

BUILD_DIR := build/3ds_$(REGION)
OUT := build/3ds/mzm

APP_TITLE := Metroid Zero Mission
APP_DESCRIPTION := Port desde el decomp
APP_AUTHOR := mzm-3ds
ICON := platform/3ds/meta/icon.png
RSF := platform/3ds/mzm.rsf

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
ifneq ($(EXTRACT_ROOT),)
ifeq ($(wildcard $(EXTRACT_ROOT)/include/extracted),)
$(error $(EXTRACT_ROOT) is missing, extract the $(REGION) ROM first (see platform/pc/Makefile))
endif
	REGION_FLAGS += -I$(EXTRACT_ROOT)/include
	SOUND_ASM_FLAGS += --root $(EXTRACT_ROOT)
endif
# The song data has pointers at unaligned addresses: see sound_asm.py
SOUND_ASM_FLAGS += --pcrel

PYTHON := python3
PREPROC := $(PYTHON) tools/preproc.py

ARCH := -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft -marm

# Same as the PC build. Never -ffast-math. No -malign-data (x86 only): ARM gcc already aligns
# arrays to 4 bytes, like the ROM.
GAME_CFLAGS := $(ARCH) -O2 -g -std=gnu99 -fno-strict-aliasing -fwrapv -funsigned-char \
	-fcommon -fpermissive -w -fno-toplevel-reorder -mword-relocations \
	-DPLATFORM_PC -DPC_HOST_3DS -D__3DS__ $(REGION_FLAGS) -Iinclude/

PLAT_CFLAGS := $(ARCH) -O2 -g -std=gnu99 -Wall -Wno-unused -fno-strict-aliasing -funsigned-char -fno-common \
	-mword-relocations -DPLATFORM_PC -DPC_HOST_3DS -D__3DS__ $(REGION_FLAGS) \
	-Iplatform/pc -Iplatform/3ds -Iinclude/ -I$(CTRULIB)/include

# Debug options, e.g. EXTRA_CFLAGS=-DMZM_FRAME_DUMP
PLAT_CFLAGS += $(EXTRA_CFLAGS)

DEFSYMS := $(shell awk -f platform/pc/defsyms.awk linker.ld)

EXCLUDED := src/dma.c src/multiboot.c src/data/nes_metroid.c
GAME_SRC := $(filter-out $(EXCLUDED), $(wildcard src/*.c) $(wildcard src/**/*.c) $(wildcard src/**/**/*.c) $(wildcard src/**/**/**/*.c))
PREPROC_SRC := $(shell grep -l "INCTEXT\|SHIFT_JIS" $(GAME_SRC))
GAME_OBJ := $(GAME_SRC:%.c=$(BUILD_DIR)/%.o)

# PC platform layer without its hosts (SDL / headless)
PLAT_SRC := $(filter-out platform/pc/pc_host_sdl.c platform/pc/pc_host_headless.c, $(wildcard platform/pc/*.c)) \
	$(wildcard platform/3ds/*.c)
PLAT_OBJ := $(PLAT_SRC:%.c=$(BUILD_DIR)/%.o)

# Vertex shader of the layer compositor (gpu_3ds.c), assembled with picasso and kept as a C array
SHADER_SRC := platform/3ds/compose.v.pica
SHADER_BIN := $(BUILD_DIR)/shader/compose.shbin
SHADER_C := $(BUILD_DIR)/shader/compose_shbin.c
SHADER_OBJ := $(BUILD_DIR)/shader/compose_shbin.o

SOUND_SRC := sound/voice_groups.s sound/programmable_wave_data.s sound/sound_entries.s \
	sound/tracks/track_0.s sound/direct_sound_data.s sound/track_data.s
SOUND_OBJ := $(SOUND_SRC:%.s=$(BUILD_DIR)/%.o)
SOUND_DEPS := $(wildcard sound/tracks/*.s sound/voicegroups/*.inc) sound/m_play_def.s asm/music_voice.inc

STATE_BEGIN_OBJ := $(BUILD_DIR)/platform/pc/markers/pc_state_begin.o
STATE_END_OBJ := $(BUILD_DIR)/platform/pc/markers/pc_state_end.o

.DEFAULT_GOAL := all
SUSPEND_OBJ := $(BUILD_DIR)/platform/pc/pc_suspend.o
$(SUSPEND_OBJ): $(GAME_OBJ) $(SOUND_OBJ) $(filter-out $(SUSPEND_OBJ), $(PLAT_OBJ))
$(SUSPEND_OBJ): PLAT_CFLAGS += -DPC_BUILD_ID=$(shell date +%s)

all: $(OUT).3dsx

# The sound data sits in .data (it is patched at startup): after the markers, so it stays out
# of the suspend point
$(OUT).elf: $(STATE_BEGIN_OBJ) $(GAME_OBJ) $(STATE_END_OBJ) $(SOUND_OBJ) $(PLAT_OBJ) $(SHADER_OBJ)
	@mkdir -p $(dir $@)
	@echo "  LD $@"
	@$(CC) -specs=3dsx.specs -g $(ARCH) -Wl,-Map,$(OUT).map -Wl,--wrap=GSPGPU_FlushDataCache -o $@ $^ $(DEFSYMS) \
		-L$(CTRULIB)/lib -lcitro3d -lctru -lm

$(OUT).smdh: $(ICON) platform/3ds/Makefile
	@mkdir -p $(dir $@)
	@$(TOOLS)/smdhtool.exe --create "$(APP_TITLE)" "$(APP_DESCRIPTION)" "$(APP_AUTHOR)" $(ICON) $@

$(OUT).3dsx: $(OUT).elf $(OUT).smdh
	@$(TOOLS)/3dsxtool.exe $< $@ --smdh=$(OUT).smdh
	@echo "built $@"

# CIA: makerom + bannertool. The banner must stay simple (no rotations, scale >= 0.3, < 330 KB)
# or the HOME menu freezes.
cia: $(OUT).elf $(OUT).smdh
	@$(TOOLS)/bannertool.exe makebanner -i platform/3ds/meta/banner.png -a platform/3ds/meta/banner.wav -o $(OUT).bnr
	@$(TOOLS)/makerom.exe -f cia -o $(OUT).cia -elf $(OUT).elf -rsf $(RSF) \
		-icon $(OUT).smdh -banner $(OUT).bnr -exefslogo -target t
	@echo "built $(OUT).cia"

$(BUILD_DIR)/sound/%.o: sound/%.s $(SOUND_DEPS) platform/pc/sound_asm.py platform/3ds/Makefile
	@mkdir -p $(dir $@)
	@echo "  AS $<"
	@$(PYTHON) platform/pc/sound_asm.py $< $(BUILD_DIR)/sound/$*.arm.s $(SOUND_ASM_FLAGS)
	@$(AS) -march=armv6k -mfloat-abi=hard $(BUILD_DIR)/sound/$*.arm.s -o $@

$(SHADER_BIN): $(SHADER_SRC)
	@mkdir -p $(dir $@)
	@echo "  PICASSO $<"
	@$(TOOLS)/picasso.exe -o $@ $<

$(SHADER_C): $(SHADER_BIN)
	@$(PYTHON) -c "import sys; d=open(sys.argv[1],'rb').read(); print('const unsigned char compose_shbin[] __attribute__((aligned(4))) = {' + ','.join(str(b) for b in d) + '};'); print('const unsigned int compose_shbin_size = %d;' % len(d))" $< > $@

$(SHADER_OBJ): $(SHADER_C)
	@$(CC) $(PLAT_CFLAGS) -c $< -o $@

$(BUILD_DIR)/platform/%.o: platform/%.c $(wildcard platform/pc/*.h platform/3ds/*.h)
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
	rm -rf $(BUILD_DIR) build/3ds

.PHONY: all clean cia
