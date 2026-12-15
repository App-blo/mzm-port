#ifndef PC_PLATFORM_H
#define PC_PLATFORM_H

/*
 * Shared declarations for the PC platform layer.
 * This header must not include the game's headers (they redefine NULL and friends).
 */

#include <stdint.h>
#include <stddef.h>

/* ---- GBA memory regions (see include/gba/memory.h) ---- */
#define PC_EWRAM_SIZE  0x40000
#define PC_IWRAM_SIZE  0x8000
#define PC_IO_SIZE     0x400
#define PC_PALRAM_SIZE 0x400
#define PC_VRAM_SIZE   0x18000
#define PC_OAM_SIZE    0x400
#define PC_SRAM_SIZE   0x10000

extern uint8_t gPcEwram[PC_EWRAM_SIZE];
extern uint8_t gPcIwram[PC_IWRAM_SIZE];
extern uint8_t gPcIo[PC_IO_SIZE];
extern uint8_t gPcPalram[PC_PALRAM_SIZE];
extern uint8_t gPcVram[PC_VRAM_SIZE];
/*
 * VRAM written since the PPU last looked, one bit per 32 bytes (a 4bpp tile). DMA, the BIOS
 * copies and the decompressor mark what they write; game code that writes VRAM through a pointer
 * does not (the 3DS PPU compares the tilemaps itself and checks the rest a slice per frame).
 */
#define PC_VRAM_DIRTY_WORDS (PC_VRAM_SIZE / 32 / 32)
extern uint32_t gPcVramDirty[PC_VRAM_DIRTY_WORDS];
void PcVramTouch(const volatile void* dst, unsigned int bytes);
void PcVramTouchAll(void);
extern uint8_t gPcOam[PC_OAM_SIZE];
extern uint8_t gPcSram[PC_SRAM_SIZE];

/* ---- IO register helpers ---- */
static inline uint16_t PcIoRead16(uint32_t offset) { return *(uint16_t*)(gPcIo + offset); }
static inline uint32_t PcIoRead32(uint32_t offset) { return *(uint32_t*)(gPcIo + offset); }
static inline void PcIoWrite16(uint32_t offset, uint16_t value) { *(uint16_t*)(gPcIo + offset) = value; }

/*
 * memcmp(a, b, size) == 0 for 4-aligned buffers whose size is a multiple of 4, a word at a time
 * (newlib's memcmp on the 3DS goes byte by byte)
 */
static inline int PcSame32(const void* a, const void* b, unsigned size)
{
    const uint32_t* pa = (const uint32_t*)a;
    const uint32_t* pb = (const uint32_t*)b;
    const uint32_t* end = pa + size / 4;

    for (; pa < end; pa += 4, pb += 4)
    {
        if ((pa[0] ^ pb[0]) | (pa[1] ^ pb[1]) | (pa[2] ^ pb[2]) | (pa[3] ^ pb[3]))
            return 0;
    }
    return 1;
}

#define IO_DISPCNT   0x000
#define IO_DISPSTAT  0x004
#define IO_VCOUNT    0x006
#define IO_BG0CNT    0x008
#define IO_BG0HOFS   0x010
#define IO_BG0VOFS   0x012
#define IO_BG2PA     0x020
#define IO_BG2X      0x028
#define IO_BG2Y      0x02C
#define IO_BG3PA     0x030
#define IO_BG3X      0x038
#define IO_BG3Y      0x03C
#define IO_WIN0H     0x040
#define IO_WIN1H     0x042
#define IO_WIN0V     0x044
#define IO_WIN1V     0x046
#define IO_WININ     0x048
#define IO_WINOUT    0x04A
#define IO_MOSAIC    0x04C
#define IO_BLDCNT    0x050
#define IO_BLDALPHA  0x052
#define IO_BLDY      0x054
#define IO_DMA0      0x0B0
#define IO_KEYINPUT  0x130
#define IO_IE        0x200
#define IO_IF        0x202
#define IO_IME       0x208

#define GBA_SCREEN_W 240
#define GBA_SCREEN_H 160

/* ---- Widescreen (pc_main.c) ---- */
/* Widest output line the renderer supports */
#define PC_MAX_SCREEN_W 400
/* 3DS, image enlarged 1.5x: 264 pixels wide (12 per side) fill the 400 of the top screen */
#define PC_3DS_SCALED_MARGIN 12
/* Output width: 240 plus the configured margin on both sides */
extern int gPcScreenW;
/* Configured margin on each side, in pixels (0 = widescreen off) */
extern int32_t gPcWideMargin;
/* Whether the margins are drawn this frame (gameplay only) */
extern int gPcWideActive;
/* Visible horizontal range in screen pixels (x = 0 is the GBA screen's left edge) */
extern int gPcWideClipLeft;
extern int gPcWideClipRight;
/* The first OAM slots belong to the HUD, which stays visible past those limits */
extern int32_t gPcHudOamCount;
/* The HUD is shown elsewhere (the 3DS bottom screen): the game draws none on the frame */
extern int32_t gPcHudElsewhere;

/* GBA key bits (active low in KEYINPUT) */
#define PC_KEY_A      (1 << 0)
#define PC_KEY_B      (1 << 1)
#define PC_KEY_SELECT (1 << 2)
#define PC_KEY_START  (1 << 3)
#define PC_KEY_RIGHT  (1 << 4)
#define PC_KEY_LEFT   (1 << 5)
#define PC_KEY_UP     (1 << 6)
#define PC_KEY_DOWN   (1 << 7)
#define PC_KEY_R      (1 << 8)
#define PC_KEY_L      (1 << 9)
#define PC_KEY_COUNT  10

/* Gamepad inputs: SDL game controller buttons, plus the two triggers */
#define PC_PAD_TRIGGER_LEFT  100
#define PC_PAD_TRIGGER_RIGHT 101

/* Input devices, for the controls */
enum PcInputDevice {
    PC_INPUT_KEYBOARD,
    PC_INPUT_GAMEPAD,
};

/* ---- DMA (pc_dma.c) ---- */
void PcDmaSet(int channel, const volatile void* src, volatile void* dst, unsigned int cnt);
void PcDmaOnVBlank(void);
void PcDmaOnHBlank(void);

/* ---- PPU (pc_ppu.c) ---- */
/*
 * A pixel of the finished frame: ABGR8888 on the PC, RGB565 on the 3DS (the GPU format, so the
 * frame goes to the screen without converting it)
 */
#ifdef PC_HOST_3DS
typedef uint16_t PcPixel;
#define PC_PIXEL_BLACK ((PcPixel)0x0000)
#define PC_PIXEL_WHITE ((PcPixel)0xFFFF)
/* GBA 0BBBBBGGGGGRRRRR -> RRRRRGGGGGGBBBBB */
static inline PcPixel PcPixelFromGba(uint16_t c)
{
    return (PcPixel)(((c & 0x1F) << 11) | ((c & 0x3E0) << 1) | ((c >> 4) & 0x20) | ((c >> 10) & 0x1F));
}
/* Frame rows are this many pixels apart: the width of the GPU texture (platform/3ds) */
#define PC_FRAME_PITCH 512
/* The frame, in memory the GPU can read */
PcPixel* PcHostFrameBuffer(void);

/*
 * 3DS: the PPU does not compose the layers. It draws each BG into its own texture (RGBA5551) and
 * the sprites into another (RGBA8, the alpha tells the sprite's priority and whether it is
 * semi-transparent), and keeps the state of every line; the GPU stacks the layers
 * (platform/3ds/gpu_3ds.c). The textures are PC_FRAME_PITCH x 256, in the GPU's tiled layout:
 * pixel (x, y) is at PcHostTexRow(y) + PcHostTexCol(x).
 */
#define PC_OBJ_ALPHA(priority, semi) (0x80 + (priority) * 0x10 + ((semi) ? 0x08 : 0))
struct PcLineState {
    uint8_t forcedBlank;
    uint8_t bgOn;          /* BGs drawn into their texture on this line (bit per BG) */
    uint8_t objOn;
    uint8_t objPrioMask;   /* sprite priorities on this line, bit 4 + p: semi-transparent ones */
    uint8_t bgPriority[4];
    uint16_t bldcnt;
    uint8_t eva, evb, evy;
    uint8_t windows;       /* DISPCNT bits 13-15 */
    uint8_t win0In, win1In;  /* the line is inside the window's vertical range */
    uint16_t winin, winout, win0h, win1h;
    uint16_t backdrop;     /* GBA color */
    int16_t x0, x1;        /* frame columns of the GBA line (black bars outside) */
    int16_t bdX0, bdX1;    /* where the backdrop shows (the wide view's clipped margins are black) */
    int16_t margin;        /* pixels of the line left of GBA x 0 */
    uint16_t mapHofs[4], mapVofs[4];  /* scroll of the BGs in bgMap on this line (0 for the others) */
    uint8_t bgMap;         /* BGs this line takes from their whole-map texture (bit per BG) */
    uint8_t mapFade[4];    /* the game's palette fade the GPU applies to a BG's map (PC_FADE_*) */
} __attribute__((aligned(4)));
extern struct PcLineState gPcLineState[GBA_SCREEN_H];
/* PcLineState.mapFade: on, toward white (else black), color * level / 32 */
#define PC_FADE_ON    0x80
#define PC_FADE_WHITE 0x40
#define PC_FADE_LEVEL 0x3F
uint16_t* PcHostBgLayer(int bg);
/*
 * Whole-map textures of the text BGs (w x h pixels, tiled RGBA5551, NULL if there is no memory
 * for it). The PPU writes them at the top of a frame: PcHostBgMapBegin first waits until the GPU
 * is done with the last frame. Each line has its own scroll (PcLineState.mapHofs/mapVofs);
 * gPcBgMap is the scroll at the top of the frame, the view the textures were brought up to date for.
 */
uint16_t* PcHostBgMapTexture(int bg, int w, int h);
void PcHostBgMapBegin(void);
struct PcBgMapFrame {
    uint16_t hofs[4], vofs[4];
};
extern struct PcBgMapFrame gPcBgMap;
uint32_t* PcHostObjLayer(void);
/*
 * Sprites drawn by the GPU (gPcObjGpu set for the frame): one quad per sprite into the OBJ layer
 * texture, in drawing order, instead of the texels PcHostObjLayer would hold. The quad covers
 * frame columns x0-x1, lines y0-y1; corner k (bit 0: right, bit 1: bottom) takes texture
 * coordinate (u[k], v[k]) of sprite image tex (v = 1 on top, transparent outside the image).
 */
#define PC_OBJ_IMAGES 128
struct PcObjDraw {
    int16_t tex;
    float x0, y0, x1, y1;
    float u[4], v[4];
};
extern struct PcObjDraw gPcObjDraw[128];
extern int gPcObjDrawCount;
extern int gPcObjGpu;
/* Texture of sprite image `slot`, w x h tiled RGBA8 (NULL if there is no memory for it) */
uint32_t* PcHostObjImage(int slot, int w, int h);
/* Which of the two layer sets PcHostBgLayer / PcHostObjLayer give this frame */
extern int gPcLayerBuffer;
/* Before the first line of a frame: waits until the GPU is done with the layer textures */
void PcHostFrameStart(void);
#else
typedef uint32_t PcPixel;
#define PC_PIXEL_BLACK ((PcPixel)0xFF000000)
#define PC_PIXEL_WHITE ((PcPixel)0xFFFFFFFF)
static inline PcPixel PcPixelFromGba(uint16_t c)
{
    uint32_t r = c & 0x1F;
    uint32_t g = (c >> 5) & 0x1F;
    uint32_t b = (c >> 10) & 0x1F;

    r = (r << 3) | (r >> 2);
    g = (g << 3) | (g >> 2);
    b = (b << 3) | (b >> 2);
    return 0xFF000000 | (b << 16) | (g << 8) | r;
}
#define PC_FRAME_PITCH gPcScreenW
#endif
/* Renders one scanline of the current GBA state into dst (gPcScreenW pixels) */
void PcPpuRenderLine(int y, PcPixel* dst);
/*
 * Counts what can change video memory while the screen is drawn (interrupt handlers, DMA): the
 * PPU compares the palette and OAM with its copies only when it moved since the last line
 */
extern uint32_t gPcVideoWrites;

/* ---- Sound output (pc_audio.c) ---- */
/* Mixes one frame of audio and queues it on the host */
void PcAudioFrame(void);

/* ---- Frame profile (3DS: platform/3ds/log_3ds.c, written to the log) ---- */
#ifdef PC_HOST_3DS
void PcProfMark(const char* name);
void PcProfFrame(void);
#define PC_PROF_MARK(name) PcProfMark(name)
#define PC_PROF_FRAME() PcProfFrame()
#else
#define PC_PROF_MARK(name) ((void)0)
#define PC_PROF_FRAME() ((void)0)
#endif

/* 3DS: turns the song data's relative pointers into addresses (pc_sound_engine.c), returns how many */
uint32_t PcSoundFixPointers(void);

/* ---- Frame driver (pc_main.c) ---- */
void PcRunFrame(void);

/* ---- Battery save (pc_save.c) ---- */
void PcSaveInit(const char* exeDir);
void PcSaveFrame(void);
void PcSaveFlush(void);

/* Suspend point (pc_suspend.c) */
void PcSuspendInit(const char* baseDir);
int PcSuspendSave(void);
int PcSuspendLoad(void);
/* DMA channels, part of the suspended state */
void* PcDmaState(size_t* size);
/* A frame where the game's main loop waits for v-blank: the only place the state is suspended */
void PcRunMainLoopFrame(void);
/* pc_game_hooks.c */
int PcGameCanSuspend(void);
/* Randomizer: the seed of the current game, when it is random */
int PcGameRandoSeed(uint32_t* seed);
/* Randomizer: a new seed (never 0) */
uint32_t PcRandoFreshSeed(void);
void PcGameRefreshTilemaps(void);
/* pc_game_map.c: the area map for the 3DS bottom screen */
int PcGameBottomMode(void);
int PcGameSteady(void);
int PcGameMapInfo(int* area, int* x, int* y);
int PcGameEnergy(int* energy, int* maxEnergy);
const uint16_t* PcGameMapTiles(void);
int PcGameMapEmpty(uint16_t entry);
void PcGameMapDrawTile(uint32_t* dst, int pitch, uint16_t entry);
/* Weapons (0 missiles, 1 super missiles, 2 power bombs): ammo, max ammo, armed weapon (WH_* bits) */
int PcGameWeapons(int* ammo, int* maxAmmo, int* superSelected, int* morph, int* armed);
void PcGameSelectSuperMissiles(int super);
uint16_t PcGameArmKey(void);
void PcGameDrawEnergyDigit(uint32_t* dst, int pitch, int digit, int scale);
void PcGameDrawEnergyTank(uint32_t* dst, int pitch, int full, int scale);
void PcGameDrawWeaponIcon(uint32_t* dst, int pitch, int weapon, int active, int scale, int upright);

/* ---- Settings (pc_config.c), saved in mzm.ini next to the game ---- */
enum PcFilter {
    PC_FILTER_NONE,       /* sharp pixels */
    PC_FILTER_SMOOTH,     /* edge smoothing, xBR style */
    PC_FILTER_SCANLINES,  /* dark line under every pixel row, CRT style */
    PC_FILTER_LCD,        /* dark grid between pixels, GBA screen style */
    PC_FILTER_COUNT
};

struct PcConfig {
    int wideMargin;       /* widescreen pixels per side, 0 = off, PC_WIDE_AUTO = from the window */
    int scale;            /* 3DS: 1 = the image is enlarged 1.5x to fill the screen, 0 = 1:1 */
    int filter;           /* enum PcFilter */
    int colorCorrection;  /* reproduce the colors of the GBA's LCD */
    int fullscreen;       /* 0 = window, 1 = fullscreen */
    int resolutionW;      /* window / fullscreen resolution, 0 = automatic */
    int resolutionH;
    int volume;           /* 0 to 100 */
    int language;         /* 0 = the system's language, 1 = English ... 5 = Spanish (European version) */
    int suspend;          /* 1 = closing during gameplay saves a suspend point */
    int randoSeed;        /* Randomizer: seed of new random games, 0 = a new one each time */
    int randoPool;        /* Randomizer: what is shuffled (enum PcRandoPool) */
    int randoHints;       /* Randomizer: 0 = hint statues already seated (as MZMR), 1 = standing, original hints */
    /* Controls, indexed by GBA key bit (PC_KEY_*): keyboard scancode and gamepad input (PC_PAD_*) */
    int keyBind[PC_KEY_COUNT];
    int padBind[PC_KEY_COUNT];
};

/* Restores the default controls */
void PcConfigResetControls(void);

extern struct PcConfig gPcConfig;
/* Reads <dir>mzm.ini; the defaults stay for anything missing */
void PcConfigLoad(const char* dir);
void PcConfigSave(void);

/* ---- Filters (pc_filter.c) ---- */
/*
 * Converts a frame for display: optional GBA color correction, then for the smoothing, scanline
 * and LCD filters an upscale by `scale`. dst holds srcW*scale x srcH*scale (srcW x srcH for
 * PC_FILTER_NONE).
 */
void PcFilterApply(const uint32_t* src, int srcW, int srcH, int scale, int filter, int colorCorrection,
    uint32_t* dst);

/* ---- Options menu (pc_menu.c) ---- */
enum PcMenuInput {
    PC_MENU_UP,
    PC_MENU_DOWN,
    PC_MENU_LEFT,
    PC_MENU_RIGHT,
    PC_MENU_ACCEPT,
    PC_MENU_BACK
};

enum PcMenuSection {
    PC_MENU_SECTION_ALL,    /* Esc / F1: everything */
    PC_MENU_SECTION_VIDEO,  /* from the game's options screen */
    PC_MENU_SECTION_AUDIO,
    PC_MENU_SECTION_LANGUAGE,
    PC_MENU_SECTION_CONTROLS,
    PC_MENU_SECTION_RANDOMIZER,        /* settings of new random games */
    PC_MENU_SECTION_RANDOMIZER_START,  /* the same, when a random game is about to start */
};

void PcMenuOpen(void);
/* Opens the menu on one section; the host runs it at the end of the frame */
void PcMenuOpenSection(int section);
int PcMenuIsOpen(void);
/* Whether the menu waits for a key or button to assign to a control */
int PcMenuIsWaitingBind(void);
/* Whether the randomizer section closed with START (and forgets it) */
int PcMenuTakeRandoStart(void);
/* Gives the menu the key / button pressed while it waits (code < 0: cancel) */
void PcMenuBind(int device, int code);
/* Applies one input; settings changes are applied right away through the callbacks below */
void PcMenuInput(int input);
/* Draws the menu over a darkened frame, dst is gPcScreenW x GBA_SCREEN_H */
void PcMenuDraw(uint32_t* dst);
/* Text in the menu's font into any ABGR8888 buffer (w x h, `pitch` pixels a row), `scale` times bigger */
void PcDrawTextScaled(uint32_t* dst, int pitch, int w, int h, int x, int y, const char* text, uint32_t color, int scale);
int PcTextWidthScaled(const char* text, int scale);

/* Implemented by the host: apply changed settings, quit */
void PcHostApplyConfig(void);
void PcHostRequestQuit(void);
/* Language of the system: 1 = English, 2 = German, 3 = French, 4 = Italian, 5 = Spanish */
int PcHostSystemLanguage(void);
/* Name of a key (scancode) or gamepad input, for the menu and mzm.ini */
void PcHostInputName(int device, int code, char* name, size_t size);
/* Resolutions the screen supports, smallest first */
int PcHostResolutionCount(void);
void PcHostGetResolution(int index, int* w, int* h);

/* ---- Game state hooks (pc_game_hooks.c) ---- */
/* Number of languages the game has (1 for the US version) */
int PcGameLanguageCount(void);
/* Forces a language (gPcConfig.language), every frame */
void PcGameApplyLanguage(int language);

/* ---- Widescreen at runtime (pc_main.c) ---- */
/* gPcConfig.wideMargin value: the margin follows the shape of the window or screen */
#define PC_WIDE_AUTO (-1)
void PcSetWideMargin(int margin);
/* Margin that fills an output of outW x outH with the game's 160 lines (0 if narrower than 3:2) */
int PcWideMarginForOutput(int outW, int outH);
/* The host's output size changed (window, fullscreen): in automatic mode the margin follows it */
void PcWideSetOutputSize(int w, int h);
/* Applies gPcConfig.wideMargin now (options menu), using the last output size in automatic mode */
void PcWideApplyConfig(void);
/* Whether the margin follows the output size (automatic setting, not fixed by MZM_WIDE) */
int PcWideIsAuto(void);

/* ---- Host backend (pc_host_sdl.c / pc_host_headless.c) ---- */
int PcHostInit(void);
/* Folder of the executable with a trailing separator, or "" */
const char* PcHostBaseDir(void);
/* Presents a finished 240x160 frame, returns the GBA key state (1 = pressed) */
uint16_t PcHostPresent(const PcPixel* frame);
/* Queues interleaved stereo 16-bit samples at 48 kHz */
void PcHostQueueAudio(const int16_t* samples, int frames);
#ifdef PC_HOST_3DS
/* Runs the mix of a frame on the audio thread (core 1), or right here if there is none */
void PcHostAudioStart(void (*mix)(void));
/* Waits until the mix PcHostAudioStart started is done */
void PcHostAudioWait(void);
/* Runs a job (a file write) on a thread of its own on core 0, below the main thread. One at a
 * time: wait or check Busy before starting another. Without the thread it runs right here. */
void PcHostBackgroundStart(void (*job)(void));
int PcHostBackgroundBusy(void);
void PcHostBackgroundWait(void);
#endif
int PcHostShouldQuit(void);
void PcHostShutdown(void);

#endif /* PC_PLATFORM_H */
