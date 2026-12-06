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

static void PcSaveWrite(void)
{
    char tmpPath[1040];
    FILE* f;

    /* Write to a temporary file first so a crash mid-write never corrupts the save */
    snprintf(tmpPath, sizeof(tmpPath), "%s.tmp", sSavePath);
    f = fopen(tmpPath, "wb");
    if (f == NULL)
    {
        fprintf(stderr, "save: could not write %s\n", tmpPath);
        return;
    }

    if (fwrite(gPcSram, 1, SAVE_SIZE, f) != SAVE_SIZE)
    {
        fclose(f);
        remove(tmpPath);
        fprintf(stderr, "save: short write to %s\n", tmpPath);
        return;
    }
    fclose(f);

    remove(sSavePath);
    if (rename(tmpPath, sSavePath) != 0)
    {
        fprintf(stderr, "save: could not replace %s\n", sSavePath);
        return;
    }

    memcpy(sLastSaved, gPcSram, SAVE_SIZE);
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
    sFramesSinceCheck = 0;

    if (!PcSame32(sLastSaved, gPcSram, SAVE_SIZE))
        PcSaveWrite();
}

void PcSaveFlush(void)
{
    if (sEnabled && !PcSame32(sLastSaved, gPcSram, SAVE_SIZE))
        PcSaveWrite();
}
