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
static uint8_t sTopIsHud[PC_MAX_SCREEN_W];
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

static inline uint8_t Vram8(uint32_t offset)
{
    return gPcVram[offset % PC_VRAM_SIZE];
}

static inline uint16_t Vram16(uint32_t offset)
{
    offset %= PC_VRAM_SIZE;
    return *(uint16_t*)(gPcVram + (offset & ~1u));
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
    uint16_t* out = sBgLine[bg];
    int x;

    for (x = 0; x < sLineW; x++)
    {
        int px = (x - sMargin + hofs) & (width - 1);
        uint32_t block = 0;
        uint32_t entryOffset;
        uint16_t entry;
        int tile, tx, ty, colorIndex;

        if (px >= 256)
            block += 1;
        if (py >= 256)
            block += (width == 512) ? 2 : 1;

        entryOffset = screenBase + block * 0x800 + (((py & 255) >> 3) * 32 + ((px & 255) >> 3)) * 2;
        entry = Vram16(entryOffset);

        tile = entry & 0x3FF;
        tx = px & 7;
        ty = py & 7;
        if (entry & (1 << 10))
            tx = 7 - tx;
        if (entry & (1 << 11))
            ty = 7 - ty;

        if (is8bpp)
        {
            colorIndex = Vram8(charBase + tile * 64 + ty * 8 + tx);
            out[x] = colorIndex ? (Pal(colorIndex) | PIXEL_OPAQUE) : 0;
        }
        else
        {
            uint8_t byte = Vram8(charBase + tile * 32 + ty * 4 + tx / 2);
            colorIndex = (tx & 1) ? (byte >> 4) : (byte & 0xF);
            out[x] = colorIndex ? (Pal((entry >> 12) * 16 + colorIndex) | PIXEL_OPAQUE) : 0;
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

static const uint8_t sObjSizes[3][4][2] = {
    { { 8, 8 }, { 16, 16 }, { 32, 32 }, { 64, 64 } }, /* square */
    { { 16, 8 }, { 32, 8 }, { 32, 16 }, { 64, 32 } }, /* horizontal */
    { { 8, 16 }, { 8, 32 }, { 16, 32 }, { 32, 64 } }, /* vertical */
};

static void RenderSprites(int y)
{
    uint16_t dispcnt = PcIoRead16(IO_DISPCNT);
    int mapping1D = (dispcnt >> 6) & 1;
    int bitmapMode = (dispcnt & 7) >= 3;
    int i;

    for (i = 0; i < 128; i++)
    {
        uint16_t* oam = (uint16_t*)(gPcOam + i * 8);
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
        int x;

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

        for (x = 0; x < boundW; x++)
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

            screenX += sMargin;

            if (objMode == 2)
            {
                sObjWindow[screenX] = 1;
                continue;
            }

            /* Lower OAM index wins on equal priority, so only replace with strictly better priority */
            if ((sObjLine[screenX] & PIXEL_OPAQUE) && sObjPrio[screenX] <= priority)
                continue;

            sObjLine[screenX] = color | PIXEL_OPAQUE;
            sObjPrio[screenX] = (uint8_t)priority;
            sObjSemi[screenX] = objMode == 1;
            sObjHud[screenX] = i < gPcHudOamCount;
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

/* ---------------------------------------------------------------- Composition */

static inline uint32_t ToRgba(uint16_t c)
{
    uint32_t r = c & 0x1F;
    uint32_t g = (c >> 5) & 0x1F;
    uint32_t b = (c >> 10) & 0x1F;

    r = (r << 3) | (r >> 2);
    g = (g << 3) | (g >> 2);
    b = (b << 3) | (b >> 2);
    return 0xFF000000 | (b << 16) | (g << 8) | r;
}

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

static void RenderLine(int y, uint32_t* dst, int clipLeft, int clipRight)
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
    int order[4];
    int orderCount = 0;
    int p, i, x;

    if (eva > 16) eva = 16;
    if (evb > 16) evb = 16;
    if (evy > 16) evy = 16;

    UpdateAffineLatches(y);

    /* Forced blank shows white */
    if (dispcnt & (1 << 7))
    {
        for (x = 0; x < sLineW; x++)
            dst[x] = 0xFFFFFFFF;
        AdvanceAffineLatches();
        return;
    }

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

        if (mode >= 3)
            RenderBitmapBg(mode, y);
        else if ((mode == 1 && i == 2) || (mode == 2))
            RenderAffineBg(i, y);
        else
            RenderTextBg(i, y);

        ApplyBgMosaicH(i);
    }

    /* Backgrounds sorted by priority, then by index */
    for (p = 0; p < 4; p++)
        for (i = 0; i < 4; i++)
            if (bgEnabled[i] && bgPriority[i] == p)
                order[orderCount++] = i;

    memset(sObjLine, 0, sizeof(sObjLine));
    memset(sObjSemi, 0, sizeof(sObjSemi));
    memset(sObjWindow, 0, sizeof(sObjWindow));
    memset(sObjHud, 0, sizeof(sObjHud));
    if (dispcnt & (1 << 12))
        RenderSprites(y);

    ComputeWindows(y);

    for (x = 0; x < sLineW; x++)
    {
        uint8_t mask = sWindowMask[x];
        int topLayer = LAYER_BD, secondLayer = LAYER_BD;
        uint16_t topColor = backdrop, secondColor = backdrop;
        int found = 0;
        int objHere = (sObjLine[x] & PIXEL_OPAQUE) && (mask & (1 << LAYER_OBJ));
        int objPlaced = 0;
        uint16_t color;

        /* Walk the layers front to back, keeping the two topmost visible pixels */
        for (i = 0; i < orderCount && found < 2; i++)
        {
            int bg = order[i];

            if (objHere && !objPlaced && sObjPrio[x] <= bgPriority[bg])
            {
                if (found == 0) { topLayer = LAYER_OBJ; topColor = sObjLine[x] & 0x7FFF; }
                else { secondLayer = LAYER_OBJ; secondColor = sObjLine[x] & 0x7FFF; }
                found++;
                objPlaced = 1;
                if (found == 2)
                    break;
            }

            if (!(mask & (1 << bg)) || !(sBgLine[bg][x] & PIXEL_OPAQUE))
                continue;

            if (found == 0) { topLayer = bg; topColor = sBgLine[bg][x] & 0x7FFF; }
            else { secondLayer = bg; secondColor = sBgLine[bg][x] & 0x7FFF; }
            found++;
        }

        if (found < 2 && objHere && !objPlaced)
        {
            if (found == 0) { topLayer = LAYER_OBJ; topColor = sObjLine[x] & 0x7FFF; }
            else { secondLayer = LAYER_OBJ; secondColor = sObjLine[x] & 0x7FFF; }
        }

        color = topColor;

        if (mask & (1 << 5))
        {
            int topIsFirstTarget = (bldcnt >> topLayer) & 1;
            int secondIsTarget = (bldcnt >> (8 + secondLayer)) & 1;

            if (topLayer == LAYER_OBJ && sObjSemi[x] && secondIsTarget)
                color = BlendAlpha(topColor, secondColor, eva, evb);
            else if (topIsFirstTarget)
            {
                if (effect == 1 && secondIsTarget)
                    color = BlendAlpha(topColor, secondColor, eva, evb);
                else if (effect == 2)
                    color = Brighten(topColor, evy);
                else if (effect == 3)
                    color = Darken(topColor, evy);
            }
        }

        dst[x] = ToRgba(color);
        sTopIsHud[x] = topLayer == LAYER_OBJ && sObjHud[x];
    }

    /* Past the edges of the room or camera area the wide view shows black, except the HUD */
    for (x = 0; x < sLineW && x - sMargin < clipLeft; x++)
        if (!sTopIsHud[x])
            dst[x] = 0xFF000000;
    for (x = clipRight + sMargin; x < sLineW; x++)
        if (x >= 0 && !sTopIsHud[x])
            dst[x] = 0xFF000000;

    AdvanceAffineLatches();
}

void PcPpuRenderLine(int y, uint32_t* dst)
{
    int barW = (gPcScreenW - GBA_SCREEN_W) / 2;
    int x;

    if (gPcWideActive)
    {
        sMargin = gPcWideMargin;
        sLineW = GBA_SCREEN_W + 2 * sMargin;
        RenderLine(y, dst, gPcWideClipLeft, gPcWideClipRight);
        return;
    }

    /* Regular 240 pixel screen, centered between black bars */
    sMargin = 0;
    sLineW = GBA_SCREEN_W;
    for (x = 0; x < barW; x++)
    {
        dst[x] = 0xFF000000;
        dst[gPcScreenW - 1 - x] = 0xFF000000;
    }
    RenderLine(y, dst + barW, -GBA_SCREEN_W, GBA_SCREEN_W * 2);
}
