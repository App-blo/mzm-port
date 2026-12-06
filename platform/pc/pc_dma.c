/*
 * DMA emulation.
 * Immediate transfers run when they are started, v-blank and h-blank transfers are
 * stored and replayed by the frame driver at the right time (used for scanline effects).
 */
#include <string.h>
#include "pc_platform.h"

#define DMA_DEST_MASK   (3 << 5)
#define DMA_DEST_INC    (0 << 5)
#define DMA_DEST_DEC    (1 << 5)
#define DMA_DEST_FIXED  (2 << 5)
#define DMA_DEST_RELOAD (3 << 5)
#define DMA_SRC_MASK    (3 << 7)
#define DMA_SRC_DEC     (1 << 7)
#define DMA_SRC_FIXED   (2 << 7)
#define DMA_REPEAT      (1 << 9)
#define DMA_32BIT       (1 << 10)
#define DMA_TIMING_MASK (3 << 12)
#define DMA_TIMING_NOW     (0 << 12)
#define DMA_TIMING_VBLANK  (1 << 12)
#define DMA_TIMING_HBLANK  (2 << 12)
#define DMA_TIMING_SPECIAL (3 << 12)
#define DMA_ENABLE      (1 << 15)

struct PcDmaChannel {
    uintptr_t src;
    uintptr_t dst;
    uint32_t count;
    uint16_t control;
};

static struct PcDmaChannel sDma[4];

void* PcDmaState(size_t* size)
{
    *size = sizeof(sDma);
    return sDma;
}

static void PcDmaWriteRegs(int channel)
{
    uint32_t* regs = (uint32_t*)(gPcIo + IO_DMA0 + channel * 12);

    regs[0] = (uint32_t)sDma[channel].src;
    regs[1] = (uint32_t)sDma[channel].dst;
    regs[2] = (sDma[channel].count & 0xFFFF) | ((uint32_t)sDma[channel].control << 16);
}

/* Transfers to the IO registers alone (h-blank scroll waves), for the 3DS profile */
uint32_t gPcStatIoDma, gPcStatIoDmaLast;

static void PcDmaRun(int channel)
{
    struct PcDmaChannel* dma = &sDma[channel];
    uint16_t control = dma->control;
    uint32_t count = dma->count & (channel == 3 ? 0xFFFF : 0x3FFF);
    int unit = (control & DMA_32BIT) ? 4 : 2;
    int srcStep;
    int dstStep;
    uintptr_t src = dma->src;
    uintptr_t dst = dma->dst;
    uint32_t i;

    if (count == 0)
        count = channel == 3 ? 0x10000 : 0x4000;

    switch (control & DMA_SRC_MASK)
    {
        case DMA_SRC_DEC: srcStep = -unit; break;
        case DMA_SRC_FIXED: srcStep = 0; break;
        default: srcStep = unit; break;
    }

    switch (control & DMA_DEST_MASK)
    {
        case DMA_DEST_DEC: dstStep = -unit; break;
        case DMA_DEST_FIXED: dstStep = 0; break;
        default: dstStep = unit; break;
    }

    if (src == 0 || dst == 0)
        return;

    /*
     * The PPU reads the IO registers on every line: a transfer that only writes them doesn't
     * touch what it keeps copies of (VRAM, palette, OAM), so it isn't counted as a video write
     */
    {
        uintptr_t lo = dstStep < 0 ? dst - (count - 1) * (uint32_t)unit : dst;
        uintptr_t hi = dstStep == 0 ? dst + (uint32_t)unit : lo + count * (uint32_t)unit;

        if (lo >= (uintptr_t)gPcIo && hi <= (uintptr_t)gPcIo + PC_IO_SIZE)
        {
            gPcStatIoDma++;
            gPcStatIoDmaLast = (uint32_t)(lo - (uintptr_t)gPcIo) | ((uint32_t)count << 16);
        }
        else
            gPcVideoWrites++;
    }

    /* What it writes, for the PPU's caches */
    if (dstStep > 0)
        PcVramTouch((void*)dst, count * (uint32_t)unit);
    else if (dstStep < 0)
        PcVramTouch((void*)(dst - (count - 1) * (uint32_t)unit), count * (uint32_t)unit);
    else
        PcVramTouch((void*)dst, (uint32_t)unit);

    if (unit == 4)
    {
        for (i = 0; i < count; i++)
        {
            *(uint32_t*)dst = *(const uint32_t*)src;
            src += srcStep;
            dst += dstStep;
        }
    }
    else
    {
        for (i = 0; i < count; i++)
        {
            *(uint16_t*)dst = *(const uint16_t*)src;
            src += srcStep;
            dst += dstStep;
        }
    }

    dma->src = src;
    if ((control & DMA_DEST_MASK) != DMA_DEST_RELOAD)
        dma->dst = dst;

    if (!(control & DMA_REPEAT) || (control & DMA_TIMING_MASK) == DMA_TIMING_NOW)
        dma->control &= ~DMA_ENABLE;

    PcDmaWriteRegs(channel);
}

void PcDmaSet(int channel, const volatile void* src, volatile void* dst, unsigned int cnt)
{
    struct PcDmaChannel* dma;

    if (channel < 0 || channel > 3)
        return;

    dma = &sDma[channel];
    dma->src = (uintptr_t)src;
    dma->dst = (uintptr_t)dst;
    dma->count = cnt & 0xFFFF;
    dma->control = cnt >> 16;
    PcDmaWriteRegs(channel);

    if (!(dma->control & DMA_ENABLE))
        return;

    if ((dma->control & DMA_TIMING_MASK) == DMA_TIMING_NOW)
        PcDmaRun(channel);
}

/* The game also stops DMAs by writing the control register directly */
static void PcDmaSyncFromRegs(int channel)
{
    uint32_t* regs = (uint32_t*)(gPcIo + IO_DMA0 + channel * 12);
    uint16_t control = regs[2] >> 16;

    if (!(control & DMA_ENABLE))
        sDma[channel].control &= ~DMA_ENABLE;
}

static void PcDmaTrigger(uint16_t timing)
{
    int i;

    for (i = 0; i < 4; i++)
    {
        PcDmaSyncFromRegs(i);

        if (!(sDma[i].control & DMA_ENABLE))
            continue;
        if ((sDma[i].control & DMA_TIMING_MASK) != timing)
            continue;

        PcDmaRun(i);
    }
}

void PcDmaOnVBlank(void)
{
    PcDmaTrigger(DMA_TIMING_VBLANK);
}

void PcDmaOnHBlank(void)
{
    PcDmaTrigger(DMA_TIMING_HBLANK);
}

/* ---- Replacements for src/dma.c ---- */

void DmaTransfer(uint8_t channel, const void* src, void* dst, uint32_t len, uint8_t bitSize)
{
    (void)channel;
    (void)bitSize;
    PcVramTouch(dst, len);
    memmove(dst, src, len);
}

void BitFill(uint8_t channel, uint32_t value, void* dst, uint32_t len, uint8_t bitSize)
{
    uint32_t i;
    (void)channel;

    PcVramTouch(dst, len);
    if (bitSize == 32)
    {
        uint32_t* d = (uint32_t*)dst;
        for (i = 0; i < len / 4; i++)
            d[i] = value;
    }
    else
    {
        uint16_t* d = (uint16_t*)dst;
        for (i = 0; i < len / 2; i++)
            d[i] = (uint16_t)value;
    }
}
