/*
 * Suspend point: closing the game during gameplay saves its whole state, and the next launch
 * continues from there. The suspend file is deleted as soon as it is loaded, so it can't be used
 * to go back: it only lets the player stop anywhere, not only in a save room.
 *
 * The state is taken where the main loop waits for v-blank (PcRunMainLoopFrame): there the game
 * is between two frames and its stack is always the same, so its memory is all that matters:
 *   - the variables of the game's own objects, linked between the pc_state_begin and
 *     pc_state_end markers (see the Makefile),
 *   - the emulated GBA memory (EWRAM, IWRAM, IO, palettes, VRAM, OAM) and DMA channels,
 *   - the few platform variables the game writes.
 * SRAM is left out: it is the regular save, flushed to its file at the same time.
 *
 * The executable has fixed addresses, so the pointers in that memory stay valid between runs of
 * the same build. A suspend file from another build is discarded.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pc_platform.h"

#ifndef PC_BUILD_ID
#define PC_BUILD_ID 0
#endif

/* Markers around the game's variables (platform/pc/markers) */
extern char gPcStateBeginData, gPcStateEndData, gPcStateBeginBss, gPcStateEndBss;
/* A variable of the game, to check the markers really surround its variables */
extern void* sStoryTextPointers[];
void agbmain(void);

/* Platform variables written by the game */
extern int32_t gPcViewLimitLeft;
extern int32_t gPcViewLimitRight;

#define SUSPEND_MAGIC "MZMSUSP1"
#define MAX_REGIONS 16

struct PcSuspendRegion {
    void* data;
    uint32_t size;
};

struct PcSuspendHeader {
    char magic[8];
    uint32_t buildId;
    uint32_t mainAddress;
    uint32_t regionCount;
    uint32_t regionSizes[MAX_REGIONS];
    int32_t wideMargin;
};

static char sSuspendPath[1024];

static int PcSuspendRegions(struct PcSuspendRegion* regions)
{
    int count = 0;
    size_t dmaSize;
    void* dma = PcDmaState(&dmaSize);

    regions[count].data = &gPcStateBeginData;
    regions[count++].size = (uint32_t)(&gPcStateEndData - &gPcStateBeginData);
    regions[count].data = &gPcStateBeginBss;
    regions[count++].size = (uint32_t)(&gPcStateEndBss - &gPcStateBeginBss);
    regions[count].data = gPcEwram;
    regions[count++].size = PC_EWRAM_SIZE;
    regions[count].data = gPcIwram;
    regions[count++].size = PC_IWRAM_SIZE;
    regions[count].data = gPcIo;
    regions[count++].size = PC_IO_SIZE;
    regions[count].data = gPcPalram;
    regions[count++].size = PC_PALRAM_SIZE;
    regions[count].data = gPcVram;
    regions[count++].size = PC_VRAM_SIZE;
    regions[count].data = gPcOam;
    regions[count++].size = PC_OAM_SIZE;
    regions[count].data = dma;
    regions[count++].size = (uint32_t)dmaSize;
    regions[count].data = &gPcViewLimitLeft;
    regions[count++].size = sizeof(gPcViewLimitLeft);
    regions[count].data = &gPcViewLimitRight;
    regions[count++].size = sizeof(gPcViewLimitRight);
    regions[count].data = &gPcHudOamCount;
    regions[count++].size = sizeof(gPcHudOamCount);

    return count;
}

static void PcSuspendFillHeader(struct PcSuspendHeader* header, const struct PcSuspendRegion* regions, int count)
{
    int i;

    memset(header, 0, sizeof(*header));
    memcpy(header->magic, SUSPEND_MAGIC, sizeof(header->magic));
    header->buildId = (uint32_t)PC_BUILD_ID;
    header->mainAddress = (uint32_t)(uintptr_t)&agbmain;
    header->regionCount = (uint32_t)count;
    for (i = 0; i < count; i++)
        header->regionSizes[i] = regions[i].size;
    header->wideMargin = gPcWideMargin;
}

/* Whether the markers ended up around the game's variables, as the link order should place them */
static int PcSuspendLayoutValid(void)
{
    const char* gameVariable = (const char*)sStoryTextPointers;

    if (&gPcStateEndData <= &gPcStateBeginData || &gPcStateEndBss <= &gPcStateBeginBss)
        return 0;
    return gameVariable > &gPcStateBeginData && gameVariable < &gPcStateEndData;
}

void PcSuspendInit(const char* baseDir)
{
    const char* env = getenv("MZM_SUSPEND");

    sSuspendPath[0] = '\0';
    if (!PcSuspendLayoutValid())
    {
        fprintf(stderr, "suspend: the game's variables are not where expected, suspend disabled\n");
        return;
    }

    if (env != NULL)
    {
        snprintf(sSuspendPath, sizeof(sSuspendPath), "%s", env);
    }
    else
    {
#ifndef PC_NO_SDL
#ifdef REGION_EU
        snprintf(sSuspendPath, sizeof(sSuspendPath), "%smzm_eu.suspend", baseDir ? baseDir : "");
#else
        snprintf(sSuspendPath, sizeof(sSuspendPath), "%smzm.suspend", baseDir ? baseDir : "");
#endif
#else
        /* Headless tests only suspend with MZM_SUSPEND */
        (void)baseDir;
#endif
    }
}

int PcSuspendSave(void)
{
    struct PcSuspendRegion regions[MAX_REGIONS];
    struct PcSuspendHeader header;
    char tempPath[1040];
    int count, i, ok;
    FILE* f;

    if (sSuspendPath[0] == '\0')
        return 0;

    count = PcSuspendRegions(regions);
    PcSuspendFillHeader(&header, regions, count);

    /* Written apart then renamed, so a failed write never leaves half a file */
    snprintf(tempPath, sizeof(tempPath), "%s.tmp", sSuspendPath);
    f = fopen(tempPath, "wb");
    if (f == NULL)
        return 0;

    ok = fwrite(&header, sizeof(header), 1, f) == 1;
    for (i = 0; ok && i < count; i++)
        ok = fwrite(regions[i].data, 1, regions[i].size, f) == regions[i].size;
    ok = fclose(f) == 0 && ok;

    if (ok)
    {
        remove(sSuspendPath);
        ok = rename(tempPath, sSuspendPath) == 0;
    }
    if (!ok)
        remove(tempPath);
    return ok;
}

int PcSuspendLoad(void)
{
    struct PcSuspendRegion regions[MAX_REGIONS];
    struct PcSuspendHeader header, expected;
    int count, i, ok;
    FILE* f;

    if (sSuspendPath[0] == '\0')
        return 0;

    f = fopen(sSuspendPath, "rb");
    if (f == NULL)
        return 0;

    count = PcSuspendRegions(regions);
    PcSuspendFillHeader(&expected, regions, count);

    ok = fread(&header, sizeof(header), 1, f) == 1;
    /* The same build only: the margin may differ, it is set back below */
    expected.wideMargin = header.wideMargin;
    ok = ok && memcmp(&header, &expected, sizeof(header)) == 0;
    if (!ok)
        fprintf(stderr, "suspend: %s is from another build, ignored\n", sSuspendPath);

    for (i = 0; ok && i < count; i++)
        ok = fread(regions[i].data, 1, regions[i].size, f) == regions[i].size;
    fclose(f);

    /* Once only, also when it couldn't be used */
    remove(sSuspendPath);

    if (!ok)
        return 0;

    /* All of VRAM is new: the PPU's caches start over */
    PcVramTouchAll();

    /* The tilemaps hold the columns the margin of the suspended game needed */
    if (header.wideMargin != gPcWideMargin)
        PcGameRefreshTilemaps();
    return 1;
}
