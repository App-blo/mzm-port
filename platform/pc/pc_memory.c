/*
 * Backing storage for the GBA memory map (see include/gba/memory.h).
 * Aligned so 32-bit accesses and the fixed EWRAM offsets the game uses behave as on hardware.
 */
#include "pc_platform.h"

#define ALIGNED __attribute__((aligned(16)))

uint8_t gPcEwram[PC_EWRAM_SIZE] ALIGNED;
uint8_t gPcIwram[PC_IWRAM_SIZE] ALIGNED;
uint8_t gPcIo[PC_IO_SIZE] ALIGNED;
uint8_t gPcPalram[PC_PALRAM_SIZE] ALIGNED;
uint8_t gPcVram[PC_VRAM_SIZE] ALIGNED;
uint8_t gPcOam[PC_OAM_SIZE] ALIGNED;
uint8_t gPcSram[PC_SRAM_SIZE] ALIGNED;
