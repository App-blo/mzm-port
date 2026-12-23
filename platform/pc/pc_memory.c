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
uint32_t gPcVramDirty[PC_VRAM_DIRTY_WORDS];
/* Counts the marked writes to VRAM: unchanged, nothing was written */
uint32_t gPcVramWrites;

void PcVramTouch(const volatile void* dst, unsigned int bytes)
{
    uintptr_t start = (uintptr_t)dst - (uintptr_t)gPcVram;
    uintptr_t end;
    uint32_t bit;

    if (start >= PC_VRAM_SIZE || bytes == 0)
        return;
    end = start + bytes;
    if (end > PC_VRAM_SIZE)
        end = PC_VRAM_SIZE;
    gPcVramWrites++;
    for (bit = (uint32_t)(start >> 5); bit <= (uint32_t)((end - 1) >> 5); bit++)
        gPcVramDirty[bit >> 5] |= 1u << (bit & 31);
}

void PcVramTouchAll(void)
{
    int i;

    gPcVramWrites++;
    for (i = 0; i < PC_VRAM_DIRTY_WORDS; i++)
        gPcVramDirty[i] = 0xFFFFFFFF;
}
