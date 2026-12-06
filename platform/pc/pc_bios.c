/*
 * Re-implementation of the GBA BIOS calls the game uses (asm/syscalls.s).
 */
#include <string.h>
#include <math.h>
#include "pc_platform.h"

void CpuSet(const void* src, void* dst, uint32_t control)
{
    uint32_t count = control & 0x1FFFFF;
    int fixedSrc = (control >> 24) & 1;
    int is32 = (control >> 26) & 1;
    uint32_t i;

    if (is32)
    {
        const uint32_t* s = (const uint32_t*)((uintptr_t)src & ~3u);
        uint32_t* d = (uint32_t*)((uintptr_t)dst & ~3u);
        PcVramTouch(d, count * 4);
        for (i = 0; i < count; i++)
            d[i] = fixedSrc ? s[0] : s[i];
    }
    else
    {
        const uint16_t* s = (const uint16_t*)((uintptr_t)src & ~1u);
        uint16_t* d = (uint16_t*)((uintptr_t)dst & ~1u);
        PcVramTouch(d, count * 2);
        for (i = 0; i < count; i++)
            d[i] = fixedSrc ? s[0] : s[i];
    }
}

void CpuFastSet(const void* src, void* dst, uint32_t control)
{
    uint32_t count = control & 0x1FFFFF;
    int fixedSrc = (control >> 24) & 1;
    const uint32_t* s = (const uint32_t*)((uintptr_t)src & ~3u);
    uint32_t* d = (uint32_t*)((uintptr_t)dst & ~3u);
    uint32_t i;

    /* CpuFastSet works in blocks of 8 words */
    count = (count + 7) & ~7u;
    PcVramTouch(d, count * 4);
    for (i = 0; i < count; i++)
        d[i] = fixedSrc ? s[0] : s[i];
}

static void LZ77Uncomp(const void* src, void* dst)
{
    const uint8_t* s = (const uint8_t*)src;
    uint8_t* d = (uint8_t*)dst;
    uint32_t header = s[0] | (s[1] << 8) | (s[2] << 16) | (s[3] << 24);
    uint32_t size = header >> 8;
    uint32_t written = 0;
    int i;

    s += 4;
    PcVramTouch(d, size);
    while (written < size)
    {
        uint8_t flags = *s++;
        for (i = 0; i < 8 && written < size; i++, flags <<= 1)
        {
            if (flags & 0x80)
            {
                uint32_t length = (s[0] >> 4) + 3;
                uint32_t disp = (((s[0] & 0xF) << 8) | s[1]) + 1;
                s += 2;
                while (length-- && written < size)
                {
                    d[written] = d[written - disp];
                    written++;
                }
            }
            else
            {
                d[written++] = *s++;
            }
        }
    }
}

void LZ77UncompVram(const void* src, void* dst)
{
    LZ77Uncomp(src, dst);
}

void LZ77UncompWram(const void* src, void* dst)
{
    LZ77Uncomp(src, dst);
}

/* BIOS DivArm: r0 = denominator, r1 = numerator */
int32_t DivarmDiv(int32_t denom, int32_t number)
{
    return denom == 0 ? 0 : number / denom;
}

int32_t DivarmMod(int32_t denom, int32_t number)
{
    return denom == 0 ? 0 : number % denom;
}

uint16_t Sqrt(uint32_t number)
{
    return (uint16_t)sqrt((double)number);
}

void SoundBias0(void) {}
void SoundBias200(void) {}

int Multiboot(void* mbp)
{
    (void)mbp;
    return 1;
}

/* Waits for the next v-blank: on PC that means running a whole frame */
void VBlankIntrWait(void)
{
    PcRunFrame();
}

void PcSyscall(int num)
{
    switch (num)
    {
        case 2: /* Halt: the main loop waits for the v-blank interrupt */
            PcRunMainLoopFrame();
            break;

        case 5: /* VBlankIntrWait */
            PcRunFrame();
            break;

        default:
            break;
    }
}
