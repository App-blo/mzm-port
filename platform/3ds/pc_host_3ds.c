/*
 * 3DS host: the top screen shows the game (enlarged 1.5x by the GPU, or 1:1), the sound goes out
 * through the DSP (NDSP), touching the bottom screen opens the options menu.
 *
 * Files live in sdmc:/3ds/mzm/: mzm.ini, the save, the suspend point and log.txt.
 *
 * Controls: A or X = A, B or Y = B, L / R (and ZL / ZR), START, SELECT, d-pad or circle pad.
 * Touching the bottom screen opens the options menu (d-pad, A, B; touching again closes it).
 *
 * The CPU work per frame stays on core 0. Core 1 (the system core) only runs the log thread.
 * Sound: the game mixes its own DirectSound voices like on the GBA (pc_sound_engine.c, a few
 * hundred samples per frame), pc_audio.c adds the PSG channels at that same rate, and the frame
 * goes to one NDSP channel at the game's sample rate: the DSP resamples it and mixes the output.
 * No note starts an NDSP voice of its own (an effect start costs 10-15 ms on the old 3DS,
 * measured in RTS3DS), and no core mixes at the output rate.
 */
#include <3ds.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "pc_platform.h"
#include "log_3ds.h"
#include "gpu_3ds.h"
#include "bottom_3ds.h"
#include "pause_wide_3ds.h"
#include "pc_menu_view.h"

/* The game runs on the main thread: its stack grows past libctru's default of 32 KB */
u32 __stacksize__ = 256 * 1024;
/* Linear memory: the framebuffers and the sound buffers. The rest stays for the normal heap. */
u32 __ctru_linear_heap_size = 8 * 1024 * 1024;

#define TOP_W 400
#define TOP_H 240
#define BOTTOM_W 320
#define BOTTOM_H 240

/* Refresh rate of the 3DS screens: one game frame per refresh */
#define REFRESH_RATE 59.831

static aptHookCookie sAptCookie;
static int sQuit;
static uint16_t sSuppressedKeys;
/* L held on the pause screen's map (it opens the options once) */
static int sPauseLHeld;
/* X held: a new press enlarges the pause screen's map */
static int sPauseXHeld;
static uint32_t sFrameCount;

/* ---------------------------------------------------------------- System */

/*
 * Asks the system for part of core 1, where the log thread runs. It has to be asked again after
 * HOME or closing the lid: the system may give it back to zero (measured in RTS3DS).
 */
static Result PcRequestCore1(void)
{
    Result rc = APT_SetAppCpuTimeLimit(30);
    int i;

    /* In the CIA it fails right at start (0xD8E05BF4 on the 2DS): retry for about 200 ms */
    for (i = 0; R_FAILED(rc) && i < 20; i++)
    {
        svcSleepThread(10 * 1000 * 1000LL);
        rc = APT_SetAppCpuTimeLimit(30);
    }
    return rc;
}

static void PcAptHook(APT_HookType hook, void* param)
{
    (void)param;
    switch (hook)
    {
        case APTHOOK_ONSUSPEND:
            LOG("APT: suspendido (HOME)");
            break;
        case APTHOOK_ONRESTORE:
            LOG("APT: restaurado");
            PcRequestCore1();
            break;
        case APTHOOK_ONSLEEP:
            LOG("APT: reposo");
            break;
        case APTHOOK_ONWAKEUP:
            LOG("APT: despertar");
            PcRequestCore1();
            break;
        case APTHOOK_ONEXIT:
            LOG("APT: salida");
            break;
        default:
            break;
    }
}

static const char* PcModelName(u8 model)
{
    switch (model)
    {
        case CFG_MODEL_3DS: return "3DS";
        case CFG_MODEL_3DSXL: return "3DS XL";
        case CFG_MODEL_N3DS: return "New 3DS";
        case CFG_MODEL_2DS: return "2DS";
        case CFG_MODEL_N3DSXL: return "New 3DS XL";
        case CFG_MODEL_N2DSXL: return "New 2DS XL";
        default: return "desconocido";
    }
}

static void PcLogSystemInfo(void)
{
    u8 model = 0xFF;
    bool isNew = false;
    u32 memSize = osGetMemRegionSize(MEMREGION_APPLICATION);
    u32 memUsed = osGetMemRegionUsed(MEMREGION_APPLICATION);

    if (R_SUCCEEDED(cfguInit()))
    {
        CFGU_GetSystemModel(&model);
        cfguExit();
    }
    APT_CheckNew3DS(&isNew);

    LOG("Modelo: %s (New 3DS: %s)", PcModelName(model), isNew ? "sí" : "no");
    LOG("Modo de memoria: %lu", (unsigned long)osGetApplicationMemType());
    LOG("Memoria de la aplicación: %lu KB usados de %lu KB", (unsigned long)(memUsed / 1024),
        (unsigned long)(memSize / 1024));
    LOG("Heap lineal libre: %lu KB", (unsigned long)(linearSpaceFree() / 1024));
}

const char* PcHostBaseDir(void)
{
    static int sMade;

    if (!sMade)
    {
        sMade = 1;
        mkdir("sdmc:/3ds", 0777);
        mkdir("sdmc:/3ds/mzm", 0777);
    }
    return MZM_3DS_DIR;
}

int PcHostSystemLanguage(void)
{
    /* Asked once: it is read every frame, and each request to the CFG service costs ~2 ms */
    static int sLanguage;
    u8 language = CFG_LANGUAGE_EN;

    if (sLanguage != 0)
        return sLanguage;
    sLanguage = 1;
    if (R_SUCCEEDED(cfguInit()))
    {
        CFGU_GetSystemLanguage(&language);
        cfguExit();
    }

    /* Game: 1 = English, 2 = German, 3 = French, 4 = Italian, 5 = Spanish */
    switch (language)
    {
        case CFG_LANGUAGE_DE: sLanguage = 2; break;
        case CFG_LANGUAGE_FR: sLanguage = 3; break;
        case CFG_LANGUAGE_IT: sLanguage = 4; break;
        case CFG_LANGUAGE_ES: sLanguage = 5; break;
        default: sLanguage = 1; break;
    }
    return sLanguage;
}

void PcHostApplyConfig(void)
{
    /* Volume and widescreen are applied where they are used; the rest is for the PC */
}

void PcHostRequestQuit(void)
{
    sQuit = 1;
}

int PcHostShouldQuit(void)
{
    return sQuit;
}

/* The screen has one resolution */
int PcHostResolutionCount(void)
{
    return 1;
}

void PcHostGetResolution(int index, int* w, int* h)
{
    (void)index;
    *w = TOP_W;
    *h = TOP_H;
}

/* ---------------------------------------------------------------- Input */

/* GBA key -> 3DS buttons */
static const u32 sButtonMap[PC_KEY_COUNT] = {
    KEY_A | KEY_X,              /* A */
    KEY_B | KEY_Y,              /* B */
    KEY_SELECT,                 /* Select */
    KEY_START,                  /* Start */
    KEY_DRIGHT | KEY_CPAD_RIGHT,
    KEY_DLEFT | KEY_CPAD_LEFT,
    KEY_DUP | KEY_CPAD_UP,
    KEY_DDOWN | KEY_CPAD_DOWN,
    KEY_R | KEY_ZR,
    KEY_L | KEY_ZL,
};

static const char* const sButtonNames[PC_KEY_COUNT] = {
    "A / X", "B / Y", "SELECT", "START", "DERECHA", "IZQUIERDA", "ARRIBA", "ABAJO", "R", "L",
};

/* The controls are fixed: the menu shows the 3DS buttons of each GBA key */
void PcHostInputName(int device, int code, char* name, size_t size)
{
    int bit;

    (void)device;
    /* The configured codes are the PC's: name the key by its position in the controls instead */
    for (bit = 0; bit < PC_KEY_COUNT; bit++)
    {
        if (gPcConfig.keyBind[bit] == code || gPcConfig.padBind[bit] == code)
        {
            snprintf(name, size, "%s", sButtonNames[bit]);
            return;
        }
    }
    snprintf(name, size, "-");
}

static uint16_t PcReadKeys(u32 held)
{
    uint16_t keys = 0;
    int i;

    for (i = 0; i < PC_KEY_COUNT; i++)
        if (held & sButtonMap[i])
            keys |= 1 << i;

    /* A d-pad can not press both directions at once; the game does not expect it */
    if ((keys & (PC_KEY_LEFT | PC_KEY_RIGHT)) == (PC_KEY_LEFT | PC_KEY_RIGHT))
        keys &= ~(PC_KEY_LEFT | PC_KEY_RIGHT);
    if ((keys & (PC_KEY_UP | PC_KEY_DOWN)) == (PC_KEY_UP | PC_KEY_DOWN))
        keys &= ~(PC_KEY_UP | PC_KEY_DOWN);
    return keys;
}

/* ---------------------------------------------------------------- Video */

/*
 * The PPU writes each layer of the frame into its own GPU texture (pc_ppu.c), and gpu_3ds.c
 * stacks them on the GPU and draws the result on the top screen: enlarged and turned to the
 * screen's orientation. sFrame only receives what the CPU still draws itself: the debug
 * composition (MZM_FRAME_DUMP) and nothing else in normal play.
 */
#define FRAME_PITCH PC_FRAME_PITCH

extern int gPcPpuCpuCompose;

static PcPixel* sFrame;
/* System tick of the last frame shown, and the ticks of one screen refresh */
static u64 sLastPresent;
#define FRAME_TICKS ((u64)(SYSCLOCK_ARM11 / REFRESH_RATE))

static inline uint32_t PcFromRgb565(u16 c)
{
    uint32_t r = c >> 11, g = (c >> 5) & 0x3F, b = c & 0x1F;

    r = (r << 3) | (r >> 2);
    g = (g << 2) | (g >> 4);
    b = (b << 3) | (b >> 2);
    return 0xFF000000 | (b << 16) | (g << 8) | r;
}

#ifdef MZM_FRAME_DUMP
/* Debug: frame number to write at the next frame start, 0 = none */
static uint32_t sDumpPending;

/* Writes an ABGR8888 w x 160 image to sdmc:/3ds/mzm/<name> */
static void PcDumpBmp(const char* name, const uint32_t* pixels, int w)
{
    char path[64];
    uint8_t header[54] = { 'B', 'M' };
    uint32_t size = 54 + (uint32_t)w * GBA_SCREEN_H * 3;
    FILE* f;
    int x, y;

    snprintf(path, sizeof(path), MZM_3DS_DIR "%s", name);
    f = fopen(path, "wb");
    if (f == NULL)
        return;
    memcpy(&header[2], &size, 4);
    header[10] = 54;
    header[14] = 40;
    memcpy(&header[18], &w, 4);
    header[22] = GBA_SCREEN_H;
    header[26] = 1;
    header[28] = 24;
    fwrite(header, 1, 54, f);
    for (y = GBA_SCREEN_H - 1; y >= 0; y--)
    {
        for (x = 0; x < w; x++)
        {
            uint32_t c = pixels[y * w + x];
            uint8_t bgr[3] = { (uint8_t)(c >> 16), (uint8_t)(c >> 8), (uint8_t)c };
            fwrite(bgr, 1, 3, f);
        }
    }
    fclose(f);
}

/* The last frame as the CPU composed it and as the GPU did, to compare */
static void PcDumpFrames(uint32_t n, int w)
{
    static uint32_t pixels[PC_MAX_SCREEN_W * GBA_SCREEN_H];
    char name[32];
    int x, y;

    for (y = 0; y < GBA_SCREEN_H; y++)
        for (x = 0; x < w; x++)
            pixels[y * w + x] = PcFromRgb565(sFrame[y * FRAME_PITCH + x]);
    snprintf(name, sizeof(name), "frame_%lu_cpu.bmp", (unsigned long)n);
    PcDumpBmp(name, pixels, w);

    PcGpuReadFrame(pixels, w);
    snprintf(name, sizeof(name), "frame_%lu_gpu.bmp", (unsigned long)n);
    PcDumpBmp(name, pixels, w);
}
#endif

PcPixel* PcHostFrameBuffer(void)
{
    return sFrame;
}

void PcHostFrameStart(void)
{
    /* Nothing to wait for: the GPU reads the other layer set (gpu_3ds.c) */
#ifdef MZM_FRAME_DUMP
    /* The CPU frame still holds the last frame; the GPU must have finished it */
    if (sDumpPending != 0)
    {
        PcGpuFrameStart();
        PcDumpFrames(sDumpPending, gPcScreenW);
        sDumpPending = 0;
    }
#endif
}

static int PcVideoInit(void)
{
    sFrame = (PcPixel*)malloc(FRAME_PITCH * GBA_SCREEN_H * sizeof(PcPixel));
    if (sFrame == NULL)
        return 0;
    memset(sFrame, 0, FRAME_PITCH * GBA_SCREEN_H * sizeof(PcPixel));
#ifdef MZM_FRAME_DUMP
    gPcPpuCpuCompose = 1;
#endif
    return PcGpuInit();
}

static void PcVideoExit(void)
{
    PcGpuExit();
    free(sFrame);
}

static float PcScale(void)
{
    return gPcConfig.scale ? 1.5f : 1.0f;
}

#ifdef MZM_PROF_PPU
/* What a part of the frame costs while a menu is open, logged when it closes */
struct PcCost {
    u64 total, max;
    u32 frames, slow;
};

static void PcCostAdd(struct PcCost* cost, u64 ticks)
{
    cost->total += ticks;
    cost->frames++;
    if (ticks > cost->max)
        cost->max = ticks;
    if (ticks > FRAME_TICKS / 2)
        cost->slow++;
}

static void PcCostLog(const char* what, const struct PcCost* cost)
{
    double ms = 1000.0 / SYSCLOCK_ARM11;

    if (cost->frames != 0)
        LOG("%s: %lu cuadros, media %.2f ms, peor %.2f ms, %lu de más de 8 ms", what, (unsigned long)cost->frames,
            (double)cost->total * ms / cost->frames, (double)cost->max * ms, (unsigned long)cost->slow);
}
#endif

/*
 * Composes and shows the frame (gPcScreenW x 160) centered on the top screen. It waits for the
 * screen's refresh only when the frame came early: C3D_FRAME_SYNCDRAW would always wait for the
 * next one, up to 16.7 ms more on a late frame.
 */
static void PcShowFrame(void)
{
    if (svcGetSystemTick() - sLastPresent < FRAME_TICKS)
        gspWaitForVBlank();
    sLastPresent = svcGetSystemTick();
    PcProfMark("espera vblank");

#ifdef MZM_PROF_PPU
    {
        static struct PcCost sPauseCost;
        u64 t0 = svcGetSystemTick();

        PcBottomFrame(sFrameCount);
        if (PcGameBottomMode() == 2 && PcGamePauseWide())
            PcCostAdd(&sPauseCost, svcGetSystemTick() - t0);
        else if (sPauseCost.frames != 0)
        {
            PcCostLog("mapa de la pausa", &sPauseCost);
            memset(&sPauseCost, 0, sizeof(sPauseCost));
        }
    }
#else
    PcBottomFrame(sFrameCount);
#endif
    PcGpuCompose(gPcScreenW, PcScale(), gPcConfig.filter != PC_FILTER_NONE);
#ifdef MZM_FRAME_DUMP
    if (sFrameCount % 150 == 0 && sFrameCount != 0)
        sDumpPending = sFrameCount;
#endif
    PcProfMark("dibujo");
}

static void PcClearBottom(void)
{
    int i;

    /* Both buffers, so swapping never shows garbage */
    for (i = 0; i < 2; i++)
    {
        u16* fb = (u16*)gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, NULL, NULL);

        memset(fb, 0, BOTTOM_W * BOTTOM_H * sizeof(u16));
        gfxFlushBuffers();
        gfxSwapBuffers();
    }
}

/* ---------------------------------------------------------------- Sound (NDSP) */

#define AUDIO_CHANNEL 0
#define AUDIO_BUFS 8
#define AUDIO_MAX_FRAMES 1024
/* More than this many frames waiting: the DSP fell behind, drop the new one (latency) */
#define AUDIO_MAX_QUEUED 6
/*
 * Frames of sound kept waiting for the DSP (~50 ms): a slow frame (a door: ~33 ms) doesn't run
 * it dry. The game never makes up a lost frame, so the DSP plays a hair slower or faster (0.5%,
 * not audible) until the margin is back, instead of running dry and pausing (a pop).
 */
#define AUDIO_TARGET_QUEUED 3
#define AUDIO_RATE_PERIOD 30

static int sAudioOk;
static ndspWaveBuf sWaveBufs[AUDIO_BUFS];
static int16_t* sAudioMem;
static int sNextBuf;
static float sAudioRate;
static uint32_t sAudioUnderruns;
static uint32_t sAudioDropped;
static int sAudioLevelSum, sAudioLevelFrames;
static float sAudioRateFactor = 1.0f;

static void PcAudioInit(void)
{
    float mix[12] = { 1.0f, 1.0f };
    Result rc = ndspInit();
    int i;

    if (R_FAILED(rc))
    {
        /* Missing sdmc:/3ds/dspfirm.cdc (dumped with DSP1) */
        LOG("NDSP: no se pudo iniciar (0x%08lx): sin sonido. Falta sdmc:/3ds/dspfirm.cdc?", (unsigned long)rc);
        return;
    }

    sAudioMem = (int16_t*)linearAlloc(AUDIO_BUFS * AUDIO_MAX_FRAMES * 2 * sizeof(int16_t));
    if (sAudioMem == NULL)
    {
        LOG("NDSP: sin memoria lineal para el sonido");
        ndspExit();
        return;
    }

    ndspSetOutputMode(NDSP_OUTPUT_STEREO);
    ndspChnReset(AUDIO_CHANNEL);
    ndspChnSetInterp(AUDIO_CHANNEL, NDSP_INTERP_LINEAR);
    ndspChnSetFormat(AUDIO_CHANNEL, NDSP_FORMAT_STEREO_PCM16);
    ndspChnSetMix(AUDIO_CHANNEL, mix);

    memset(sWaveBufs, 0, sizeof(sWaveBufs));
    for (i = 0; i < AUDIO_BUFS; i++)
    {
        sWaveBufs[i].data_vaddr = &sAudioMem[i * AUDIO_MAX_FRAMES * 2];
        sWaveBufs[i].status = NDSP_WBUF_DONE;
    }
    sAudioOk = 1;
    LOG("NDSP: listo");
}

static int PcAudioQueued(void)
{
    int queued = 0;
    int i;

    for (i = 0; i < AUDIO_BUFS; i++)
        if (sWaveBufs[i].status == NDSP_WBUF_QUEUED || sWaveBufs[i].status == NDSP_WBUF_PLAYING)
            queued++;
    return queued;
}

static void PcAudioAdd(const int16_t* samples, int frames)
{
    ndspWaveBuf* buf = &sWaveBufs[sNextBuf];

    if (buf->status == NDSP_WBUF_QUEUED || buf->status == NDSP_WBUF_PLAYING)
    {
        sAudioDropped++;
        return;
    }

    if (samples != NULL)
        memcpy(buf->data_pcm16, samples, (size_t)frames * 2 * sizeof(int16_t));
    else
        memset(buf->data_pcm16, 0, (size_t)frames * 2 * sizeof(int16_t));
    /* The kernel call itself: DSP_FlushDataCache asks the DSP service to make it (a round trip) */
    if (R_FAILED(svcFlushProcessDataCache(CUR_PROCESS_HANDLE, (u32)buf->data_pcm16, (u32)frames * 2 * sizeof(int16_t))))
        DSP_FlushDataCache(buf->data_pcm16, (u32)frames * 2 * sizeof(int16_t));
    buf->nsamples = (u32)frames;
    ndspChnWaveBufAdd(AUDIO_CHANNEL, buf);
    sNextBuf = (sNextBuf + 1) % AUDIO_BUFS;
}

/*
 * One frame of sound at the game's sample rate (frames samples per frame). The rate follows the
 * screen's refresh, so the DSP plays exactly what the game makes.
 */
void PcHostQueueAudio(const int16_t* samples, int frames)
{
    float rate;
    int queued;

    if (!sAudioOk || frames <= 0 || frames > AUDIO_MAX_FRAMES)
        return;

    rate = (float)(frames * REFRESH_RATE);
    if (fabsf(rate - sAudioRate) > 1.0f)
    {
        sAudioRate = rate;
        ndspChnSetRate(AUDIO_CHANNEL, rate * sAudioRateFactor);
        LOG("NDSP: %d muestras por cuadro, %.0f Hz", frames, (double)rate);
    }

    queued = PcAudioQueued();
    if (queued >= AUDIO_MAX_QUEUED)
    {
        sAudioDropped++;
        return;
    }
    /* Ran dry (start, the menu, a very slow frame): silent frames up to the margin */
    if (queued == 0)
    {
        int i;

        if (sFrameCount > 0)
            sAudioUnderruns++;
        for (i = 1; i < AUDIO_TARGET_QUEUED; i++)
            PcAudioAdd(NULL, frames);
        queued = AUDIO_TARGET_QUEUED - 1;
    }
    PcAudioAdd(samples, frames);

    /* The margin, averaged over half a second, steers the DSP's rate */
    sAudioLevelSum += queued + 1;
    if (++sAudioLevelFrames >= AUDIO_RATE_PERIOD)
    {
        float level = (float)sAudioLevelSum / (float)sAudioLevelFrames;
        float factor = level < AUDIO_TARGET_QUEUED - 0.5f ? 0.995f :
            level > AUDIO_TARGET_QUEUED + 0.5f ? 1.005f : 1.0f;

        if (factor != sAudioRateFactor)
        {
            sAudioRateFactor = factor;
            ndspChnSetRate(AUDIO_CHANNEL, sAudioRate * factor);
        }
        sAudioLevelSum = sAudioLevelFrames = 0;
    }
}

/*
 * The PSG and FIFO mix of each frame (pc_audio.c) runs on core 1, while core 0 goes on with
 * the next frame. Only one mix is in flight: PcHostAudioWait waits for it before the next.
 */
#define AUDIO_STACK (16 * 1024)
static Thread sMixThread;
static LightEvent sMixGo, sMixDone;
static void (*volatile sMixJob)(void);
static volatile int sMixQuit;
static int sMixBusy;
#ifdef MZM_PROF_PPU
static volatile u64 sMixTicks;
static u64 sMixWaitTicks;
static u32 sMixWaits;
#endif

static void PcMixThread(void* arg)
{
    (void)arg;
    for (;;)
    {
        LightEvent_Wait(&sMixGo);
        if (sMixQuit)
            break;
#ifdef MZM_PROF_PPU
        {
            u64 t0 = svcGetSystemTick();

            sMixJob();
            sMixTicks += svcGetSystemTick() - t0;
        }
#else
        sMixJob();
#endif
        LightEvent_Signal(&sMixDone);
    }
}

static void PcMixInit(void)
{
    s32 prio = MZM_PRIO_MAIN;

    LightEvent_Init(&sMixGo, RESET_ONESHOT);
    LightEvent_Init(&sMixDone, RESET_ONESHOT);
    /* Ahead of the log thread, which shares core 1 */
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    sMixThread = threadCreate(PcMixThread, NULL, AUDIO_STACK, prio + 1, 1, true);
    if (sMixThread == NULL)
        LOG("audio: sin hilo en el núcleo 1, la mezcla va en el principal");
    else
        LOG("audio: mezcla en el núcleo 1");
}

static void PcMixExit(void)
{
    if (sMixThread == NULL)
        return;
    PcHostAudioWait();
    sMixQuit = 1;
    LightEvent_Signal(&sMixGo);
    threadJoin(sMixThread, U64_MAX);
    sMixThread = NULL;
}

void PcHostAudioStart(void (*mix)(void))
{
    if (sMixThread == NULL)
    {
        mix();
        return;
    }
    sMixJob = mix;
    sMixBusy = 1;
    LightEvent_Signal(&sMixGo);
}

void PcHostAudioWait(void)
{
    if (!sMixBusy)
        return;
#ifdef MZM_PROF_PPU
    if (!LightEvent_TryWait(&sMixDone))
    {
        u64 t0 = svcGetSystemTick();

        LightEvent_Wait(&sMixDone);
        sMixWaitTicks += svcGetSystemTick() - t0;
        sMixWaits++;
    }
#else
    LightEvent_Wait(&sMixDone);
#endif
    sMixBusy = 0;
}

/*
 * Background jobs: the save file goes to the SD from here, so the 200 ms the SD takes no longer
 * stop the game. Core 0 like the main thread, but below it: it runs while the main thread waits.
 */
#define BACKGROUND_STACK (32 * 1024)
#define BACKGROUND_PRIO  0x38
static Thread sBgThread;
static LightEvent sBgGo, sBgDone;
static void (*volatile sBgJob)(void);
static volatile int sBgQuit;
static int sBgBusy;

static void PcBackgroundThread(void* arg)
{
    (void)arg;
    for (;;)
    {
        LightEvent_Wait(&sBgGo);
        if (sBgQuit)
            break;
        {
            u64 t0 = svcGetSystemTick();

            sBgJob();
            LOG("guardado en segundo plano: %.1f ms", (double)(svcGetSystemTick() - t0) * 1000.0 / SYSCLOCK_ARM11);
        }
        LightEvent_Signal(&sBgDone);
    }
}

static void PcBackgroundInit(void)
{
    LightEvent_Init(&sBgGo, RESET_ONESHOT);
    LightEvent_Init(&sBgDone, RESET_ONESHOT);
    sBgThread = threadCreate(PcBackgroundThread, NULL, BACKGROUND_STACK, BACKGROUND_PRIO, 0, true);
    if (sBgThread == NULL)
        LOG("guardado: sin hilo aparte, se escribe en el principal");
}

static void PcBackgroundExit(void)
{
    if (sBgThread == NULL)
        return;
    PcHostBackgroundWait();
    sBgQuit = 1;
    LightEvent_Signal(&sBgGo);
    threadJoin(sBgThread, U64_MAX);
    sBgThread = NULL;
}

void PcHostBackgroundStart(void (*job)(void))
{
    if (sBgThread == NULL)
    {
        job();
        return;
    }
    PcHostBackgroundWait();
    sBgJob = job;
    sBgBusy = 1;
    LightEvent_Signal(&sBgGo);
}

int PcHostBackgroundBusy(void)
{
    if (sBgBusy && LightEvent_TryWait(&sBgDone))
        sBgBusy = 0;
    return sBgBusy;
}

void PcHostBackgroundWait(void)
{
    if (!sBgBusy)
        return;
    LightEvent_Wait(&sBgDone);
    sBgBusy = 0;
}

/* ---------------------------------------------------------------- Menu */

/* The options menu, drawn at the bottom screen's size */
#define MENU_W 320
#define MENU_H 240
#define MENU_ROWS 9
static uint32_t sMenuFrame[MENU_W * MENU_H];

/* Runs the options menu until it closes; the game stays paused meanwhile */
static void PcRunMenu(void)
{
    int first = 1, y0, y1;
#ifdef MZM_PROF_PPU
    struct PcCost cost;
    u64 opening = 0, last = 0;
#endif

    if (!PcMenuIsOpen())
        PcMenuOpen();
    LOG("menú abierto");
#ifdef MZM_PROF_PPU
    memset(&cost, 0, sizeof(cost));
#endif

    while (PcMenuIsOpen() && !sQuit)
    {
        u32 down;
#ifdef MZM_PROF_PPU
        u64 work = svcGetSystemTick();
#endif

        if (!aptMainLoop())
        {
            sQuit = 1;
            break;
        }
        hidScanInput();
        down = hidKeysDownRepeat();

        /* The controls are fixed on the 3DS: a control waiting for a button is cancelled */
        if (PcMenuIsWaitingBind())
            PcMenuBind(PC_INPUT_GAMEPAD, -1);

        if (down & (KEY_DUP | KEY_CPAD_UP)) PcMenuInput(PC_MENU_UP);
        if (down & (KEY_DDOWN | KEY_CPAD_DOWN)) PcMenuInput(PC_MENU_DOWN);
        if (down & (KEY_DLEFT | KEY_CPAD_LEFT)) PcMenuInput(PC_MENU_LEFT);
        if (down & (KEY_DRIGHT | KEY_CPAD_RIGHT)) PcMenuInput(PC_MENU_RIGHT);
        if (down & KEY_A) PcMenuInput(PC_MENU_ACCEPT);
        /* A new touch closes it; the touch that opened it, still held, does not repeat */
        if ((down & KEY_B) || (hidKeysDown() & KEY_TOUCH)) PcMenuInput(PC_MENU_BACK);

        /* The menu in the pause screen's style, over the whole bottom screen */
        {
            struct PcMenuView view;

            PcMenuGetView(&view, MENU_ROWS);
            PcMenuSkinDraw(sMenuFrame, MENU_W, MENU_H, &view, first, &y0, &y1);
            first = 0;
        }
#ifdef MZM_PROF_PPU
        work = svcGetSystemTick() - work;
#endif
        gspWaitForVBlank();
#ifdef MZM_PROF_PPU
        {
            u64 t0 = svcGetSystemTick();

            PcGpuShowMenu(sMenuFrame, y0, y1, PcScale(), gPcConfig.filter != PC_FILTER_NONE);
            last = work + svcGetSystemTick() - t0;
            if (cost.frames == 0)
                opening = last;
            PcCostAdd(&cost, last);
        }
#else
        PcGpuShowMenu(sMenuFrame, y0, y1, PcScale(), gPcConfig.filter != PC_FILTER_NONE);
#endif
    }

    LOG("menú cerrado");
#ifdef MZM_PROF_PPU
    PcCostLog("menú de opciones", &cost);
    LOG("menú de opciones: abrir %.2f ms, cerrar %.2f ms", (double)opening * 1000.0 / SYSCLOCK_ARM11,
        (double)last * 1000.0 / SYSCLOCK_ARM11);
#endif
    /* The menu used the pause screen's texture */
    PcPauseWideReset();
    /* Whatever closed the menu may still be held: keep it from reaching the game */
    hidScanInput();
    sSuppressedKeys = PcReadKeys(hidKeysHeld());
}

/* ---------------------------------------------------------------- Memory benchmark */

#define BENCH_BARRIER() __asm__ volatile("" ::: "memory")

static double PcBenchMs(u64 t0)
{
    return (double)(svcGetSystemTick() - t0) * 1000.0 / SYSCLOCK_ARM11;
}

/*
 * Measures, once at start, what the PPU's work costs on this console's memory: stores into
 * linear memory (where the layers go) and into the normal heap, block copies, reads. The sizes
 * are those of one frame's BG layers (4 x 512 x 160 pixels).
 */
static void PcMemBench(void)
{
    const size_t n = 4 * 512 * 160;
    uint16_t* lin = (uint16_t*)linearAlloc(n * 2);
    uint16_t* heap = (uint16_t*)malloc(n * 2);
    uint16_t small[512];
    volatile uint32_t sink = 0;
    uint32_t sum = 0;
    size_t i;
    int k;
    u64 t;

    if (lin == NULL || heap == NULL)
    {
        LOG("prueba de memoria: sin memoria");
        linearFree(lin);
        free(heap);
        return;
    }
    memset(lin, 1, n * 2);
    memset(heap, 1, n * 2);

    t = svcGetSystemTick();
    for (i = 0; i < n; i++)
        lin[i] = (uint16_t)i;
    BENCH_BARRIER();
    LOG("memoria: strh a lineal %.2f ms (%u KB)", PcBenchMs(t), (unsigned)(n * 2 / 1024));

    t = svcGetSystemTick();
    for (i = 0; i < n; i++)
        heap[i] = (uint16_t)i;
    BENCH_BARRIER();
    LOG("memoria: strh al heap %.2f ms", PcBenchMs(t));

    t = svcGetSystemTick();
    for (i = 0; i < n / 2; i++)
        ((uint32_t*)lin)[i] = (uint32_t)i;
    BENCH_BARRIER();
    LOG("memoria: str de 32 bits a lineal %.2f ms", PcBenchMs(t));

    t = svcGetSystemTick();
    memcpy(lin, heap, n * 2);
    BENCH_BARRIER();
    LOG("memoria: memcpy heap -> lineal %.2f ms", PcBenchMs(t));

    /* The same number of stores into a line that stays in the cache, copied out per line */
    t = svcGetSystemTick();
    for (k = 0; k < (int)(n / 512); k++)
    {
        for (i = 0; i < 512; i++)
            small[i] = (uint16_t)(i + k);
        BENCH_BARRIER();
        memcpy(lin + (size_t)k * 512, small, sizeof(small));
    }
    BENCH_BARRIER();
    LOG("memoria: strh a una linea en cache + memcpy a lineal %.2f ms", PcBenchMs(t));

    t = svcGetSystemTick();
    for (i = 0; i < n / 2; i++)
        sum += ((const uint32_t*)heap)[i];
    BENCH_BARRIER();
    LOG("memoria: lectura secuencial %.2f ms", PcBenchMs(t));

    /* One read per 32-byte line, jumping around 96 KB (like the tiles in VRAM): latency */
    t = svcGetSystemTick();
    for (k = 0; k < 4; k++)
        for (i = 0; i < 96 * 1024 / 32; i++)
            sum += heap[((i * 2654435761u) % (96 * 1024 / 32)) * 16 + (size_t)k * 49152];
    BENCH_BARRIER();
    LOG("memoria: %u lecturas dispersas %.2f ms", (unsigned)(4 * 96 * 1024 / 32), PcBenchMs(t));

    sink = sum;
    (void)sink;
    linearFree(lin);
    free(heap);
}

/* ---------------------------------------------------------------- Frame */

uint16_t PcHostPresent(const PcPixel* frame)
{
    uint16_t keys;
    u32 down;

    (void)frame; /* sFrame */
    PcShowFrame();

    if (!aptMainLoop())
    {
        sQuit = 1;
        return 0;
    }

    hidScanInput();
    down = hidKeysDown();
    if (down & KEY_TOUCH)
    {
        touchPosition touch;

        hidTouchRead(&touch);
        if (PcBottomTouch(touch.px, touch.py))
            PcMenuOpen();
    }
#ifdef MZM_TEST_MENU
    /* Test builds: the options open by themselves once the demos run */
    if (sFrameCount == 4800)
        PcMenuOpen();
#endif
    if (PcMenuIsOpen())
        PcRunMenu();

    /* While the game starts, a wait does not show */
    if (sFrameCount == 0)
    {
        PcMenuSkinPrepare();
        PcBottomPrepare();
    }

    keys = PcReadKeys(hidKeysHeld());
    sSuppressedKeys &= keys;
    keys = PcBottomKeys(keys);
    if (PcGameBottomMode() == 2 && PcGamePauseWide() && !PcMenuIsOpen())
    {
        touchPosition touch;
        int touching = (hidKeysHeld() & KEY_TOUCH) != 0;

        if (touching)
            hidTouchRead(&touch);
        /* X enlarges the map; it is the game's A otherwise, not pressed until X is released */
        if (hidKeysHeld() & KEY_X)
        {
            if (!sPauseXHeld)
                PcPauseWideZoom();
            if (!(hidKeysHeld() & KEY_A))
            {
                keys &= ~0x0001;
                sSuppressedKeys |= 0x0001;
            }
        }
        keys = PcPauseWideTouch(keys, touching, touching ? touch.px : 0, touching ? touch.py : 0);
    }
    else
        PcPauseWideTouchReset();
    sPauseXHeld = (hidKeysHeld() & KEY_X) != 0;

    /* On the pause screen's map, L opens the options in place of the game's easy sleep (the
       console sleeps by itself with the lid closed) */
    if (PcGamePauseOnMap() && !PcMenuIsOpen())
    {
        if ((keys & 0x0200) && !sPauseLHeld)
            PcMenuOpen();
        sPauseLHeld = (keys & 0x0200) != 0;
        keys &= ~0x0200;
    }
    else
        sPauseLHeld = (keys & 0x0200) != 0;
    keys = PcMenuGameKeys(keys);
#ifdef MZM_TEST_PAUSE
    /* Test builds: A through the title and the file select, then START to pause (GBA key bits) */
    if (sFrameCount >= 300 && sFrameCount < 1800 && sFrameCount % 40 < 3)
        keys |= 0x0001;
    if (sFrameCount >= 2400 && sFrameCount < 2403)
        keys |= 0x0008;
#endif

    sFrameCount++;
#ifdef MZM_PROF_PPU
    if (sFrameCount % 300 == 0)
    {
        extern uint32_t gPcStatBgLines, gPcStatBgRows, gPcStatPalRebuilds, gPcStatEventLines;

        LOG("fondos por cuadro: %lu bloques, %lu filas dibujadas; %lu cambios de paleta en 300 cuadros",
            (unsigned long)(gPcStatBgLines / 300), (unsigned long)(gPcStatBgRows / 300),
            (unsigned long)gPcStatPalRebuilds);
        LOG("lineas con interrupciones o DMA por cuadro: %lu", (unsigned long)(gPcStatEventLines / 300));
        {
            extern uint32_t gPcStatIoDma, gPcStatIoDmaLast;

            if (gPcStatIoDma != 0)
                LOG("DMA solo a registros: %lu por cuadro (la última a 0x%03lX, %lu unidades)",
                    (unsigned long)(gPcStatIoDma / 300), (unsigned long)(gPcStatIoDmaLast & 0xFFFF),
                    (unsigned long)(gPcStatIoDmaLast >> 16));
            gPcStatIoDma = 0;
        }
        gPcStatBgLines = gPcStatBgRows = gPcStatPalRebuilds = gPcStatEventLines = 0;
        {
            extern uint32_t gPcStatMapCells, gPcStatVramUnmarked, gPcStatMapRows;

            LOG("mapas: %lu filas revisadas una por una por cuadro", (unsigned long)(gPcStatMapRows / 300));
            gPcStatMapRows = 0;
            {
                extern uint32_t gPcStatObjDecoded, gPcStatObjDrawn, gPcStatObjCpuFrames;

                LOG("sprites en la GPU: %lu por cuadro, %lu imágenes decodificadas en 300 cuadros; %lu cuadros en la CPU",
                    (unsigned long)(gPcStatObjDrawn / 300), (unsigned long)gPcStatObjDecoded,
                    (unsigned long)gPcStatObjCpuFrames);
                gPcStatObjDecoded = gPcStatObjDrawn = gPcStatObjCpuFrames = 0;
            }

            LOG("mapas: %lu celdas redibujadas por cuadro; %lu bloques de VRAM sin marcar en 300 cuadros",
                (unsigned long)(gPcStatMapCells / 300), (unsigned long)gPcStatVramUnmarked);
            gPcStatMapCells = gPcStatVramUnmarked = 0;
        }
        LOG("audio en el núcleo 1: %.2f ms por cuadro; el principal esperó %lu veces, %.2f ms en total",
            (double)sMixTicks * 1000.0 / SYSCLOCK_ARM11 / 300, (unsigned long)sMixWaits,
            (double)sMixWaitTicks * 1000.0 / SYSCLOCK_ARM11);
        sMixTicks = sMixWaitTicks = 0;
        sMixWaits = 0;
    }
#endif
    if (sFrameCount % 300 == 0 && (sAudioUnderruns || sAudioDropped || sAudioRateFactor != 1.0f))
    {
        LOG("NDSP: %lu veces sin datos, %lu cuadros descartados; ritmo %.3f", (unsigned long)sAudioUnderruns,
            (unsigned long)sAudioDropped, (double)sAudioRateFactor);
        sAudioUnderruns = sAudioDropped = 0;
    }
    return keys & ~sSuppressedKeys;
}

int PcHostInit(void)
{
    Result core1;

    svcSetThreadPriority(CUR_THREAD_HANDLE, MZM_PRIO_MAIN);
    /* 804 MHz and the L2 cache on the New 3DS; nothing on the 2DS */
    osSetSpeedupEnable(true);

    gfxInit(GSP_RGB565_OES, GSP_RGB565_OES, false);
    gfxSetDoubleBuffering(GFX_TOP, true);
    gfxSetDoubleBuffering(GFX_BOTTOM, true);
    PcClearBottom();
    /* Energy, ammo and the map are on the bottom screen (bottom_3ds.c) */
    gPcHudElsewhere = 1;
    if (!PcVideoInit())
    {
        gfxExit();
        return 0;
    }

    /* Core 1 before the log: the log thread runs there */
    core1 = PcRequestCore1();
    LogInit();
    LOG("Metroid Zero Mission 3DS: arranque");
    if (R_FAILED(core1))
        LOG("APT_SetAppCpuTimeLimit(30) falló: 0x%08lx", (unsigned long)core1);
    PcLogSystemInfo();
    {
        /* Cost of a profile mark (svcGetSystemTick is a kernel call) */
        u64 t0 = svcGetSystemTick();
        int i;

        for (i = 0; i < 1000; i++)
            svcGetSystemTick();
        LOG("svcGetSystemTick: %.2f us por llamada",
            (double)(svcGetSystemTick() - t0) * 1000.0 / SYSCLOCK_ARM11);
    }
    LOG("Pantalla: %dx%d (pantalla ancha: %d píxeles por lado), %s", gPcScreenW, GBA_SCREEN_H, (int)gPcWideMargin,
        gPcConfig.scale ? "ampliada x1.5" : "1:1");

#ifdef MZM_PROF_PPU
    PcMemBench();
#endif
    aptHook(&sAptCookie, PcAptHook, NULL);
    /* Menu: hold a direction to repeat it */
    hidSetRepeatParameters(20, 5);
    PcAudioInit();
    PcMixInit();
    PcBackgroundInit();
    return 1;
}

void PcHostShutdown(void)
{
    LOG("salida tras %lu cuadros", (unsigned long)sFrameCount);
    PcBackgroundExit();
    PcMixExit();
    if (sAudioOk)
    {
        ndspChnWaveBufClear(AUDIO_CHANNEL);
        ndspExit();
        linearFree(sAudioMem);
    }
    aptUnhook(&sAptCookie);
    LogExit();
    PcVideoExit();
    gfxExit();
}
