/*
 * GBA PPU software renderer, one scanline at a time.
 *
 * Supports: modes 0-5, text and affine backgrounds, regular and affine sprites (4/8bpp,
 * 1D/2D mapping), priorities, windows 0/1/OBJ, alpha blending, brightness and
 * semi-transparent sprites and mosaic.
 *
 * Every layer is rendered to its own line buffer before composing; this is what will later
 * allow the 3DS build to give each layer its own stereoscopic depth.
 *
 * Widescreen: during gameplay the line extends gPcWideMargin pixels past both sides of the GBA
 * screen (screen x from -margin to 240 + margin). Line buffers are indexed by x + margin.
 * Outside gameplay the regular 240 pixels are drawn centered, with black bars.
 */
#include <string.h>
#include "pc_platform.h"
#ifdef PC_HOST_3DS
#include "log_3ds.h"
#define PPU_LOG(...) LOG(__VA_ARGS__)
#else
#include <stdio.h>
#define PPU_LOG(...) (fprintf(stderr, __VA_ARGS__), fputc('\n', stderr))
#endif

/*
 * Per-line profile of the PPU stages (3DS, MZM_PROF_PPU): about a thousand marks per frame, each
 * a system call, so only in builds made to measure
 */
#ifdef MZM_PROF_PPU
#define PC_PROF_PPU(name) PC_PROF_MARK(name)
#else
#define PC_PROF_PPU(name) ((void)0)
#endif

#define LAYER_BG0 0
#define LAYER_OBJ 4
#define LAYER_BD  5

/* Pixel present in a layer line buffer */
#define PIXEL_OPAQUE 0x8000

static uint16_t sBgLine[4][PC_MAX_SCREEN_W];
static uint16_t sObjLine[PC_MAX_SCREEN_W];
static uint8_t sObjPrio[PC_MAX_SCREEN_W];
static uint8_t sObjSemi[PC_MAX_SCREEN_W];
static uint8_t sObjWindow[PC_MAX_SCREEN_W];
/* The sprite pixel comes from a HUD slot / the final pixel is a HUD pixel */
static uint8_t sObjHud[PC_MAX_SCREEN_W];
/* The two topmost visible colors of each pixel and their layers (LAYER_*) */
static uint16_t sTopColor[PC_MAX_SCREEN_W];
static uint16_t sSecondColor[PC_MAX_SCREEN_W];
static uint8_t sTopLayer[PC_MAX_SCREEN_W];
static uint8_t sSecondLayer[PC_MAX_SCREEN_W];
/* A semi-transparent sprite pixel is on the current line */
static int sAnySemi;
/* Sprite pixels on the current line: priorities present (bit per priority) and x range */
static int sObjPrioMask;
static int sObjMinX;
static int sObjMaxX;
static uint8_t sWindowMask[PC_MAX_SCREEN_W];

/* Pixels drawn left of screen x 0 on the current line, and the line width */
static int sMargin;
static int sLineW = GBA_SCREEN_W;

/* Modulo that stays positive for negative screen coordinates */
static inline int PosMod(int value, int mod)
{
    int r = value % mod;
    return r < 0 ? r + mod : r;
}

/* Internal affine reference points (latched at v-blank, advanced every line) */
static int32_t sAffineX[2];
static int32_t sAffineY[2];
static uint32_t sAffineLastRegX[2];
static uint32_t sAffineLastRegY[2];

static inline uint16_t Pal(int index)
{
    return *(uint16_t*)(gPcPalram + index * 2) & 0x7FFF;
}

/*
 * VRAM is 96 KB in a 128 KB window: 0x18000-0x1FFFF mirrors 0x10000-0x17FFF. No '%': the 3DS
 * has no divide instruction, and these run for every pixel.
 */
static inline uint32_t VramMirror(uint32_t offset)
{
    offset &= 0x1FFFF;
    return offset >= PC_VRAM_SIZE ? offset - 0x8000 : offset;
}

static inline uint8_t Vram8(uint32_t offset)
{
    return gPcVram[VramMirror(offset)];
}

static inline uint16_t Vram16(uint32_t offset)
{
    return *(uint16_t*)(gPcVram + (VramMirror(offset) & ~1u));
}

static inline uint32_t Vram32(uint32_t offset)
{
    return *(uint32_t*)(gPcVram + (VramMirror(offset) & ~3u));
}

static inline int32_t SignExtend28(uint32_t value)
{
    return (int32_t)(value << 4) >> 4;
}

/* ---------------------------------------------------------------- Mosaic */

/* Block sizes from the MOSAIC register (1 = no mosaic) */
static inline int MosaicBgH(void) { return (PcIoRead16(IO_MOSAIC) & 0xF) + 1; }
static inline int MosaicBgV(void) { return ((PcIoRead16(IO_MOSAIC) >> 4) & 0xF) + 1; }
static inline int MosaicObjH(void) { return ((PcIoRead16(IO_MOSAIC) >> 8) & 0xF) + 1; }
static inline int MosaicObjV(void) { return ((PcIoRead16(IO_MOSAIC) >> 12) & 0xF) + 1; }

static inline int BgMosaic(int bg)
{
    return (PcIoRead16(IO_BG0CNT + bg * 2) >> 6) & 1;
}

/* Lines into the current vertical mosaic block: the BG shows the block's first line */
static inline int BgMosaicLines(int bg, int y)
{
    return BgMosaic(bg) ? y % MosaicBgV() : 0;
}

/* Horizontal mosaic: every pixel repeats the first pixel of its block */
static void ApplyBgMosaicH(int bg)
{
    int size = MosaicBgH();
    uint16_t* line = sBgLine[bg];
    int x;

    if (!BgMosaic(bg) || size <= 1)
        return;

    for (x = 0; x < sLineW; x++)
    {
        int screenX = x - sMargin;
        int src = screenX - PosMod(screenX, size) + sMargin;

        line[x] = line[src < 0 ? 0 : src];
    }
}

/* ---------------------------------------------------------------- Backgrounds */

/* Tile by tile: the map entry and the tile row are read once for up to 8 pixels */
static void RenderTextBg(int bg, int y)
{
    uint16_t cnt = PcIoRead16(IO_BG0CNT + bg * 2);
    uint32_t charBase = ((cnt >> 2) & 3) * 0x4000;
    uint32_t screenBase = ((cnt >> 8) & 0x1F) * 0x800;
    int is8bpp = (cnt >> 7) & 1;
    int size = (cnt >> 14) & 3;
    int width = (size & 1) ? 512 : 256;
    int height = (size & 2) ? 512 : 256;
    int hofs = PcIoRead16(IO_BG0HOFS + bg * 4) & 0x1FF;
    int vofs = PcIoRead16(IO_BG0VOFS + bg * 4) & 0x1FF;
    int py = (y - BgMosaicLines(bg, y) + vofs) & (height - 1);
    uint32_t rowBase = screenBase + ((py & 255) >> 3) * 64;
    const uint16_t* pal = (const uint16_t*)gPcPalram;
    uint16_t* out = sBgLine[bg];
    int x = 0;

    if (py >= 256)
        rowBase += (width == 512) ? 0x1000 : 0x800;

    while (x < sLineW)
    {
        int px = (x - sMargin + hofs) & (width - 1);
        int first = px & 7;
        int run = 8 - first;
        uint32_t entryOffset = rowBase + ((px & 255) >> 3) * 2;
        uint16_t entry;
        int tile, ty, hflip, k;

        if (px >= 256)
            entryOffset += 0x800;
        if (run > sLineW - x)
            run = sLineW - x;

        entry = Vram16(entryOffset);
        tile = entry & 0x3FF;
        hflip = (entry >> 10) & 1;
        ty = py & 7;
        if (entry & (1 << 11))
            ty = 7 - ty;

        if (is8bpp)
        {
            uint32_t rowOffset = charBase + tile * 64 + ty * 8;
            uint32_t lo = Vram32(rowOffset);
            uint32_t hi = Vram32(rowOffset + 4);

            if ((lo | hi) == 0)
            {
                memset(&out[x], 0, (size_t)run * sizeof(out[0]));
                x += run;
                continue;
            }
            for (k = 0; k < run; k++)
            {
                int tx = first + k;
                int colorIndex;

                if (hflip)
                    tx = 7 - tx;
                colorIndex = ((tx < 4 ? lo : hi) >> ((tx & 3) * 8)) & 0xFF;
                out[x++] = colorIndex ? ((pal[colorIndex] & 0x7FFF) | PIXEL_OPAQUE) : 0;
            }
        }
        else
        {
            uint32_t row = Vram32(charBase + tile * 32 + ty * 4);
            const uint16_t* tilePal = pal + (entry >> 12) * 16;

            if (row == 0)
            {
                memset(&out[x], 0, (size_t)run * sizeof(out[0]));
                x += run;
                continue;
            }
            for (k = 0; k < run; k++)
            {
                int tx = first + k;
                int colorIndex;

                if (hflip)
                    tx = 7 - tx;
                colorIndex = (row >> (tx * 4)) & 0xF;
                out[x++] = colorIndex ? ((tilePal[colorIndex] & 0x7FFF) | PIXEL_OPAQUE) : 0;
            }
        }
    }
}

static void RenderAffineBg(int bg, int y)
{
    int index = bg - 2;
    uint16_t cnt = PcIoRead16(IO_BG0CNT + bg * 2);
    uint32_t charBase = ((cnt >> 2) & 3) * 0x4000;
    uint32_t screenBase = ((cnt >> 8) & 0x1F) * 0x800;
    int wrap = (cnt >> 13) & 1;
    int size = 128 << ((cnt >> 14) & 3);
    int16_t pa = (int16_t)PcIoRead16(IO_BG2PA + index * 0x10);
    int16_t pc = (int16_t)PcIoRead16(IO_BG2PA + index * 0x10 + 4);
    int mosaicLines = BgMosaicLines(bg, y);
    /* Step the reference point back to the first line of the mosaic block */
    int32_t refX = sAffineX[index] - mosaicLines * (int16_t)PcIoRead16(IO_BG2PA + index * 0x10 + 2);
    int32_t refY = sAffineY[index] - mosaicLines * (int16_t)PcIoRead16(IO_BG2PA + index * 0x10 + 6);
    uint16_t* out = sBgLine[bg];
    int x;

    for (x = 0; x < sLineW; x++)
    {
        int px = (refX + pa * (x - sMargin)) >> 8;
        int py = (refY + pc * (x - sMargin)) >> 8;
        int tile, colorIndex;

        if (wrap)
        {
            px &= size - 1;
            py &= size - 1;
        }
        else if (px < 0 || py < 0 || px >= size || py >= size)
        {
            out[x] = 0;
            continue;
        }

        tile = Vram8(screenBase + (py >> 3) * (size >> 3) + (px >> 3));
        colorIndex = Vram8(charBase + tile * 64 + (py & 7) * 8 + (px & 7));
        out[x] = colorIndex ? (Pal(colorIndex) | PIXEL_OPAQUE) : 0;
    }
}

static void RenderBitmapBg(int mode, int y)
{
    uint16_t dispcnt = PcIoRead16(IO_DISPCNT);
    uint32_t page = (dispcnt & (1 << 4)) ? 0xA000 : 0;
    uint16_t* out = sBgLine[2];
    int x;

    y -= BgMosaicLines(2, y);

    for (x = 0; x < sLineW; x++)
    {
        int sx = x - sMargin;

        if (sx < 0 || sx >= GBA_SCREEN_W)
        {
            out[x] = 0;
        }
        else if (mode == 3)
        {
            out[x] = (Vram16((y * GBA_SCREEN_W + sx) * 2) & 0x7FFF) | PIXEL_OPAQUE;
        }
        else if (mode == 4)
        {
            uint8_t colorIndex = Vram8(page + y * GBA_SCREEN_W + sx);
            out[x] = colorIndex ? (Pal(colorIndex) | PIXEL_OPAQUE) : 0;
        }
        else
        {
            out[x] = (sx < 160 && y < 128) ? ((Vram16(page + (y * 160 + sx) * 2) & 0x7FFF) | PIXEL_OPAQUE) : 0;
        }
    }
}

/* ---------------------------------------------------------------- Sprites */

#ifdef PC_HOST_3DS
extern int gPcPpuCpuCompose;
static inline uint32_t ToRgba8(uint16_t c, uint32_t alpha);
/*
 * 3DS: the line's sprites as the GPU's texels (color and PC_OBJ_ALPHA code, 0 = nothing), and
 * the OBJ palette in that format. LayerOutput copies the texels and clears what it copied.
 */
static uint32_t sObjTexLine[PC_MAX_SCREEN_W];
static uint32_t sObjPal8[256];

/* Lower OAM index wins on equal priority, so only replace with strictly better priority */
static inline void PutObjTexel(int screenX, uint32_t color, uint32_t code, int priority, int index)
{
    uint32_t old = sObjTexLine[screenX];

    if (old != 0 && (int)((old >> 4) & 3) <= priority)
        return;
    sObjTexLine[screenX] = color | code;
    sObjHud[screenX] = index < gPcHudOamCount;
}
#endif

static const uint8_t sObjSizes[3][4][2] = {
    { { 8, 8 }, { 16, 16 }, { 32, 32 }, { 64, 64 } }, /* square */
    { { 16, 8 }, { 32, 8 }, { 32, 16 }, { 64, 32 } }, /* horizontal */
    { { 8, 16 }, { 8, 32 }, { 16, 32 }, { 32, 64 } }, /* vertical */
};

/* Puts one sprite pixel (screenX already includes the margin) */
static inline void PutObjPixel(int screenX, uint16_t color, int priority, int objMode, int index)
{
    if (objMode == 2)
    {
        sObjWindow[screenX] = 1;
        return;
    }

    /* Lower OAM index wins on equal priority, so only replace with strictly better priority */
    if ((sObjLine[screenX] & PIXEL_OPAQUE) && sObjPrio[screenX] <= priority)
        return;

    sObjLine[screenX] = color | PIXEL_OPAQUE;
    sObjPrio[screenX] = (uint8_t)priority;
    sObjSemi[screenX] = objMode == 1;
    sAnySemi |= objMode == 1;
    /* Bit p: a sprite of priority p; bit 4 + p: a semi-transparent one */
    sObjPrioMask |= (1 << priority) | (objMode == 1 ? 0x10 << priority : 0);
    if (screenX < sObjMinX)
        sObjMinX = screenX;
    if (screenX > sObjMaxX)
        sObjMaxX = screenX;
    sObjHud[screenX] = index < gPcHudOamCount;
}

/*
 * Sprites on each line, in OAM order, rebuilt whenever OAM changes: looking at the 128 entries
 * on every line cost more than drawing the sprites
 */
static uint8_t sOamCopy[128 * 8] __attribute__((aligned(4)));
static uint8_t sLineSprites[GBA_SCREEN_H][128];
static uint8_t sLineSpriteCount[GBA_SCREEN_H];
static int sLineSpritesValid;
static uint32_t sOamCheckedWrites;

static void BuildLineSprites(void)
{
    int i, k;

    memset(sLineSpriteCount, 0, sizeof(sLineSpriteCount));
    for (i = 0; i < 128; i++)
    {
        const uint16_t* oam = (const uint16_t*)(gPcOam + i * 8);
        int affine = (oam[0] >> 8) & 1;
        int doubleSize = (oam[0] >> 9) & 1;
        int shape = (oam[0] >> 14) & 3;
        int boundH, sy;

        if ((!affine && doubleSize) || shape == 3 || ((oam[0] >> 10) & 3) == 3)
            continue;
        boundH = sObjSizes[shape][(oam[1] >> 14) & 3][1] << (affine && doubleSize);
        sy = oam[0] & 0xFF;
        for (k = 0; k < boundH; k++)
        {
            int line = (sy + k) & 0xFF;

            if (line < GBA_SCREEN_H)
                sLineSprites[line][sLineSpriteCount[line]++] = (uint8_t)i;
        }
    }
}

#ifdef PC_HOST_3DS
/*
 * Sprites on the GPU. A frame whose sprites the GPU can draw (no mosaic, OAM untouched in the
 * middle of the frame) skips the per-pixel work: each sprite becomes one quad, drawn into the
 * OBJ layer texture in reverse precedence (priority 3 first, higher OAM index first), so the
 * winner of each pixel is the same as with PutObjTexel. Each sprite image is decoded once into a
 * texture of its own (RGBA8 with the PC_OBJ_ALPHA code, 0 = transparent) and kept while its
 * tiles in VRAM and its palette stay the same: the tiles are compared with a copy, so a write
 * nobody marked can't leave a stale image.
 */
struct ObjImage
{
    uint32_t key;      /* 0: free */
    uint32_t lastUsed; /* frame */
    uint32_t palVer;
    int w, h;
    int bytes;         /* tile data of the image, copied in src */
    uint8_t src[64 * 64] __attribute__((aligned(4)));
};
static struct ObjImage sObjImages[PC_OBJ_IMAGES];
static uint16_t sObjPalCopy[256] __attribute__((aligned(4)));
static uint32_t sObjTexPal[256];  /* RGBA8, alpha 0 */
static uint32_t sObjBankVer[17];  /* per 16-color bank, [16]: any change (8bpp sprites) */
static int sObjPalValid;
static uint32_t sObjFrame;
static int sObjGpuFrame;          /* this frame's sprites go to the GPU */
static int sObjGpuCooldown;       /* frames on the CPU after a mid-frame OAM change */
struct PcObjDraw gPcObjDraw[128];
int gPcObjDrawCount;
int gPcObjGpu;
uint32_t gPcStatObjDecoded, gPcStatObjDrawn, gPcStatObjCpuFrames;

/* Top of a frame: can the GPU draw this frame's sprites? */
static int ObjGpuUsable(uint16_t dispcnt)
{
    int i;

    if (sObjGpuCooldown > 0)
    {
        sObjGpuCooldown--;
        return 0;
    }
    if ((dispcnt & 7) >= 3)
        return 0;
    if (MosaicObjH() > 1 || MosaicObjV() > 1)
    {
        for (i = 0; i < 128; i++)
        {
            const uint16_t* oam = (const uint16_t*)(gPcOam + i * 8);

            if (((oam[0] >> 12) & 1) && !(!((oam[0] >> 8) & 1) && ((oam[0] >> 9) & 1)))
                return 0;
        }
    }
    return 1;
}

static void UpdateObjPalette(void)
{
    const uint16_t* pal = (const uint16_t*)gPcPalram + 256;
    int b, i;

    for (b = 0; b < 16; b++)
    {
        if (sObjPalValid && PcSame32(sObjPalCopy + b * 16, pal + b * 16, 32))
            continue;
        memcpy(sObjPalCopy + b * 16, pal + b * 16, 32);
        for (i = 0; i < 16; i++)
            sObjTexPal[b * 16 + i] = ToRgba8(pal[b * 16 + i], 0);
        sObjBankVer[b]++;
        sObjBankVer[16]++;
    }
    sObjPalValid = 1;
}

/* Address in VRAM of tile (tx, ty) of a sprite image */
static inline uint32_t ObjTileAddress(int tileBase, int tx, int ty, int w, int is8bpp, int mapping1D)
{
    int tile;

    if (is8bpp)
        tile = mapping1D ? tileBase + (ty * (w >> 3) + tx) * 2 : (tileBase & ~1) + ty * 32 + tx * 2;
    else
        tile = mapping1D ? tileBase + ty * (w >> 3) + tx : tileBase + ty * 32 + tx;
    return 0x10000 + (uint32_t)(tile & 0x3FF) * 32;
}

/* Copies (or compares with `src`) the image's tile data: 1 if it was the same */
static int ObjGatherTiles(uint8_t* src, int compare, int tileBase, int w, int h, int is8bpp, int mapping1D)
{
    int tx, ty, half;
    int tileBytes = is8bpp ? 64 : 32;
    uint8_t* p = src;

    for (ty = 0; ty < (h >> 3); ty++)
    {
        for (tx = 0; tx < (w >> 3); tx++)
        {
            uint32_t a = ObjTileAddress(tileBase, tx, ty, w, is8bpp, mapping1D);

            /* An 8bpp tile is two 32-byte halves (the second may wrap past the end of VRAM) */
            for (half = 0; half < tileBytes; half += 32, p += 32)
            {
                const uint8_t* v = gPcVram + VramMirror(a + (uint32_t)half);

                if (compare)
                {
                    if (!PcSame32(p, v, 32))
                        return 0;
                }
                else
                    memcpy(p, v, 32);
            }
        }
    }
    return 1;
}

/* Decodes the image into its texture (tiled RGBA8, 8x8 blocks in rows, Z order inside) */
static void ObjDecode(uint32_t* tex, const uint8_t* src, int w, int h, int is8bpp, int palette, uint32_t code)
{
    int tx, ty, px, py;
    const uint32_t* pal4 = sObjTexPal + palette * 16;

    for (ty = 0; ty < (h >> 3); ty++)
    {
        for (tx = 0; tx < (w >> 3); tx++)
        {
            uint32_t* blk = tex + (ty * (w >> 3) + tx) * 64;

            for (py = 0; py < 8; py++)
            {
                for (px = 0; px < 8; px++)
                {
                    int idx;
                    uint32_t c;

                    if (is8bpp)
                    {
                        idx = src[py * 8 + px];
                        c = idx ? sObjTexPal[idx] | code : 0;
                    }
                    else
                    {
                        idx = (src[py * 4 + (px >> 1)] >> ((px & 1) * 4)) & 0xF;
                        c = idx ? pal4[idx] | code : 0;
                    }
                    blk[(px & 1) | ((py & 1) << 1) | ((px & 2) << 1) | ((py & 2) << 2) | ((px & 4) << 2) |
                        ((py & 4) << 3)] = c;
                }
            }
            src += is8bpp ? 64 : 32;
        }
    }
}

/* The texture slot holding a sprite image, decoded if needed (-1 without memory) */
static int ObjImageSlot(uint32_t key, int tileBase, int w, int h, int is8bpp, int mapping1D, int palette,
    uint32_t code)
{
    struct ObjImage* e = NULL;
    uint32_t palVer = sObjBankVer[is8bpp ? 16 : palette];
    uint32_t* tex;
    int slot, oldest = -1;

    for (slot = 0; slot < PC_OBJ_IMAGES; slot++)
    {
        if (sObjImages[slot].key == key)
        {
            e = &sObjImages[slot];
            break;
        }
        if (sObjImages[slot].lastUsed != sObjFrame &&
            (oldest < 0 || sObjImages[slot].lastUsed < sObjImages[oldest].lastUsed))
            oldest = slot;
    }
    if (e != NULL && e->lastUsed != sObjFrame && e->palVer == palVer &&
        ObjGatherTiles(e->src, 1, tileBase, w, h, is8bpp, mapping1D))
    {
        e->lastUsed = sObjFrame;
        return slot;
    }
    if (e != NULL && e->lastUsed == sObjFrame)
        return slot; /* already checked this frame */
    if (e == NULL)
    {
        if (oldest < 0)
            return -1;
        slot = oldest;
        e = &sObjImages[slot];
    }

    /* The GPU may still be drawing the last frame from these textures */
    PcHostBgMapBegin();
    tex = PcHostObjImage(slot, w, h);
    if (tex == NULL)
    {
        e->key = 0;
        return -1;
    }
    e->key = key;
    e->w = w;
    e->h = h;
    e->palVer = palVer;
    e->lastUsed = sObjFrame;
    ObjGatherTiles(e->src, 0, tileBase, w, h, is8bpp, mapping1D);
    ObjDecode(tex, e->src, w, h, is8bpp, palette, code);
    gPcStatObjDecoded++;
    return slot;
}

/*
 * Bottom of the frame: the quads of this frame's sprites. Line pixel x is frame column xOff + x;
 * outside columns c0-c1 of the line only the HUD's sprites show.
 */
static void BuildObjDraws(int xOff, int c0, int c1)
{
    uint16_t dispcnt = PcIoRead16(IO_DISPCNT);
    int mapping1D = (dispcnt >> 6) & 1;
    int clip = c0 > 0 || c1 < sLineW;
    int p, i;

    gPcObjDrawCount = 0;
    sObjFrame++;
    if (!(dispcnt & (1 << 12)))
        return;
    UpdateObjPalette();

    for (p = 3; p >= 0; p--)
    {
        for (i = 127; i >= 0; i--)
        {
            const uint16_t* oam = (const uint16_t*)(gPcOam + i * 8);
            uint16_t attr0 = oam[0], attr1 = oam[1], attr2 = oam[2];
            int affine = (attr0 >> 8) & 1;
            int doubleSize = (attr0 >> 9) & 1;
            int objMode = (attr0 >> 10) & 3;
            int is8bpp = (attr0 >> 13) & 1;
            int shape = (attr0 >> 14) & 3;
            int sizeIndex = (attr1 >> 14) & 3;
            int tileBase = attr2 & 0x3FF;
            int palette = is8bpp ? 0 : (attr2 >> 12) & 0xF;
            int w, h, bw, bh, sx, sy, slot;
            float x0, x1, y0, y1, lo, hi;
            uint32_t code, key;
            struct PcObjDraw* d;
            int k;

            if (((attr2 >> 10) & 3) != p)
                continue;
            if ((!affine && doubleSize) || shape == 3 || objMode >= 2)
                continue;
            w = sObjSizes[shape][sizeIndex][0];
            h = sObjSizes[shape][sizeIndex][1];
            bw = w << (affine && doubleSize);
            bh = h << (affine && doubleSize);
            sy = attr0 & 0xFF;
            if (sy + bh > 256)
                sy -= 256;
            if (sy >= GBA_SCREEN_H || sy + bh <= 0)
                continue;
            sx = attr1 & 0x1FF;
            if (sx >= (sMargin ? 384 : 256))
                sx -= 512;

            /* The quad, in line pixels (x = GBA x + margin), clipped to what the line shows */
            x0 = (float)(sx + sMargin);
            x1 = x0 + (float)bw;
            lo = 0.0f;
            hi = (float)sLineW;
            if (clip && i >= gPcHudOamCount)
            {
                lo = (float)c0;
                hi = (float)c1;
            }
            if (x0 < lo)
                x0 = lo;
            if (x1 > hi)
                x1 = hi;
            y0 = (float)(sy < 0 ? 0 : sy);
            y1 = (float)(sy + bh > GBA_SCREEN_H ? GBA_SCREEN_H : sy + bh);
            if (x0 >= x1 || y0 >= y1)
                continue;

            code = PC_OBJ_ALPHA(p, objMode == 1);
            key = 1u | ((uint32_t)tileBase << 1) | ((uint32_t)(shape * 4 + sizeIndex) << 11) |
                ((uint32_t)is8bpp << 15) | ((uint32_t)palette << 16) | ((uint32_t)mapping1D << 20) |
                ((uint32_t)code << 21);
            slot = ObjImageSlot(key, tileBase, w, h, is8bpp, mapping1D, palette, code);
            if (slot < 0)
                continue;

            d = &gPcObjDraw[gPcObjDrawCount++];
            d->tex = (int16_t)slot;
            d->x0 = x0 + (float)xOff;
            d->x1 = x1 + (float)xOff;
            d->y0 = y0;
            d->y1 = y1;
            /* Texel of each corner: the texture coordinates are a linear function of the position */
            for (k = 0; k < 4; k++)
            {
                float X = (k & 1) ? x1 : x0;
                float Y = (k & 2) ? y1 : y0;
                float tu, tv;

                if (affine)
                {
                    int group = (attr1 >> 9) & 0x1F;
                    const uint16_t* params = (const uint16_t*)(gPcOam + group * 32);
                    float dx = X - 0.5f - (float)(sx + sMargin) - (float)(bw / 2);
                    float dy = Y - 0.5f - (float)sy - (float)(bh / 2);

                    /* As the PPU: (pa * dx + pb * dy) >> 8, a hair inside so rounding can't flip it */
                    tu = ((float)(int16_t)params[3] * dx + (float)(int16_t)params[7] * dy) / 256.0f +
                        (float)(w / 2) + 1.0f / 512.0f;
                    tv = ((float)(int16_t)params[11] * dx + (float)(int16_t)params[15] * dy) / 256.0f +
                        (float)(h / 2) + 1.0f / 512.0f;
                }
                else
                {
                    tu = X - (float)(sx + sMargin);
                    tv = Y - (float)sy;
                    if (attr1 & (1 << 12))
                        tu = (float)w - tu;
                    if (attr1 & (1 << 13))
                        tv = (float)h - tv;
                }
                d->u[k] = tu / (float)w;
                d->v[k] = 1.0f - tv / (float)h;
            }
            gPcStatObjDrawn++;
        }
    }
}
#endif

static void RenderSprites(int y)
{
    uint16_t dispcnt = PcIoRead16(IO_DISPCNT);
    int mapping1D = (dispcnt >> 6) & 1;
    int bitmapMode = (dispcnt & 7) >= 3;
    int n, i;

    /*
     * OAM changes between frames, or mid-frame only from an interrupt handler or DMA: comparing
     * 1 KB of OAM on every line cost more than drawing the sprites (the 2DS reads memory slowly)
     */
    if (y == 0 || gPcVideoWrites != sOamCheckedWrites)
    {
        sOamCheckedWrites = gPcVideoWrites;
        if (sLineSpritesValid && PcSame32(sOamCopy, gPcOam, sizeof(sOamCopy)))
            goto oamSame;
        sLineSpritesValid = 0;
#ifdef PC_HOST_3DS
        if (y != 0 && sObjGpuFrame)
        {
            /* The GPU draws the frame's sprites from one OAM: the next frames go on the CPU */
            if (sObjGpuCooldown == 0)
                PPU_LOG("sprites: OAM cambiada a mitad de cuadro (línea %d), unos cuadros en la CPU", y);
            sObjGpuCooldown = 60;
        }
#endif
    }
    if (!sLineSpritesValid)
    {
        memcpy(sOamCopy, gPcOam, sizeof(sOamCopy));
        BuildLineSprites();
        sLineSpritesValid = 1;
    }
oamSame:

    for (n = 0; n < sLineSpriteCount[y]; n++)
    {
        uint16_t* oam;

        i = sLineSprites[y][n];
        oam = (uint16_t*)(gPcOam + i * 8);
        uint16_t attr0 = oam[0];
        uint16_t attr1 = oam[1];
        uint16_t attr2 = oam[2];
        int affine = (attr0 >> 8) & 1;
        int doubleSize = (attr0 >> 9) & 1;
        int objMode = (attr0 >> 10) & 3;
        int is8bpp = (attr0 >> 13) & 1;
        int shape = (attr0 >> 14) & 3;
        int sizeIndex = (attr1 >> 14) & 3;
        int width, height, boundW, boundH;
        int sy, sx, lineInSprite;
        int tileBase = attr2 & 0x3FF;
        int priority = (attr2 >> 10) & 3;
        int palette = (attr2 >> 12) & 0xF;
        int16_t pa = 0x100, pb = 0, pc = 0, pd = 0x100;
        int mosaic = (attr0 >> 12) & 1;
        int mosaicH = mosaic ? MosaicObjH() : 1;
        int x, xStart, xEnd;
#ifdef PC_HOST_3DS
        uint32_t code;
#endif

        if (!affine && doubleSize)
            continue; /* disabled */
        if (shape == 3 || objMode == 3)
            continue;

        width = sObjSizes[shape][sizeIndex][0];
        height = sObjSizes[shape][sizeIndex][1];
        boundW = width << (affine && doubleSize);
        boundH = height << (affine && doubleSize);

        sy = attr0 & 0xFF;
        lineInSprite = (y - sy) & 0xFF;
        if (lineInSprite >= boundH)
            continue;

        /* Vertical mosaic follows the screen grid, clamped to the sprite's first line */
        if (mosaic)
        {
            int mosaicLine = lineInSprite - y % MosaicObjV();
            lineInSprite = mosaicLine < 0 ? 0 : mosaicLine;
        }

        /* 9-bit X: with the wide view, 256..383 are right of the screen, not negative */
        sx = attr1 & 0x1FF;
        if (sx >= (sMargin ? 384 : 256))
            sx -= 512;

        if (bitmapMode && tileBase < 512)
            continue;

        if (affine)
        {
            int group = (attr1 >> 9) & 0x1F;
            uint16_t* params = (uint16_t*)(gPcOam + group * 32);
            pa = (int16_t)params[3];
            pb = (int16_t)params[7];
            pc = (int16_t)params[11];
            pd = (int16_t)params[15];
        }

        /* Columns of the sprite inside the line */
        xStart = -sMargin - sx;
        if (xStart < 0)
            xStart = 0;
        xEnd = GBA_SCREEN_W + sMargin - sx;
        if (xEnd > boundW)
            xEnd = boundW;
        if (xStart >= xEnd)
            continue;

#ifdef PC_HOST_3DS
        /* The sprite's columns and kind, once for all its pixels (the GPU skips empty texels) */
        if (objMode == 2)
        {
            /* The sprite window only matters to the debug composition on the CPU */
            if (!gPcPpuCpuCompose)
                continue;
        }
        else
        {
            int fx0 = sx + xStart + sMargin, fx1 = sx + xEnd - 1 + sMargin;

            if (fx0 < sObjMinX)
                sObjMinX = fx0;
            if (fx1 > sObjMaxX)
                sObjMaxX = fx1;
            sObjPrioMask |= (1 << priority) | (objMode == 1 ? 0x10 << priority : 0);
            sAnySemi |= objMode == 1;
        }
        code = PC_OBJ_ALPHA(priority, objMode == 1);
        /* The GPU draws them: only the debug composition wants the pixels */
        if (sObjGpuFrame && !gPcPpuCpuCompose)
            continue;
#endif

        /* Regular 4bpp sprite without mosaic (most of them): one tile row read per 8 pixels */
        if (!affine && !is8bpp && mosaicH <= 1)
        {
            int hflip = (attr1 >> 12) & 1;
            int texY = (attr1 & (1 << 13)) ? (height - 1 - lineInSprite) : lineInSprite;
            int tileRow = tileBase + (texY >> 3) * (mapping1D ? (width >> 3) : 32);
            const uint16_t* objPal = (const uint16_t*)gPcPalram + 256 + palette * 16;
#ifdef PC_HOST_3DS
            const uint32_t* objPal8 = sObjPal8 + palette * 16;
#endif
            uint32_t rowData = 0;
            int lastTile = -1;

            for (x = xStart; x < xEnd; x++)
            {
                int texX = hflip ? (width - 1 - x) : x;
                int tile = tileRow + (texX >> 3);
                int colorIndex;

                if (tile != lastTile)
                {
                    rowData = Vram32(0x10000 + (tile & 0x3FF) * 32 + (texY & 7) * 4);
                    lastTile = tile;
                }
                colorIndex = (rowData >> ((texX & 7) * 4)) & 0xF;
                if (colorIndex == 0)
                    continue;
#ifdef PC_HOST_3DS
                if (objMode != 2 && !sObjGpuFrame)
                    PutObjTexel(sx + x + sMargin, objPal8[colorIndex], code, priority, i);
                if (gPcPpuCpuCompose)
#endif
                    PutObjPixel(sx + x + sMargin, objPal[colorIndex] & 0x7FFF, priority, objMode, i);
            }
            continue;
        }

        for (x = xStart; x < xEnd; x++)
        {
            int screenX = sx + x;
            int texX, texY, tile, colorIndex;
            int srcX = x;
            uint16_t color;

            if (screenX < -sMargin || screenX >= GBA_SCREEN_W + sMargin)
                continue;

            /* Horizontal mosaic: sample the first pixel of the screen block (inside the sprite) */
            if (mosaicH > 1)
            {
                srcX = x - PosMod(screenX, mosaicH);
                if (srcX < 0)
                    srcX = 0;
            }

            if (affine)
            {
                int dx = srcX - boundW / 2;
                int dy = lineInSprite - boundH / 2;
                texX = ((pa * dx + pb * dy) >> 8) + width / 2;
                texY = ((pc * dx + pd * dy) >> 8) + height / 2;
                if (texX < 0 || texY < 0 || texX >= width || texY >= height)
                    continue;
            }
            else
            {
                texX = (attr1 & (1 << 12)) ? (width - 1 - srcX) : srcX;
                texY = (attr1 & (1 << 13)) ? (height - 1 - lineInSprite) : lineInSprite;
            }

            if (is8bpp)
            {
                if (mapping1D)
                    tile = tileBase + ((texY >> 3) * (width >> 3) + (texX >> 3)) * 2;
                else
                    tile = (tileBase & ~1) + (texY >> 3) * 32 + (texX >> 3) * 2;
                colorIndex = Vram8(0x10000 + (tile & 0x3FF) * 32 + (texY & 7) * 8 + (texX & 7));
                if (colorIndex == 0)
                    continue;
                color = Pal(256 + colorIndex);
            }
            else
            {
                uint8_t byte;
                if (mapping1D)
                    tile = tileBase + (texY >> 3) * (width >> 3) + (texX >> 3);
                else
                    tile = tileBase + (texY >> 3) * 32 + (texX >> 3);
                byte = Vram8(0x10000 + (tile & 0x3FF) * 32 + (texY & 7) * 4 + (texX & 7) / 2);
                colorIndex = (texX & 1) ? (byte >> 4) : (byte & 0xF);
                if (colorIndex == 0)
                    continue;
                color = Pal(256 + palette * 16 + colorIndex);
            }

#ifdef PC_HOST_3DS
            if (objMode != 2 && !sObjGpuFrame)
                PutObjTexel(screenX + sMargin, ToRgba8(color, 0), code, priority, i);
            if (gPcPpuCpuCompose)
#endif
                PutObjPixel(screenX + sMargin, color, priority, objMode, i);
        }
    }
}

/* ---------------------------------------------------------------- Windows */

static int InRange(int value, int start, int end, int limit)
{
    if (end > limit || start > end)
    {
        if (end > limit)
            end = limit;
        if (start > end)
            return value >= start || value < end;
    }
    return value >= start && value < end;
}

static void ComputeWindows(int y)
{
    uint16_t dispcnt = PcIoRead16(IO_DISPCNT);
    uint16_t winin = PcIoRead16(IO_WININ);
    uint16_t winout = PcIoRead16(IO_WINOUT);
    int win0 = (dispcnt >> 13) & 1;
    int win1 = (dispcnt >> 14) & 1;
    int winObj = (dispcnt >> 15) & 1;
    int win0InY = 0, win1InY = 0;
    int x;

    if (!win0 && !win1 && !winObj)
    {
        memset(sWindowMask, 0x3F, sizeof(sWindowMask));
        return;
    }

    if (win0)
    {
        uint16_t v = PcIoRead16(IO_WIN0V);
        win0InY = InRange(y, v >> 8, v & 0xFF, GBA_SCREEN_H);
    }
    if (win1)
    {
        uint16_t v = PcIoRead16(IO_WIN1V);
        win1InY = InRange(y, v >> 8, v & 0xFF, GBA_SCREEN_H);
    }

    for (x = 0; x < sLineW; x++)
    {
        uint8_t mask = winout & 0x3F;
        /* The margins take the window state of the nearest screen edge */
        int wx = x - sMargin;

        if (wx < 0)
            wx = 0;
        else if (wx >= GBA_SCREEN_W)
            wx = GBA_SCREEN_W - 1;

        if (win0 && win0InY)
        {
            uint16_t h = PcIoRead16(IO_WIN0H);
            if (InRange(wx, h >> 8, h & 0xFF, GBA_SCREEN_W))
            {
                sWindowMask[x] = winin & 0x3F;
                continue;
            }
        }
        if (win1 && win1InY)
        {
            uint16_t h = PcIoRead16(IO_WIN1H);
            if (InRange(wx, h >> 8, h & 0xFF, GBA_SCREEN_W))
            {
                sWindowMask[x] = (winin >> 8) & 0x3F;
                continue;
            }
        }
        if (winObj && sObjWindow[x])
            mask = (winout >> 8) & 0x3F;

        sWindowMask[x] = mask;
    }
}

/* ---------------------------------------------------------------- 3DS layers */

#ifdef PC_HOST_3DS
struct PcLineState gPcLineState[GBA_SCREEN_H];
/* 3DS debug: also compose the frame on the CPU (dumps) */
int gPcPpuCpuCompose;
/* BGs of this line written straight into their textures */
static int sBgDirect;
/* The palette fade the GPU applies to each BG's map texture this frame (PcLineState.mapFade) */
static uint8_t sMapFade[4];
/* BGs this line takes from their whole-map texture */
static int sBgMapLine;
/* Frame columns written into the sprite texture on each line, last frame */
static int16_t sObjTexMinSet[2][GBA_SCREEN_H];
static int16_t sObjTexMaxSet[2][GBA_SCREEN_H] = { [0 ... 1] = { [0 ... GBA_SCREEN_H - 1] = -1 } };

/* GBA 0BBBBBGGGGGRRRRR plus PIXEL_OPAQUE -> RGBA5551 (alpha set when opaque) */
static inline uint16_t ToRgba5551(uint16_t c)
{
    return (uint16_t)(((c & 0x1F) << 11) | ((c & 0x3E0) << 1) | ((c >> 9) & 0x3E) | (c >> 15));
}

/* GBA color -> RGBA8 texel (0xRRGGBBAA) */
static inline uint32_t ToRgba8(uint16_t c, uint32_t alpha)
{
    uint32_t r = c & 0x1F, g = (c >> 5) & 0x1F, b = (c >> 10) & 0x1F;

    r = (r << 3) | (r >> 2);
    g = (g << 3) | (g >> 2);
    b = (b << 3) | (b >> 2);
    return (r << 24) | (g << 16) | (b << 8) | alpha;
}

static int WindowInY(int y, uint32_t ioV)
{
    uint16_t v = PcIoRead16(ioV);
    return InRange(y, v >> 8, v & 0xFF, GBA_SCREEN_H);
}

/*
 * Writes the line's layers into the GPU textures and keeps the line's state. Line pixel x is
 * frame column xOff + x. Past the clip columns (the wide view's margins outside the room) only
 * the HUD sprites show, over black.
 */
static void LayerOutput(int y, int xOff, int clipLeft, int clipRight, uint16_t dispcnt, const int* bgEnabled,
    const int* bgPriority, uint16_t bldcnt, int eva, int evb, int evy)
{
    struct PcLineState* st = &gPcLineState[y];
    /* The layers are linear, PC_FRAME_PITCH pixels per row: the GPU tiles them itself */
    uint32_t row = (uint32_t)y * PC_FRAME_PITCH + (uint32_t)xOff;
    int c0 = clipLeft + sMargin, c1 = clipRight + sMargin;
    int i, x;

    /* Whole struct, padding included: lines are compared with memcmp */
    memset(st, 0, sizeof(*st));
    if (c0 < 0) c0 = 0;
    if (c0 > sLineW) c0 = sLineW;
    if (c1 < c0) c1 = c0;
    if (c1 > sLineW) c1 = sLineW;

    st->bgOn = 0;
    for (i = 0; i < 4; i++)
    {
        uint16_t* tex;
        const uint16_t* line = sBgLine[i];

        st->bgPriority[i] = (uint8_t)bgPriority[i];
        if (!bgEnabled[i])
            continue;
        st->bgOn |= 1 << i;
        if ((sBgMapLine >> i) & 1)
            continue;
        tex = PcHostBgLayer(i) + row;
        if ((sBgDirect >> i) & 1)
        {
            if (c0 > 0)
                memset(tex, 0, (size_t)c0 * sizeof(uint16_t));
            if (c1 < sLineW)
                memset(tex + c1, 0, (size_t)(sLineW - c1) * sizeof(uint16_t));
            continue;
        }
        for (x = 0; x < c0; x++)
            tex[x] = 0;
        for (; x < c1; x++)
            tex[x] = ToRgba5551(line[x]);
        for (; x < sLineW; x++)
            tex[x] = 0;
    }

    st->objOn = (dispcnt >> 12) & 1;
    st->objPrioMask = (uint8_t)sObjPrioMask;
    if (sObjGpuFrame)
    {
        /* The GPU draws the sprites: their quads once the last line is done */
        if (y == GBA_SCREEN_H - 1)
            BuildObjDraws(xOff, c0, c1);
    }
    else
    {
        /* Per layer set: what that set's last frame wrote */
        int16_t* sObjTexMin = sObjTexMinSet[gPcLayerBuffer];
        int16_t* sObjTexMax = sObjTexMaxSet[gPcLayerBuffer];

        if (st->objOn || sObjTexMax[y] >= 0)
        {
            uint32_t* tex = PcHostObjLayer() + (uint32_t)y * PC_FRAME_PITCH;
            int clip = c0 > 0 || c1 < sLineW;
            int f0 = sObjMinX + xOff, f1 = sObjMaxX + xOff;
            int fx;

            /* Clear what the last frame left, write what this one has */
            if (sObjTexMax[y] >= 0)
            {
                if (sObjMaxX < 0 || sObjTexMin[y] < f0)
                    f0 = sObjTexMin[y];
                if (sObjMaxX < 0 || sObjTexMax[y] > f1)
                    f1 = sObjTexMax[y];
            }
            for (fx = f0; fx <= f1; fx++)
            {
                uint32_t v = 0;

                x = fx - xOff;
                if (x >= sObjMinX && x <= sObjMaxX)
                {
                    v = sObjTexLine[x];
                    /* Past the room's edges only the HUD shows */
                    if (clip && v != 0 && !((x >= c0 && x < c1) || sObjHud[x]))
                        v = 0;
                }
                tex[fx] = v;
            }
            if (sObjMaxX >= 0)
                memset(sObjTexLine + sObjMinX, 0, (size_t)(sObjMaxX - sObjMinX + 1) * sizeof(uint32_t));
            sObjTexMin[y] = (int16_t)(sObjMinX + xOff);
            sObjTexMax[y] = (int16_t)(sObjMaxX < 0 ? -1 : sObjMaxX + xOff);
        }
    }

    st->forcedBlank = 0;
    st->bldcnt = bldcnt;
    st->eva = (uint8_t)eva;
    st->evb = (uint8_t)evb;
    st->evy = (uint8_t)evy;
    st->windows = (uint8_t)(dispcnt >> 13);
    st->win0In = (dispcnt & (1 << 13)) ? (uint8_t)WindowInY(y, IO_WIN0V) : 0;
    st->win1In = (dispcnt & (1 << 14)) ? (uint8_t)WindowInY(y, IO_WIN1V) : 0;
    st->winin = PcIoRead16(IO_WININ);
    st->winout = PcIoRead16(IO_WINOUT);
    st->win0h = PcIoRead16(IO_WIN0H);
    st->win1h = PcIoRead16(IO_WIN1H);
    st->backdrop = Pal(0);
    st->x0 = (int16_t)xOff;
    st->x1 = (int16_t)(xOff + sLineW);
    st->bdX0 = (int16_t)(xOff + c0);
    st->bdX1 = (int16_t)(xOff + c1);
    st->margin = (int16_t)sMargin;
    st->bgMap = (uint8_t)sBgMapLine;
    for (i = 0; i < 4; i++)
    {
        int on = (sBgMapLine >> i) & 1;

        /* An h-blank effect may scroll the BG line by line: the GPU takes each line's own */
        st->mapHofs[i] = on ? (uint16_t)(PcIoRead16(IO_BG0HOFS + i * 4) & 0x1FF) : 0;
        st->mapVofs[i] = on ? (uint16_t)(PcIoRead16(IO_BG0VOFS + i * 4) & 0x1FF) : 0;
        st->mapFade[i] = on ? sMapFade[i] : 0;
    }
}

/*
 * BG palette in the texture's format, for the direct text BG path: sBgPal4 has every 16-color
 * bank's color 0 transparent, sBgPal8 only color 0. Rebuilt when the palette changes (a line
 * compares the game's palette with the copy it was built from).
 */
static uint16_t sBgPal4[256];
static uint16_t sBgPal8[256];
static uint16_t sBgPalCopy[512] __attribute__((aligned(4)));
/* Two 4bpp pixels (one byte of a tile row) per lookup, per 16-color bank */
static uint32_t sBgPal4x2[16][256];
static int sBgPalValid;
static uint16_t sDirectLine[PC_MAX_SCREEN_W + 16];

/* Profile counters (pc_host_3ds.c logs them) */
uint32_t gPcStatBgLines, gPcStatBgRows, gPcStatPalRebuilds, gPcStatEventLines;
static void InvalidateBgBlocks(void);
static void MapBanksChanged(uint32_t banks);

static uint32_t sPalCheckedWrites;

/* The lookup tables of BG palette `pal` (256 GBA colors) */
static void BuildBgPalTables(const uint16_t* pal, uint16_t* pal4, uint16_t* pal8, uint32_t (*pal4x2)[256])
{
    int i;

    for (i = 0; i < 256; i++)
    {
        uint16_t c = ToRgba5551((uint16_t)(pal[i] | PIXEL_OPAQUE));

        pal8[i] = i == 0 ? 0 : c;
        pal4[i] = (i & 15) == 0 ? 0 : c;
    }
    for (i = 0; i < 16 * 256; i++)
    {
        const uint16_t* bank = pal4 + (i >> 8) * 16;

        pal4x2[i >> 8][i & 0xFF] = bank[i & 15] | ((uint32_t)bank[(i >> 4) & 15] << 16);
    }
}

static void UpdateBgPalette(int y)
{
    const uint16_t* pal = (const uint16_t*)gPcPalram;
    int i;

    /* As with OAM: only at the top of the frame, or after something could have written it */
    if (sBgPalValid && y != 0 && gPcVideoWrites == sPalCheckedWrites)
        return;
    if (y != 0)
        gPcStatEventLines++;
    sPalCheckedWrites = gPcVideoWrites;
    if (sBgPalValid && PcSame32(sBgPalCopy, pal, sizeof(sBgPalCopy)))
        return;
    {
        /* The map textures redraw the cells of the BG banks that changed */
        uint32_t banks = 0;

        for (i = 0; i < 16; i++)
            if (!sBgPalValid || !PcSame32(sBgPalCopy + i * 16, pal + i * 16, 32))
                banks |= 1u << i;
        if (banks != 0)
            banks |= 1u << 16;
        MapBanksChanged(banks);
    }
    memcpy(sBgPalCopy, pal, sizeof(sBgPalCopy));
    gPcStatPalRebuilds++;
    /* The blocks hold colors of the old palette */
    InvalidateBgBlocks();
    BuildBgPalTables(pal, sBgPal4, sBgPal8, sBgPal4x2);
    for (i = 0; i < 256; i++)
        sObjPal8[i] = ToRgba8(pal[256 + i], 0);
    sBgPalValid = 1;
}

/*
 * Lines already written by a block of the direct text BG path. A block covers the lines of one
 * tile row (up to 8): each map entry and each tile is read once for all of them, instead of once
 * per line from memory that the 2DS's cache no longer holds. A line reuses the block only while
 * the BG's registers match the ones it was drawn with (a game effect that scrolls line by line
 * draws line by line); a palette change throws every block away.
 */
struct BgBlock
{
    int y0, y1;
    int buffer;
    uint16_t cnt, hofs, vofs;
    int16_t margin, lineW, xOff;
};
static struct BgBlock sBgBlock[4];

/* Pixel pairs: rows are 2-byte aligned only (ARMv6 stores a word at any address) */
typedef uint32_t PcU32Unaligned __attribute__((aligned(2), may_alias));

static void InvalidateBgBlocks(void)
{
    int i;

    for (i = 0; i < 4; i++)
        sBgBlock[i].y1 = 0;
}

/*
 * Copies a row of pixels into a layer row with aligned 32-bit stores: the 2DS writes memory
 * fastest as a run of words (a halfword costs as much as a word, measured)
 */
static inline void CopyRow16(uint16_t* dst, const uint16_t* src, int count)
{
    uint32_t* d;
    const PcU32Unaligned* s;

    if (((uintptr_t)dst & 2) != 0 && count > 0)
    {
        *dst++ = *src++;
        count--;
    }
    d = (uint32_t*)dst;
    s = (const PcU32Unaligned*)src;
    for (; count >= 8; count -= 8, d += 4, s += 4)
    {
        d[0] = s[0];
        d[1] = s[1];
        d[2] = s[2];
        d[3] = s[3];
    }
    for (; count >= 2; count -= 2)
        *d++ = *s++;
    if (count > 0)
        *(uint16_t*)d = *(const uint16_t*)s;
}

/* One tile column of a block: its tile row data in VRAM, flips and palette */
struct BgCell
{
    const uint8_t* tile;
    const uint32_t* pal2;
    uint8_t hflip, vflip;
};
static struct BgCell sBgCells[PC_MAX_SCREEN_W / 8 + 2];
/* A block row as tiles produce it: pixel k of tile column n at [8n + k] */
static uint16_t sBgRow[PC_MAX_SCREEN_W + 16] __attribute__((aligned(4)));

/*
 * Text BG without mosaic, straight into its texture rows (frame column xOff + x): whole tiles of
 * 8 pixels through the converted palette, two pixels per lookup. A block is drawn row by row:
 * each row goes out to the layer as one run of words, never row-hopping writes.
 */
static void RenderTextBgDirect(int bg, int y, int xOff)
{
    uint16_t cnt = PcIoRead16(IO_BG0CNT + bg * 2);
    uint16_t hofs = PcIoRead16(IO_BG0HOFS + bg * 4) & 0x1FF;
    uint16_t vofs = PcIoRead16(IO_BG0VOFS + bg * 4) & 0x1FF;
    struct BgBlock* b = &sBgBlock[bg];
    uint32_t charBase = ((cnt >> 2) & 3) * 0x4000;
    uint32_t screenBase = ((cnt >> 8) & 0x1F) * 0x800;
    int is8bpp = (cnt >> 7) & 1;
    int size = (cnt >> 14) & 3;
    int width = (size & 1) ? 512 : 256;
    int height = (size & 2) ? 512 : 256;
    int py = (y + vofs) & (height - 1);
    int ty0 = py & 7;
    int rows = 8 - ty0;
    uint32_t rowBase = screenBase + ((py & 255) >> 3) * 64;
    int start = (hofs - sMargin) & (width - 1);
    int first = start & 7;
    int tx = start & ~7;
    int cells = (sLineW + first + 7) >> 3;
    uint16_t* dst0 = PcHostBgLayer(bg) + (uint32_t)y * PC_FRAME_PITCH + (uint32_t)xOff;
    int k, r;

    if (y >= b->y0 && y < b->y1 && b->buffer == gPcLayerBuffer && b->cnt == cnt && b->hofs == hofs &&
        b->vofs == vofs && b->margin == sMargin && b->lineW == sLineW && b->xOff == xOff)
        return;

    if (rows > GBA_SCREEN_H - y)
        rows = GBA_SCREEN_H - y;
    if (py >= 256)
        rowBase += (width == 512) ? 0x1000 : 0x800;

    /* The map entries, once for the block */
    for (k = 0; k < cells; k++, tx = (tx + 8) & (width - 1))
    {
        uint32_t entryOffset = rowBase + ((tx & 255) >> 3) * 2;
        uint16_t entry;
        struct BgCell* c = &sBgCells[k];

        if (tx >= 256)
            entryOffset += 0x800;
        entry = *(const uint16_t*)(gPcVram + entryOffset);
        c->hflip = (entry >> 10) & 1;
        c->vflip = (entry >> 11) & 1;
        if (!is8bpp)
        {
            c->tile = gPcVram + VramMirror(charBase + (entry & 0x3FF) * 32);
            c->pal2 = sBgPal4x2[entry >> 12];
        }
        else
            c->tile = gPcVram + VramMirror(charBase + (entry & 0x3FF) * 64);
    }

    for (r = 0; r < rows; r++)
    {
        int ty = ty0 + r;
        PcU32Unaligned* w = (PcU32Unaligned*)sBgRow;

        if (!is8bpp)
        {
            for (k = 0; k < cells; k++, w += 4)
            {
                const struct BgCell* c = &sBgCells[k];
                uint32_t row = *(const uint32_t*)(c->tile + (c->vflip ? 7 - ty : ty) * 4);
                const uint32_t* p2 = c->pal2;

                if (row == 0)
                {
                    w[0] = w[1] = w[2] = w[3] = 0;
                    continue;
                }
                if (c->hflip)
                    row = ((row >> 28) & 0xF) | ((row >> 20) & 0xF0) | ((row >> 12) & 0xF00) |
                        ((row >> 4) & 0xF000) | ((row << 4) & 0xF0000) | ((row << 12) & 0xF00000) |
                        ((row << 20) & 0xF000000) | (row << 28);
                w[0] = p2[row & 0xFF];
                w[1] = p2[(row >> 8) & 0xFF];
                w[2] = p2[(row >> 16) & 0xFF];
                w[3] = p2[row >> 24];
            }
        }
        else
        {
            for (k = 0; k < cells; k++, w += 4)
            {
                const struct BgCell* c = &sBgCells[k];
                const uint32_t* t = (const uint32_t*)(c->tile + (c->vflip ? 7 - ty : ty) * 8);
                uint32_t lo = t[0], hi = t[1];

                if (c->hflip)
                {
                    uint32_t tmp = __builtin_bswap32(lo);

                    lo = __builtin_bswap32(hi);
                    hi = tmp;
                }
                w[0] = sBgPal8[lo & 0xFF] | ((uint32_t)sBgPal8[(lo >> 8) & 0xFF] << 16);
                w[1] = sBgPal8[(lo >> 16) & 0xFF] | ((uint32_t)sBgPal8[lo >> 24] << 16);
                w[2] = sBgPal8[hi & 0xFF] | ((uint32_t)sBgPal8[(hi >> 8) & 0xFF] << 16);
                w[3] = sBgPal8[(hi >> 16) & 0xFF] | ((uint32_t)sBgPal8[hi >> 24] << 16);
            }
        }
        CopyRow16(dst0 + r * PC_FRAME_PITCH, sBgRow + first, sLineW);
    }

    gPcStatBgLines++;
    gPcStatBgRows += (uint32_t)rows;
    b->y0 = y;
    b->y1 = y + rows;
    b->buffer = gPcLayerBuffer;
    b->cnt = cnt;
    b->hofs = hofs;
    b->vofs = vofs;
    b->margin = (int16_t)sMargin;
    b->lineW = (int16_t)sLineW;
    b->xOff = (int16_t)xOff;
}

/* ---------------------------------------------------------------- 3DS BG map textures */

/*
 * Text BGs without mosaic are kept whole, each in a texture of its full map (256 or 512 pixels a
 * side) that the GPU scrolls and wraps (gpu_3ds.c). At the top of a frame only the cells whose map
 * entry, tile graphics (gPcVramDirty) or 16-color palette bank changed are drawn again: scrolling
 * brings in a column or row of tiles, not a whole screen. The lines that come after something ran
 * in the middle of the frame (an h-blank interrupt or DMA may change the scroll, the palette or
 * VRAM per line) go back to drawing line by line (RenderTextBgDirect).
 */
struct BgMap
{
    uint16_t* tex;
    int w, h;
    uint16_t cnt;      /* BGxCNT it was drawn for */
    int valid;
    /* VRAM marked and palette banks changed since it was brought up to date (bank bit 16: any) */
    uint32_t dirty[PC_VRAM_DIRTY_WORDS];
    uint32_t banks;
    /* Map entries as drawn, row y at [64 * y] */
    uint16_t entries[64 * 64] __attribute__((aligned(4)));
    /* Cells out of view that changed: drawn when they come into view (bit 64 * y + x) */
    uint32_t stale[64 * 64 / 32];
    int staleCount;
    /* The BG palette its cells were drawn with; fadeRef: sFadeRef, the GPU applies the fade */
    uint16_t refPal[256] __attribute__((aligned(4)));
    int fadeRef;
};
static struct BgMap sBgMap[4];

/*
 * Palette fades (doors, cutscenes): every frame the game writes the BG palette as a fade of a
 * source palette it keeps in EWRAM (COLOR_DATA_BG_EWRAM2): color * k / 32 toward black or white,
 * on some 16-color banks. A map texture whose cells in view only use faded banks keeps the
 * source's colors and the GPU applies the fade (PcLineState.mapFade), instead of drawing all its
 * cells again on every frame of the fade (~7 ms on the 2DS). Only an exact match counts: each
 * faded bank must be the source bank faded the way the game does it.
 */
#define FADE_SOURCE_BG ((const uint16_t*)(gPcEwram + 0x35000 + 0x400))
static uint16_t sFadeRef[256] __attribute__((aligned(4)));  /* source on the faded banks */
static uint16_t sFadePal4[256], sFadePal8[256];
static uint32_t sFadePal4x2[16][256];
static int sFadeRefValid;
static uint32_t sFadeBanks;
static uint8_t sFadeCode;   /* PcLineState.mapFade of the faded maps, 0: no fade */
static uint16_t sFadeSeenPal[256] __attribute__((aligned(4)));
static uint16_t sFadeSeenSrc[256] __attribute__((aligned(4)));
static int sFadeSeen;

/* The game's fade of 5-bit channel c (ApplySpecialBackgroundFadingColor) */
static inline int FadeChannel(int c, int mode, int k)
{
    switch (mode)
    {
        case 0: return (c * k) >> 5;                  /* in */
        case 1: return c - ((c * k) >> 5);            /* out */
        case 2: return 31 - (((31 - c) * k) >> 5);    /* flash */
        default: return c + ((k * (31 - c)) >> 5);
    }
}

static int BankFaded(const uint16_t* pal, const uint16_t* src, int bank, int mode, int k)
{
    int j;

    for (j = bank * 16; j < bank * 16 + 16; j++)
    {
        int c = src[j];
        int f = FadeChannel(c & 31, mode, k) | (FadeChannel((c >> 5) & 31, mode, k) << 5) |
            (FadeChannel((c >> 10) & 31, mode, k) << 10);

        if ((pal[j] & 0x7FFF) != f)
            return 0;
    }
    return 1;
}

/* Top of the frame: is the BG palette a fade of the game's source palette, and on which banks */
static void UpdateFade(void)
{
    const uint16_t* pal = (const uint16_t*)gPcPalram;
    const uint16_t* src = FADE_SOURCE_BG;
    uint32_t changed = 0, banks, bestBanks = 0;
    int b, j, mode, k, count, bestCount = 0, bestMode = 0, bestK = 0, level;

    if (sFadeSeen && PcSame32(sFadeSeenPal, pal, 512) && PcSame32(sFadeSeenSrc, src, 512))
        return;
    memcpy(sFadeSeenPal, pal, 512);
    memcpy(sFadeSeenSrc, src, 512);
    sFadeSeen = 1;
    sFadeCode = 0;
    sFadeBanks = 0;

    for (b = 0; b < 16; b++)
        for (j = b * 16; j < b * 16 + 16; j++)
            if ((pal[j] ^ src[j]) & 0x7FFF)
                changed |= 1u << b;
    if (changed == 0)
        return;
    b = __builtin_ctz(changed);
    for (mode = 0; mode < 4; mode++)
    {
        for (k = 0; k <= 32; k++)
        {
            if (!BankFaded(pal, src, b, mode, k))
                continue;
            banks = 0;
            count = 0;
            for (j = 0; j < 16; j++)
            {
                if (BankFaded(pal, src, j, mode, k))
                {
                    banks |= 1u << j;
                    count += (changed >> j) & 1;
                }
            }
            if (count > bestCount)
            {
                bestCount = count;
                bestBanks = banks;
                bestMode = mode;
                bestK = k;
            }
        }
    }
    if (bestCount == 0)
        return;
    /* As a GPU factor: color * level / 32, toward black (in, out) or white (flash, the other) */
    level = (bestMode == 0 || bestMode == 2) ? bestK : 32 - bestK;
    if (level >= 32)
        return;
    sFadeCode = (uint8_t)(PC_FADE_ON | (bestMode >= 2 ? PC_FADE_WHITE : 0) | level);
    sFadeBanks = bestBanks;

    {
        uint16_t ref[256] __attribute__((aligned(4)));

        for (j = 0; j < 256; j++)
            ref[j] = ((bestBanks >> (j >> 4)) & 1) ? src[j] : pal[j];
        if (!sFadeRefValid || !PcSame32(sFadeRef, ref, 512))
        {
            memcpy(sFadeRef, ref, 512);
            BuildBgPalTables(sFadeRef, sFadePal4, sFadePal8, sFadePal4x2);
            sFadeRefValid = 1;
        }
    }
}

static void MapBanksChanged(uint32_t banks)
{
    int i;

    for (i = 0; i < 4; i++)
        sBgMap[i].banks |= banks;
}
/* BGs whose map the lines of this frame may use, until something runs mid-frame */
static int sMapLines;
static uint32_t sMapWrites;
static int sMapGpuWaited;
struct PcBgMapFrame gPcBgMap;
uint32_t gPcStatMapCells, gPcStatMapRows;

/* BGxCNT bits a map texture depends on: char base, 8bpp, screen base, size */
#define BGCNT_MAP_BITS 0xDF8C

/* Word of a tiled 8x8 block holding pixels (2p, ty) and (2p + 1, ty) (Z order) */
static const uint8_t sMortonWord[8][4] = {
    { 0, 2, 8, 10 }, { 1, 3, 9, 11 }, { 4, 6, 12, 14 }, { 5, 7, 13, 15 },
    { 16, 18, 24, 26 }, { 17, 19, 25, 27 }, { 20, 22, 28, 30 }, { 21, 23, 29, 31 },
};

static void DrawMapCell(struct BgMap* m, int cx, int cy, uint16_t entry, uint32_t charBase, int is8bpp)
{
    uint32_t* blk = (uint32_t*)(m->tex + ((uint32_t)cy * (uint32_t)(m->w >> 3) + (uint32_t)cx) * 64);
    int hflip = (entry >> 10) & 1;
    int vflip = (entry >> 11) & 1;
    int ty;

    if (!sMapGpuWaited)
    {
        /* The GPU may still be drawing the last frame from this texture */
        PC_PROF_PPU("ppu mapas");
        PcHostBgMapBegin();
        PC_PROF_PPU("mapas espera gpu");
        sMapGpuWaited = 1;
    }
    gPcStatMapCells++;

    if (!is8bpp)
    {
        const uint8_t* tile = gPcVram + VramMirror(charBase + (entry & 0x3FFu) * 32);
        const uint32_t* p2 = m->fadeRef ? sFadePal4x2[entry >> 12] : sBgPal4x2[entry >> 12];

        for (ty = 0; ty < 8; ty++)
        {
            uint32_t row = *(const uint32_t*)(tile + (vflip ? 7 - ty : ty) * 4);
            const uint8_t* mw = sMortonWord[ty];

            if (hflip)
                row = ((row >> 28) & 0xF) | ((row >> 20) & 0xF0) | ((row >> 12) & 0xF00) |
                    ((row >> 4) & 0xF000) | ((row << 4) & 0xF0000) | ((row << 12) & 0xF00000) |
                    ((row << 20) & 0xF000000) | (row << 28);
            blk[mw[0]] = p2[row & 0xFF];
            blk[mw[1]] = p2[(row >> 8) & 0xFF];
            blk[mw[2]] = p2[(row >> 16) & 0xFF];
            blk[mw[3]] = p2[row >> 24];
        }
    }
    else
    {
        const uint8_t* tile = gPcVram + VramMirror(charBase + (entry & 0x3FFu) * 64);
        const uint16_t* p8 = m->fadeRef ? sFadePal8 : sBgPal8;

        for (ty = 0; ty < 8; ty++)
        {
            const uint32_t* t = (const uint32_t*)(tile + (vflip ? 7 - ty : ty) * 8);
            uint32_t lo = t[0], hi = t[1];
            const uint8_t* mw = sMortonWord[ty];

            if (hflip)
            {
                uint32_t tmp = __builtin_bswap32(lo);

                lo = __builtin_bswap32(hi);
                hi = tmp;
            }
            blk[mw[0]] = p8[lo & 0xFF] | ((uint32_t)p8[(lo >> 8) & 0xFF] << 16);
            blk[mw[1]] = p8[(lo >> 16) & 0xFF] | ((uint32_t)p8[lo >> 24] << 16);
            blk[mw[2]] = p8[hi & 0xFF] | ((uint32_t)p8[(hi >> 8) & 0xFF] << 16);
            blk[mw[3]] = p8[(hi >> 16) & 0xFF] | ((uint32_t)p8[hi >> 24] << 16);
        }
    }
}

static inline int TileDirty(const uint32_t* dirty, uint32_t address, int is8bpp)
{
    uint32_t bit = VramMirror(address) >> 5;

    if ((dirty[bit >> 5] >> (bit & 31)) & 1)
        return 1;
    bit++;
    return is8bpp && bit < PC_VRAM_SIZE / 32 && ((dirty[bit >> 5] >> (bit & 31)) & 1);
}

/* Changed tiles of an 8bpp BG (bit per tile) */
static uint32_t sTileDirty8[1024 / 32];

/* Brings BG bg's map texture up to date; 0 if the BG can't use one */
static int UpdateBgMap(int bg)
{
    struct BgMap* m = &sBgMap[bg];
    uint16_t cnt = PcIoRead16(IO_BG0CNT + bg * 2);
    int size = (cnt >> 14) & 3;
    int w = (size & 1) ? 512 : 256;
    int h = (size & 2) ? 512 : 256;
    uint32_t charBase = ((cnt >> 2) & 3) * 0x4000;
    uint32_t screenBase = ((cnt >> 8) & 0x1F) * 0x800;
    int is8bpp = (cnt >> 7) & 1;
    int full, anyDirty = 0, banks, cx, cy, i;
    int hofs, vofs, vx0, vy0, vw, vh;
    const uint32_t* tileDirty = NULL;

    if (m->tex == NULL || m->w != w || m->h != h)
    {
        /* A new texture: the GPU must be done with the old one */
        if (!sMapGpuWaited)
        {
            PcHostBgMapBegin();
            sMapGpuWaited = 1;
        }
        m->tex = PcHostBgMapTexture(bg, w, h);
        m->w = w;
        m->h = h;
        m->valid = 0;
        if (m->tex == NULL)
            return 0;
    }
    full = !m->valid || ((m->cnt ^ cnt) & BGCNT_MAP_BITS) != 0;
    {
        /* Only the VRAM its tiles can come from (sprite DMA marks VRAM every frame) */
        uint32_t end = charBase + (is8bpp ? 0x10000u : 0x8000u);
        uint32_t w0 = charBase >> 10, w1 = end >> 10;

        for (i = (int)w0; i < (int)w1 && i < PC_VRAM_DIRTY_WORDS; i++)
            anyDirty |= m->dirty[i] != 0;
        /* Past the end of VRAM the tiles come from its mirror */
        for (i = 0; end > PC_VRAM_SIZE && i < (int)((end - PC_VRAM_SIZE) >> 10); i++)
            anyDirty |= m->dirty[(0x10000 >> 10) + i] != 0;
    }
    if (anyDirty)
    {
        /* Which of the 1024 tiles changed: a bit per tile, looked up per map entry */
        if (!is8bpp)
            tileDirty = &m->dirty[charBase >> 10];
        else
        {
            uint32_t t;

            memset(sTileDirty8, 0, sizeof(sTileDirty8));
            for (t = 0; t < 1024; t++)
                if (TileDirty(m->dirty, charBase + t * 64, 1))
                    sTileDirty8[t >> 5] |= 1u << (t & 31);
            tileDirty = sTileDirty8;
        }
    }
    hofs = PcIoRead16(IO_BG0HOFS + bg * 4) & (uint16_t)(w - 1);
    vofs = PcIoRead16(IO_BG0VOFS + bg * 4) & (uint16_t)(h - 1);
    /* Cells this frame shows (a tile more on each side for the partial ones) */
    vx0 = ((hofs - sMargin) & (w - 1)) >> 3;
    vy0 = vofs >> 3;
    vw = (sLineW + 15) >> 3;
    vh = (GBA_SCREEN_H + 15) >> 3;
    if (full)
    {
        memset(m->stale, 0, sizeof(m->stale));
        m->staleCount = 0;
    }

    /* The palette the cells are drawn with: the fade's source if the cells in view allow it */
    {
        int useFade = 0;
        const uint16_t* target = sBgPalCopy;

        if (sFadeCode != 0)
        {
            uint32_t used = 0;

            if (is8bpp)
                used = 0xFFFF;
            else
            {
                int ox, oy;

                for (oy = 0; oy < vh && oy < (h >> 3); oy++)
                {
                    int ry = (vy0 + oy) & ((h >> 3) - 1);

                    for (ox = 0; ox < vw && ox < (w >> 3); ox++)
                    {
                        int rx = (vx0 + ox) & ((w >> 3) - 1);
                        int sb = (rx >> 5) + (ry >> 5) * (size == 3 ? 2 : 1);
                        uint32_t address = VramMirror(screenBase + (uint32_t)sb * 0x800 +
                            (uint32_t)(ry & 31) * 64 + (uint32_t)(rx & 31) * 2);

                        used |= 1u << (*(const uint16_t*)(gPcVram + address) >> 12);
                    }
                }
            }
            useFade = (used & ~sFadeBanks) == 0;
        }
        if (useFade)
            target = sFadeRef;
        banks = 0;
        for (i = 0; i < 16; i++)
            if (!PcSame32(m->refPal + i * 16, target + i * 16, 32))
                banks |= 1 << i;
        if (is8bpp && banks)
            banks = 0xFFFF;
        memcpy(m->refPal, target, sizeof(m->refPal));
        m->fadeRef = useFade;
        sMapFade[bg] = useFade ? sFadeCode : 0;
    }

    for (cy = 0; cy < (h >> 3); cy++)
    {
        for (cx = 0; cx < (w >> 3); cx += 32)
        {
            /* One screenblock row of 32 entries */
            int sb = (cx >> 5) + (cy >> 5) * (size == 3 ? 2 : 1);
            uint32_t address = VramMirror(screenBase + (uint32_t)sb * 0x800 + (uint32_t)(cy & 31) * 64);
            const uint16_t* src = (const uint16_t*)(gPcVram + address);
            uint16_t* seen = &m->entries[cy * 64 + cx];
            int k;

            if (!full && !banks && PcSame32(seen, src, 64))
            {
                uint32_t hit = 0;

                if (!anyDirty)
                    continue;
                /* Same entries: only a changed tile matters (an animated one, mostly) */
                for (k = 0; k < 32; k++)
                    hit |= tileDirty[(src[k] & 0x3FFu) >> 5] >> (src[k] & 31);
                if (!(hit & 1))
                    continue;
            }
            gPcStatMapRows++;
            for (k = 0; k < 32; k++)
            {
                uint16_t entry = src[k];

                if (full || entry != seen[k] || ((banks >> (entry >> 12)) & 1) ||
                    (anyDirty && ((tileDirty[(entry & 0x3FFu) >> 5] >> (entry & 31)) & 1)))
                {
                    int x = cx + k;
                    uint32_t bit = (uint32_t)(cy * 64 + x);

                    seen[k] = entry;
                    if (((x - vx0) & ((w >> 3) - 1)) < vw && ((cy - vy0) & ((h >> 3) - 1)) < vh)
                    {
                        DrawMapCell(m, x, cy, entry, charBase, is8bpp);
                        if ((m->stale[bit >> 5] >> (bit & 31)) & 1)
                        {
                            m->stale[bit >> 5] &= ~(1u << (bit & 31));
                            m->staleCount--;
                        }
                    }
                    else if (!((m->stale[bit >> 5] >> (bit & 31)) & 1))
                    {
                        m->stale[bit >> 5] |= 1u << (bit & 31);
                        m->staleCount++;
                    }
                }
            }
        }
    }

    /* Changed cells that came into view since */
    if (m->staleCount > 0)
    {
        int ox, oy;

        for (oy = 0; oy < vh && oy < (h >> 3); oy++)
        {
            cy = (vy0 + oy) & ((h >> 3) - 1);
            for (ox = 0; ox < vw && ox < (w >> 3); ox++)
            {
                uint32_t bit;

                cx = (vx0 + ox) & ((w >> 3) - 1);
                bit = (uint32_t)(cy * 64 + cx);
                if (!((m->stale[bit >> 5] >> (bit & 31)) & 1))
                    continue;
                DrawMapCell(m, cx, cy, m->entries[cy * 64 + cx], charBase, is8bpp);
                m->stale[bit >> 5] &= ~(1u << (bit & 31));
                m->staleCount--;
            }
        }
    }

    memset(m->dirty, 0, sizeof(m->dirty));
    m->banks = 0;
    m->cnt = cnt;
    m->valid = 1;
    gPcBgMap.hofs[bg] = (uint16_t)hofs;
    gPcBgMap.vofs[bg] = (uint16_t)vofs;
    return 1;
}
#endif

#if defined(PC_HOST_3DS) || defined(MZM_VRAM_CHECK)
/*
 * Check of the VRAM marks: a copy of BG VRAM follows what was marked, and a slice of it per frame
 * is compared with VRAM (the 3DS: 4 KB, all of it in 16 frames; MZM_VRAM_CHECK: all of it every
 * frame). A change nobody marked is marked now, late, and logged once per place unless it is a
 * tilemap (the maps compare their entries themselves).
 */
#define BG_VRAM_SIZE 0x10000
#ifdef PC_HOST_3DS
#define VRAM_CHECK_SLICE 0x1000
#else
#define VRAM_CHECK_SLICE BG_VRAM_SIZE
#endif
static uint8_t sVramSeen[BG_VRAM_SIZE] __attribute__((aligned(4)));
static uint32_t sVramReported[BG_VRAM_SIZE / 32 / 32];
static uint32_t sVramCheckPos;
static uint32_t sPpuFrame;
uint32_t gPcStatVramUnmarked;

static int InTilemap(uint32_t address)
{
    int i;

    for (i = 0; i < 4; i++)
    {
        uint16_t cnt = PcIoRead16(IO_BG0CNT + i * 2);
        uint32_t base = ((cnt >> 8) & 0x1F) * 0x800;
        uint32_t size = 0x800u << (((cnt >> 14) & 3) == 3 ? 2 : ((cnt >> 14) & 3) ? 1 : 0);

        if (address >= base && address < base + size)
            return 1;
    }
    return 0;
}

static void CheckVramMarks(void)
{
    uint32_t word, chunk, end;
    uint32_t runStart = 0, runEnd = 0;
    int run = 0;

    sPpuFrame++;
    /* The copy takes what was marked */
    for (word = 0; word < BG_VRAM_SIZE / 32 / 32; word++)
    {
        uint32_t bits = gPcVramDirty[word];

        while (bits != 0)
        {
            int b = __builtin_ctz(bits);

            bits &= bits - 1;
            chunk = (word * 32 + (uint32_t)b) * 32;
            memcpy(sVramSeen + chunk, gPcVram + chunk, 32);
        }
    }

    end = sVramCheckPos + VRAM_CHECK_SLICE;
    for (chunk = sVramCheckPos; chunk < end; chunk += 32)
    {
        uint32_t bit = chunk >> 5;

        if (PcSame32(sVramSeen + chunk, gPcVram + chunk, 32))
            continue;
        memcpy(sVramSeen + chunk, gPcVram + chunk, 32);
        gPcVramDirty[bit >> 5] |= 1u << (bit & 31);
        gPcStatVramUnmarked++;
        if (InTilemap(chunk) || ((sVramReported[bit >> 5] >> (bit & 31)) & 1))
            continue;
        sVramReported[bit >> 5] |= 1u << (bit & 31);
        if (run && chunk == runEnd)
            runEnd = chunk + 32;
        else
        {
            if (run)
                PPU_LOG("VRAM escrita sin marcar: 0x%05lX-0x%05lX (cuadro %lu)", (unsigned long)runStart,
                    (unsigned long)runEnd - 1, (unsigned long)sPpuFrame);
            run = 1;
            runStart = chunk;
            runEnd = chunk + 32;
        }
    }
    if (run)
        PPU_LOG("VRAM escrita sin marcar: 0x%05lX-0x%05lX (cuadro %lu)", (unsigned long)runStart,
            (unsigned long)runEnd - 1, (unsigned long)sPpuFrame);
    sVramCheckPos = end & (BG_VRAM_SIZE - 1);
}
#endif

#ifdef PC_HOST_3DS
/* Draws the changed cells out of the frame's view that line y shows with scroll (hofs, vofs) */
static void FlushStaleLine(int bg, int y, int hofs, int vofs)
{
    struct BgMap* m = &sBgMap[bg];
    uint32_t charBase = ((m->cnt >> 2) & 3) * 0x4000;
    int is8bpp = (m->cnt >> 7) & 1;
    int cols = m->w >> 3;
    int cy = ((y + vofs) & (m->h - 1)) >> 3;
    int cx0 = ((hofs - sMargin) & (m->w - 1)) >> 3;
    int n = (sLineW + 15) >> 3;
    int k;

    for (k = 0; k < n && k < cols && m->staleCount > 0; k++)
    {
        int cx = (cx0 + k) & (cols - 1);
        uint32_t bit = (uint32_t)(cy * 64 + cx);

        if (!((m->stale[bit >> 5] >> (bit & 31)) & 1))
            continue;
        DrawMapCell(m, cx, cy, m->entries[cy * 64 + cx], charBase, is8bpp);
        m->stale[bit >> 5] &= ~(1u << (bit & 31));
        m->staleCount--;
    }
}

/*
 * Cells out of view at the top of the frame may be stale: a line scrolled away from that view
 * (an h-blank effect) only takes the map if there are none.
 */
static int MapLineInView(int bg, int y)
{
    const struct BgMap* m = &sBgMap[bg];

    /* A register DMA isn't a video write: the BG's setup is checked here, on every line */
    if (((PcIoRead16(IO_BG0CNT + bg * 2) ^ m->cnt) & BGCNT_MAP_BITS) != 0 || BgMosaic(bg))
    {
        sMapLines &= ~(1 << bg);
        return 0;
    }
    if (m->staleCount == 0)
        return 1;
    {
        int hofs = PcIoRead16(IO_BG0HOFS + bg * 4) & (m->w - 1);
        int vofs = PcIoRead16(IO_BG0VOFS + bg * 4) & (m->h - 1);

        /* The line looks elsewhere (a scroll wave): the cells it shows come up to date */
        if (hofs != gPcBgMap.hofs[bg] || vofs != gPcBgMap.vofs[bg])
            FlushStaleLine(bg, y, hofs, vofs);
    }
    return 1;
}

/* VRAM [start, end) marked since the top of the frame (1 KB granularity: the ranges are aligned) */
static int VramMarkedSinceTop(uint32_t start, uint32_t end)
{
    uint32_t i;

    for (i = start >> 10; i < (end >> 10); i++)
    {
        /* Past the end of VRAM: its mirror */
        uint32_t w = i < PC_VRAM_DIRTY_WORDS ? i : (0x10000 >> 10) + (i - PC_VRAM_DIRTY_WORDS) % (0x8000 >> 10);

        if (gPcVramDirty[w] != 0)
            return 1;
    }
    return 0;
}

/*
 * Something ran in the middle of the frame (an h-blank DMA or interrupt): the map texture still
 * holds if what it was drawn from is unchanged. Scroll changes are fine, the lines carry their own.
 */
static int BgMapStillValid(int bg)
{
    const struct BgMap* m = &sBgMap[bg];
    uint16_t cnt = PcIoRead16(IO_BG0CNT + bg * 2);
    int is8bpp = (cnt >> 7) & 1;
    int size = (cnt >> 14) & 3;
    uint32_t charBase = ((cnt >> 2) & 3) * 0x4000;
    uint32_t screenBase = ((cnt >> 8) & 0x1F) * 0x800;

    if (((m->cnt ^ cnt) & BGCNT_MAP_BITS) != 0 || BgMosaic(bg))
        return 0;
    if (m->banks & (is8bpp ? (1u << 16) : 0xFFFFu))
        return 0;
    if (VramMarkedSinceTop(charBase, charBase + (is8bpp ? 0x10000u : 0x8000u)))
        return 0;
    return !VramMarkedSinceTop(screenBase, screenBase + (0x800u << (size == 3 ? 2 : size ? 1 : 0)));
}

/* Top of a frame: the maps take note of what changed, then the ones this frame shows are updated */
static void UpdateBgMaps(uint16_t dispcnt)
{
    int mode = dispcnt & 7;
    int i, w;

    CheckVramMarks();
    for (i = 0; i < 4; i++)
        for (w = 0; w < PC_VRAM_DIRTY_WORDS; w++)
            sBgMap[i].dirty[w] |= gPcVramDirty[w];
    memset(gPcVramDirty, 0, sizeof(gPcVramDirty));
    PC_PROF_PPU("mapas marcas");

    sMapLines = 0;
    sMapGpuWaited = 0;
    if (dispcnt & (1 << 7))
        return;
    UpdateFade();
    for (i = 0; i < 4; i++)
    {
        if (!((dispcnt >> (8 + i)) & 1) || BgMosaic(i))
            continue;
        if (!(mode == 0 || (mode == 1 && i < 2)))
            continue;
        if (UpdateBgMap(i))
            sMapLines |= 1 << i;
    }
    sMapWrites = gPcVideoWrites;
}

static void LayerForcedBlank(int y, int xOff)
{
    struct PcLineState* st = &gPcLineState[y];

    memset(st, 0, sizeof(*st));
    st->forcedBlank = 1;
    st->x0 = (int16_t)xOff;
    st->x1 = (int16_t)(xOff + sLineW);
}
#endif

/* ---------------------------------------------------------------- Composition */

static inline uint16_t BlendAlpha(uint16_t a, uint16_t b, int eva, int evb)
{
    int r = ((a & 0x1F) * eva + (b & 0x1F) * evb) >> 4;
    int g = (((a >> 5) & 0x1F) * eva + ((b >> 5) & 0x1F) * evb) >> 4;
    int bl = (((a >> 10) & 0x1F) * eva + ((b >> 10) & 0x1F) * evb) >> 4;

    if (r > 31) r = 31;
    if (g > 31) g = 31;
    if (bl > 31) bl = 31;
    return (uint16_t)(r | (g << 5) | (bl << 10));
}

static inline uint16_t Brighten(uint16_t c, int evy)
{
    int r = c & 0x1F, g = (c >> 5) & 0x1F, b = (c >> 10) & 0x1F;

    r += ((31 - r) * evy) >> 4;
    g += ((31 - g) * evy) >> 4;
    b += ((31 - b) * evy) >> 4;
    return (uint16_t)(r | (g << 5) | (b << 10));
}

static inline uint16_t Darken(uint16_t c, int evy)
{
    int r = c & 0x1F, g = (c >> 5) & 0x1F, b = (c >> 10) & 0x1F;

    r -= (r * evy) >> 4;
    g -= (g * evy) >> 4;
    b -= (b * evy) >> 4;
    return (uint16_t)(r | (g << 5) | (b << 10));
}

static void UpdateAffineLatches(int y)
{
    int i;

    for (i = 0; i < 2; i++)
    {
        uint32_t regX = PcIoRead32(IO_BG2X + i * 0x10);
        uint32_t regY = PcIoRead32(IO_BG2Y + i * 0x10);

        /* Reload at the top of the frame, or whenever the game rewrites the registers */
        if (y == 0 || regX != sAffineLastRegX[i])
            sAffineX[i] = SignExtend28(regX);
        if (y == 0 || regY != sAffineLastRegY[i])
            sAffineY[i] = SignExtend28(regY);

        sAffineLastRegX[i] = regX;
        sAffineLastRegY[i] = regY;
    }
}

static void AdvanceAffineLatches(void)
{
    int i;

    for (i = 0; i < 2; i++)
    {
        sAffineX[i] += (int16_t)PcIoRead16(IO_BG2PA + i * 0x10 + 2); /* PB */
        sAffineY[i] += (int16_t)PcIoRead16(IO_BG2PA + i * 0x10 + 6); /* PD */
    }
}

static void RenderLine(int y, PcPixel* dst, int xOff, int clipLeft, int clipRight)
{
    uint16_t dispcnt = PcIoRead16(IO_DISPCNT);
    int mode = dispcnt & 7;
    uint16_t bldcnt = PcIoRead16(IO_BLDCNT);
    uint16_t bldalpha = PcIoRead16(IO_BLDALPHA);
    int effect = (bldcnt >> 6) & 3;
    int eva = bldalpha & 0x1F;
    int evb = (bldalpha >> 8) & 0x1F;
    int evy = PcIoRead16(IO_BLDY) & 0x1F;
    uint16_t backdrop = Pal(0);
    int bgEnabled[4] = { 0, 0, 0, 0 };
    int bgPriority[4];
    int windows;
    int p, i, x;

    if (eva > 16) eva = 16;
    if (evb > 16) evb = 16;
    if (evy > 16) evy = 16;

    UpdateAffineLatches(y);
#ifdef PC_HOST_3DS
    if (y == 0)
    {
        /* A new frame: VRAM may have changed since the blocks of this layer set were drawn */
        InvalidateBgBlocks();
        UpdateBgPalette(0);
        sObjGpuFrame = ObjGpuUsable(dispcnt);
        gPcObjGpu = sObjGpuFrame;
        gPcObjDrawCount = 0;
        if (!sObjGpuFrame)
            gPcStatObjCpuFrames++;
        PC_PROF_PPU("mapas paleta");
        UpdateBgMaps(dispcnt);
        PC_PROF_PPU("ppu mapas");
    }
    else if (sMapLines != 0 && gPcVideoWrites != sMapWrites)
    {
        /* The palette first: a change there shows in the maps' banks */
        UpdateBgPalette(y);
        sMapWrites = gPcVideoWrites;
        for (i = 0; i < 4; i++)
            if (((sMapLines >> i) & 1) && !BgMapStillValid(i))
                sMapLines &= ~(1 << i);
    }
#elif defined(MZM_VRAM_CHECK)
    if (y == 0)
    {
        CheckVramMarks();
        memset(gPcVramDirty, 0, sizeof(gPcVramDirty));
    }
#endif

    /* Forced blank shows white */
    if (dispcnt & (1 << 7))
    {
#ifdef PC_HOST_3DS
        LayerForcedBlank(y, xOff);
#endif
        for (x = 0; x < sLineW; x++)
            dst[x] = PC_PIXEL_WHITE;
        AdvanceAffineLatches();
        return;
    }

#ifdef PC_HOST_3DS
    sBgDirect = 0;
    sBgMapLine = 0;
    UpdateBgPalette(y);
#endif
    for (i = 0; i < 4; i++)
    {
        int enabled = (dispcnt >> (8 + i)) & 1;

        switch (mode)
        {
            case 0: break;
            case 1: enabled &= i <= 2; break;
            case 2: enabled &= i >= 2; break;
            default: enabled &= i == 2; break;
        }

        bgEnabled[i] = enabled;
        bgPriority[i] = PcIoRead16(IO_BG0CNT + i * 2) & 3;

        if (!enabled)
            continue;

#ifdef PC_HOST_3DS
        if (((sMapLines >> i) & 1) && MapLineInView(i, y))
        {
            /* From the BG's map texture */
            sBgMapLine |= 1 << i;
            if (!gPcPpuCpuCompose)
                continue;
        }
        else if ((mode == 0 || (mode == 1 && i < 2)) && !BgMosaic(i))
        {
            RenderTextBgDirect(i, y, xOff);
            sBgDirect |= 1 << i;
            /* Debug composition on the CPU: it reads the regular line too */
            if (!gPcPpuCpuCompose)
                continue;
        }
#endif
        if (mode >= 3)
            RenderBitmapBg(mode, y);
        else if ((mode == 1 && i == 2) || (mode == 2))
            RenderAffineBg(i, y);
        else
            RenderTextBg(i, y);

        ApplyBgMosaicH(i);
    }
    PC_PROF_PPU("ppu fondos");

#ifdef PC_HOST_3DS
    if (gPcPpuCpuCompose)
#endif
    {
        memset(sObjLine, 0, sizeof(sObjLine));
        memset(sObjSemi, 0, sizeof(sObjSemi));
        memset(sObjWindow, 0, sizeof(sObjWindow));
        memset(sObjHud, 0, sizeof(sObjHud));
    }
    sAnySemi = 0;
    sObjPrioMask = 0;
    sObjMinX = PC_MAX_SCREEN_W;
    sObjMaxX = -1;
    if (dispcnt & (1 << 12))
        RenderSprites(y);
    PC_PROF_PPU("ppu sprites");

#ifdef PC_HOST_3DS
    /* The GPU composes the layers */
    LayerOutput(y, xOff, clipLeft, clipRight, dispcnt, bgEnabled, bgPriority, bldcnt, eva, evb, evy);
    PC_PROF_PPU("ppu capas");
    if (!gPcPpuCpuCompose)
    {
        AdvanceAffineLatches();
        return;
    }
#else
    (void)xOff;
#endif

    windows = (dispcnt & 0xE000) != 0;
    if (windows)
        ComputeWindows(y);
    PC_PROF_PPU("ppu ventanas");

    /*
     * Back to front, layer by layer: lower priority first; on equal priority the higher BG index
     * first, and the sprites over the BGs. Each pixel keeps the two topmost visible colors.
     */
    for (x = 0; x < sLineW; x++)
    {
        sTopColor[x] = backdrop;
        sSecondColor[x] = backdrop;
        sTopLayer[x] = LAYER_BD;
        sSecondLayer[x] = LAYER_BD;
    }

    for (p = 3; p >= 0; p--)
    {
        for (i = 3; i >= 0; i--)
        {
            const uint16_t* line = sBgLine[i];
            uint8_t bit = (uint8_t)(1 << i);

            if (!bgEnabled[i] || bgPriority[i] != p)
                continue;

            for (x = 0; x < sLineW; x++)
            {
                uint16_t c = line[x];

                if (!(c & PIXEL_OPAQUE) || (windows && !(sWindowMask[x] & bit)))
                    continue;
                sSecondColor[x] = sTopColor[x];
                sSecondLayer[x] = sTopLayer[x];
                sTopColor[x] = c & 0x7FFF;
                sTopLayer[x] = (uint8_t)i;
            }
        }

        if (!(sObjPrioMask & (1 << p)))
            continue;
        for (x = sObjMinX; x <= sObjMaxX; x++)
        {
            uint16_t c = sObjLine[x];

            if (!(c & PIXEL_OPAQUE) || sObjPrio[x] != p || (windows && !(sWindowMask[x] & (1 << LAYER_OBJ))))
                continue;
            sSecondColor[x] = sTopColor[x];
            sSecondLayer[x] = sTopLayer[x];
            sTopColor[x] = c & 0x7FFF;
            sTopLayer[x] = LAYER_OBJ;
        }
    }

    if (effect == 0 && !sAnySemi)
    {
        /* Nothing blends on this line */
        for (x = 0; x < sLineW; x++)
            dst[x] = PcPixelFromGba(sTopColor[x]);
    }
    else
    {
        for (x = 0; x < sLineW; x++)
        {
            int topLayer = sTopLayer[x];
            uint16_t topColor = sTopColor[x];
            uint16_t color = topColor;

            if (!windows || (sWindowMask[x] & (1 << 5)))
            {
                int topIsFirstTarget = (bldcnt >> topLayer) & 1;
                int secondIsTarget = (bldcnt >> (8 + sSecondLayer[x])) & 1;

                if (topLayer == LAYER_OBJ && sObjSemi[x] && secondIsTarget)
                    color = BlendAlpha(topColor, sSecondColor[x], eva, evb);
                else if (topIsFirstTarget)
                {
                    if (effect == 1 && secondIsTarget)
                        color = BlendAlpha(topColor, sSecondColor[x], eva, evb);
                    else if (effect == 2)
                        color = Brighten(topColor, evy);
                    else if (effect == 3)
                        color = Darken(topColor, evy);
                }
            }
            dst[x] = PcPixelFromGba(color);
        }
    }

    /* Past the edges of the room or camera area the wide view shows black, except the HUD */
    for (x = 0; x < sLineW && x - sMargin < clipLeft; x++)
        if (!(sTopLayer[x] == LAYER_OBJ && sObjHud[x]))
            dst[x] = PC_PIXEL_BLACK;
    for (x = clipRight + sMargin; x < sLineW; x++)
        if (x >= 0 && !(sTopLayer[x] == LAYER_OBJ && sObjHud[x]))
            dst[x] = PC_PIXEL_BLACK;

    AdvanceAffineLatches();
    PC_PROF_PPU("ppu mezcla");
}

void PcPpuRenderLine(int y, PcPixel* dst)
{
    int barW = (gPcScreenW - GBA_SCREEN_W) / 2;
    int x;

    /* Since the last line: the game's h-blank interrupt, h-blank DMA and VCOUNT */
    PC_PROF_PPU("hblank y dma");

    if (gPcWideActive)
    {
        sMargin = gPcWideMargin;
        sLineW = GBA_SCREEN_W + 2 * sMargin;
        RenderLine(y, dst, 0, gPcWideClipLeft, gPcWideClipRight);
        return;
    }

    /* Regular 240 pixel screen, centered between black bars */
    sMargin = 0;
    sLineW = GBA_SCREEN_W;
    for (x = 0; x < barW; x++)
    {
        dst[x] = PC_PIXEL_BLACK;
        dst[gPcScreenW - 1 - x] = PC_PIXEL_BLACK;
    }
    RenderLine(y, dst + barW, barW, -GBA_SCREEN_W, GBA_SCREEN_W * 2);
}
