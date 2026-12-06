/*
 * Battery save persistence.
 *
 * The game reads and writes its save data in SRAM (gPcSram). It is loaded from a .sav file at
 * startup and written back whenever its contents change. The file holds the raw 32 KB SRAM
 * image, the same layout GBA emulators use, so saves can be moved between them.
 *
 * Path: MZM_SAV environment variable, otherwise "mzm.sav" next to the game
 * ("mzm_eu.sav" for the European version). The headless test
 * build only touches a save file when MZM_SAV is set, so tests never overwrite a real save.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pc_platform.h"

#define SAVE_SIZE 0x8000
/* How often to look for changes, in frames */
#define SAVE_CHECK_INTERVAL 30

static char sSavePath[1024];
static uint8_t sLastSaved[SAVE_SIZE] __attribute__((aligned(4)));
static int sEnabled;
static uint32_t sFramesSinceCheck;

/* What is being written: a copy, so the game can go on changing SRAM meanwhile */
static uint8_t sWriteBuf[SAVE_SIZE] __attribute__((aligned(4)));
static volatile int sWriteFailed;

static void PcSaveWriteFile(void)
{
    char tmpPath[1040];
    FILE* f;

    /* Write to a temporary file first so a crash mid-write never corrupts the save */
    snprintf(tmpPath, sizeof(tmpPath), "%s.tmp", sSavePath);
    f = fopen(tmpPath, "wb");
    if (f == NULL)
    {
        fprintf(stderr, "save: could not write %s\n", tmpPath);
        sWriteFailed = 1;
        return;
    }

    if (fwrite(sWriteBuf, 1, SAVE_SIZE, f) != SAVE_SIZE)
    {
        fclose(f);
        remove(tmpPath);
        fprintf(stderr, "save: short write to %s\n", tmpPath);
        sWriteFailed = 1;
        return;
    }
    fclose(f);

    remove(sSavePath);
    if (rename(tmpPath, sSavePath) != 0)
    {
        fprintf(stderr, "save: could not replace %s\n", sSavePath);
        sWriteFailed = 1;
        return;
    }
}

static int PcSaveBusy(void)
{
#ifdef PC_HOST_3DS
    return PcHostBackgroundBusy();
#else
    return 0;
#endif
}

static void PcSaveWait(void)
{
#ifdef PC_HOST_3DS
    PcHostBackgroundWait();
#endif
}

static void PcSaveWrite(int now)
{
    memcpy(sWriteBuf, gPcSram, SAVE_SIZE);
    memcpy(sLastSaved, gPcSram, SAVE_SIZE);
#ifdef PC_HOST_3DS
    if (!now)
    {
        /* The SD takes ~200 ms: on its own thread */
        PcHostBackgroundStart(PcSaveWriteFile);
        return;
    }
#else
    (void)now;
#endif
    PcSaveWriteFile();
}

/* A write that failed is tried again at the next check */
static int PcSaveChanged(void)
{
    if (sWriteFailed)
    {
        sWriteFailed = 0;
        return 1;
    }
    return !PcSame32(sLastSaved, gPcSram, SAVE_SIZE);
}

void PcSaveInit(const char* exeDir)
{
    const char* env = getenv("MZM_SAV");
    FILE* f;

    /* A new cartridge has its SRAM erased to 0xFF */
    memset(gPcSram, 0xFF, PC_SRAM_SIZE);

    if (env != NULL && env[0] != '\0')
    {
        snprintf(sSavePath, sizeof(sSavePath), "%s", env);
    }
    else
    {
#ifdef PC_NO_SDL
        sEnabled = 0;
        memcpy(sLastSaved, gPcSram, SAVE_SIZE);
        return;
#else
        /* Each region has its own save layout: keep their saves apart */
#ifdef REGION_EU
        snprintf(sSavePath, sizeof(sSavePath), "%smzm_eu.sav", exeDir ? exeDir : "");
#else
        snprintf(sSavePath, sizeof(sSavePath), "%smzm.sav", exeDir ? exeDir : "");
#endif
#endif
    }

    sEnabled = 1;

    f = fopen(sSavePath, "rb");
    if (f != NULL)
    {
        size_t read = fread(gPcSram, 1, SAVE_SIZE, f);
        fclose(f);
        fprintf(stderr, "save: loaded %s (%u bytes)\n", sSavePath, (unsigned)read);
    }
    else
    {
        fprintf(stderr, "save: no save file yet, will create %s\n", sSavePath);
    }

    memcpy(sLastSaved, gPcSram, SAVE_SIZE);
}

void PcSaveFrame(void)
{
    if (!sEnabled)
        return;

    if (++sFramesSinceCheck < SAVE_CHECK_INTERVAL)
        return;
    /* Still writing the last one: look again next frame */
    if (PcSaveBusy())
        return;
    sFramesSinceCheck = 0;

    if (PcSaveChanged())
        PcSaveWrite(0);
}

void PcSaveFlush(void)
{
    if (!sEnabled)
        return;
    PcSaveWait();
    if (PcSaveChanged())
        PcSaveWrite(1);
}
