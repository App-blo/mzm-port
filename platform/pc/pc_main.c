/*
 * Entry point and frame driver for the PC port.
 *
 * On the GBA the main loop halts until the v-blank interrupt. Here, every time the game
 * waits for v-blank we emulate one whole video frame: the v-blank interrupt, the 160 visible
 * scanlines (with their h-blank / v-count interrupts and h-blank DMAs) and the presentation.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pc_platform.h"
#ifdef PC_HOST_3DS
#include "log_3ds.h"
#endif

#if defined(__linux__)
#include <signal.h>
#include <execinfo.h>
#include <unistd.h>

static void PcCrashHandler(int sig)
{
    void* frames[64];
    int count = backtrace(frames, 64);

    fprintf(stderr, "crash: signal %d, backtrace (resolve with addr2line -f -e mzm):\n", sig);
    backtrace_symbols_fd(frames, count, 2);
    _exit(1);
}
#endif

/* Game symbols */
typedef void (*PcFunc)(void);
extern const PcFunc sIntrTable[13];
void agbmain(void);

#define INTR_INDEX_VBLANK 3
#define INTR_INDEX_HBLANK 4
#define INTR_INDEX_VCOUNT 5

#define IE_VBLANK (1 << 0)
#define IE_HBLANK (1 << 1)
#define IE_VCOUNT (1 << 2)

#define DISPSTAT_IN_VBLANK  (1 << 0)
#define DISPSTAT_IN_HBLANK  (1 << 1)
#define DISPSTAT_VCOUNT_HIT (1 << 2)
#define DISPSTAT_VBLANK_IRQ (1 << 3)
#define DISPSTAT_HBLANK_IRQ (1 << 4)
#define DISPSTAT_VCOUNT_IRQ (1 << 5)

#ifdef PC_HOST_3DS
/* In linear memory, where the GPU reads it */
#define sFrameBuffer PcHostFrameBuffer()
#else
static PcPixel sFrameBuffer[PC_MAX_SCREEN_W * GBA_SCREEN_H];
#endif

/*
 * Widescreen. The margin (pixels per side, 0 = off) comes from mzm.ini / the options menu, or
 * MZM_WIDE. On PC the default is automatic (PC_WIDE_AUTO): the host reports the size of the
 * window or screen and the margin fills it. Until it does, and on hosts that never do, the
 * margin is 22: 284x160, about 16:9. Only gameplay is widened; the game reads
 * gPcWideMargin (include/pc_widescreen.h) to widen its camera, tilemap streaming and sprite culling.
 */

int gPcScreenW = GBA_SCREEN_W;
int32_t gPcWideMargin;
int gPcWideActive;
int gPcWideClipLeft;
int gPcWideClipRight;

/* Horizontal area the camera may show, in world sub-pixels, written by the game's scroll code */
int32_t gPcViewLimitLeft = -0x10000;
int32_t gPcViewLimitRight = 0x10000;
/* OAM slots used by the HUD, written by the game's HUD code */
int32_t gPcHudOamCount;
int32_t gPcHudElsewhere;

extern uint16_t gBg1XPosition;
/* pc_game_hooks.c */
int PcGameWantsWideView(void);
void PcGameFrame(void);

static int PcClampWideMargin(int margin)
{
    if (margin < 0)
        return 0;
#ifdef PC_HOST_3DS
    /* Enlarged 1.5x: 264 pixels fill the 400 of the screen */
    if (gPcConfig.scale && margin > PC_3DS_SCALED_MARGIN)
        return PC_3DS_SCALED_MARGIN;
#endif
    if (margin > (PC_MAX_SCREEN_W - GBA_SCREEN_W) / 2)
        return (PC_MAX_SCREEN_W - GBA_SCREEN_W) / 2;
    return margin;
}

/* Margin used in automatic mode before the host reports its output size */
#define PC_WIDE_AUTO_DEFAULT 22

/* MZM_WIDE fixes the margin, whatever the settings say */
static int sWideEnvFixed;
/* Last output size the host reported (0 = none yet) */
static int sOutputW;
static int sOutputH;

int PcWideIsAuto(void)
{
    return !sWideEnvFixed && gPcConfig.wideMargin == PC_WIDE_AUTO;
}

int PcWideMarginForOutput(int outW, int outH)
{
    int viewW;

    if (outW <= 0 || outH <= 0)
        return 0;
    /* The game keeps its 160 lines: the width those lines span at the output's shape */
    viewW = (int)((int64_t)outW * GBA_SCREEN_H / outH);
    return PcClampWideMargin((viewW - GBA_SCREEN_W) / 2);
}

static void PcWideInit(void)
{
    const char* env = getenv("MZM_WIDE");

    sWideEnvFixed = env != NULL;
    if (sWideEnvFixed)
        gPcWideMargin = PcClampWideMargin(atoi(env));
    else if (gPcConfig.wideMargin == PC_WIDE_AUTO)
        gPcWideMargin = PC_WIDE_AUTO_DEFAULT;
    else
        gPcWideMargin = PcClampWideMargin(gPcConfig.wideMargin);
    gPcScreenW = GBA_SCREEN_W + 2 * gPcWideMargin;
}

/* Sets the game's language from the settings (the system's language if none is chosen) */
void PcApplyLanguageNow(void)
{
    PcGameApplyLanguage(gPcConfig.language != 0 ? gPcConfig.language : PcHostSystemLanguage());
}

/* Changes the widescreen margin while the game runs (options menu) */
void PcSetWideMargin(int margin)
{
    margin = PcClampWideMargin(margin);
    if (margin == gPcWideMargin)
        return;

    gPcWideMargin = margin;
    gPcScreenW = GBA_SCREEN_W + 2 * gPcWideMargin;
    /* The tilemaps only hold the columns the old width needed */
    PcGameRefreshTilemaps();
}

void PcWideSetOutputSize(int w, int h)
{
    if (w <= 0 || h <= 0)
        return;
    sOutputW = w;
    sOutputH = h;
    if (PcWideIsAuto())
        PcSetWideMargin(PcWideMarginForOutput(w, h));
}

void PcWideApplyConfig(void)
{
    /* A choice made in the menu replaces MZM_WIDE */
    sWideEnvFixed = 0;
    if (!PcWideIsAuto())
        PcSetWideMargin(gPcConfig.wideMargin);
    else if (sOutputW > 0)
        PcSetWideMargin(PcWideMarginForOutput(sOutputW, sOutputH));
    else
        PcSetWideMargin(PC_WIDE_AUTO_DEFAULT);
}

/* Decides whether the margins are drawn this frame and converts the camera limits to pixels */
static void PcWideUpdate(void)
{
    gPcWideActive = gPcWideMargin > 0 && PcGameWantsWideView();
    gPcWideClipLeft = (gPcViewLimitLeft - (int32_t)gBg1XPosition) / 4;
    gPcWideClipRight = (gPcViewLimitRight - (int32_t)gBg1XPosition) / 4;

    /*
     * The limits only hide the margins: the 240 pixels of the GBA screen always show what the
     * game shows. Moving between scrolls the limits switch at once while the camera is still
     * catching up, and would otherwise black out part of the regular screen.
     */
    if (gPcWideClipLeft > 0)
        gPcWideClipLeft = 0;
    if (gPcWideClipRight < GBA_SCREEN_W)
        gPcWideClipRight = GBA_SCREEN_W;
}
static uint32_t sFrameCount;
/* The frame runs where the game's main loop waits for v-blank */
static int sInMainLoop;
/* The suspend file was looked for */
static int sResumeChecked;

static int PcInterruptEnabled(uint16_t ieFlag, uint16_t dispstatFlag)
{
    if (!(PcIoRead16(IO_IME) & 1))
        return 0;
    if (!(PcIoRead16(IO_IE) & ieFlag))
        return 0;
    if (!(PcIoRead16(IO_DISPSTAT) & dispstatFlag))
        return 0;
    return 1;
}

uint32_t gPcVideoWrites;

static void PcCallInterrupt(int index)
{
    gPcVideoWrites++;
    if (sIntrTable[index] != NULL)
        sIntrTable[index]();
}

static void PcSetVCount(int line)
{
    uint16_t dispstat = PcIoRead16(IO_DISPSTAT);
    int lyc = dispstat >> 8;

    PcIoWrite16(IO_VCOUNT, (uint16_t)line);

    dispstat &= ~(DISPSTAT_IN_VBLANK | DISPSTAT_IN_HBLANK | DISPSTAT_VCOUNT_HIT);
    if (line >= GBA_SCREEN_H && line < 227)
        dispstat |= DISPSTAT_IN_VBLANK;
    if (line == lyc)
        dispstat |= DISPSTAT_VCOUNT_HIT;
    PcIoWrite16(IO_DISPSTAT, dispstat);

    if (line == lyc && PcInterruptEnabled(IE_VCOUNT, DISPSTAT_VCOUNT_IRQ))
        PcCallInterrupt(INTR_INDEX_VCOUNT);
}

void PcRunFrame(void)
{
    int y;
    uint16_t keys;

    /* The time since the end of the last frame went to the game's logic */
    PC_PROF_MARK("juego");
    PC_PROF_FRAME();

    /* V-blank */
    PcGameFrame();
    PcSetVCount(GBA_SCREEN_H);
    if (PcInterruptEnabled(IE_VBLANK, DISPSTAT_VBLANK_IRQ))
        PcCallInterrupt(INTR_INDEX_VBLANK);
    PcDmaOnVBlank();

    PC_PROF_MARK("vblank");

    /* Visible scanlines */
    PcWideUpdate();
#ifdef PC_HOST_3DS
    PcHostFrameStart();
    PC_PROF_MARK("espera gpu");
#endif
    for (y = 0; y < GBA_SCREEN_H; y++)
    {
        PcSetVCount(y);
        PcPpuRenderLine(y, &sFrameBuffer[y * PC_FRAME_PITCH]);

        PcIoWrite16(IO_DISPSTAT, PcIoRead16(IO_DISPSTAT) | DISPSTAT_IN_HBLANK);
        if (PcInterruptEnabled(IE_HBLANK, DISPSTAT_HBLANK_IRQ))
            PcCallInterrupt(INTR_INDEX_HBLANK);
        PcDmaOnHBlank();
    }

    /*
     * The game logic of the next frame runs "during" the top of the screen. Some loading code
     * busy-waits until VCOUNT leaves the visible area, so report line 0 while the logic runs.
     */
    PcIoWrite16(IO_VCOUNT, 0);
    PcIoWrite16(IO_DISPSTAT, PcIoRead16(IO_DISPSTAT) & ~(DISPSTAT_IN_VBLANK | DISPSTAT_IN_HBLANK));

    PC_PROF_MARK("ppu");
    PcAudioFrame();
    PC_PROF_MARK("audio");
    keys = PcHostPresent(sFrameBuffer);
    PC_PROF_MARK("entrada y menú");
    /* KEYINPUT is active low */
    PcIoWrite16(IO_KEYINPUT, (uint16_t)(~keys & 0x3FF));
    PcApplyLanguageNow();

    /*
     * Suspend point: continue from it at the first frame of the main loop (the game has set
     * itself up by then), right where it was taken
     */
    if (sInMainLoop && !sResumeChecked)
    {
        sResumeChecked = 1;
        if (PcSuspendLoad())
        {
            /* The restored IO holds the keys of back then */
            PcIoWrite16(IO_KEYINPUT, (uint16_t)(~keys & 0x3FF));
            PcApplyLanguageNow();
        }
    }

    sFrameCount++;
    PcSaveFrame();
    PC_PROF_MARK("guardado");
    if (getenv("MZM_TRACE") && sFrameCount % 30 == 0)
        fprintf(stderr, "frame %u\n", sFrameCount);

    if (PcHostShouldQuit())
    {
        PcSaveFlush();
        /* Closed during gameplay: save the suspend point */
        if (sInMainLoop && gPcConfig.suspend && PcGameCanSuspend())
            PcSuspendSave();
        PcHostShutdown();
        exit(0);
    }
}

void PcRunMainLoopFrame(void)
{
    sInMainLoop = 1;
    PcRunFrame();
    sInMainLoop = 0;
}

int main(int argc, char** argv)
{
    (void)argc;
    (void)argv;

#if defined(__linux__)
    signal(SIGSEGV, PcCrashHandler);
    signal(SIGBUS, PcCrashHandler);
#endif

#ifndef PC_NO_SDL
    /* The headless runner keeps the defaults, so tests do not depend on a local mzm.ini */
    PcConfigLoad(PcHostBaseDir());
#endif
    PcWideInit();
    if (!PcHostInit())
        return 1;
#ifdef PC_HOST_3DS
    {
        uint32_t count = PcSoundFixPointers();

        LogPrintf("datos de sonido: %lu punteros ajustados", (unsigned long)count);
    }
#endif

    PcIoWrite16(IO_KEYINPUT, 0x3FF);
    PcSaveInit(PcHostBaseDir());
    PcSuspendInit(PcHostBaseDir());

    /* crt0 restarts agbmain whenever it returns (game reset) */
    while (1)
    {
        if (getenv("MZM_TRACE"))
            fprintf(stderr, "agbmain start\n");
        agbmain();
    }

    return 0;
}
