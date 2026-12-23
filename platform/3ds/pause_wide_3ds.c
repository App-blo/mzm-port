/*
 * The pause screen's map, extended to the bottom screen (320 x 240) with the game's own graphics.
 *
 * The game draws its pause screen for 240 x 160: the map in BG3, the visor's frame in BG2 (alpha
 * blended over the map), the top bar (L SLEEP, the area's name, STATUS R), the bottom bar and the
 * A button in BG1, and sprites (the area's name, Samus' icon, the world map's preview). This
 * composes the same layers from the emulated VRAM, palettes and OAM, at 1:1, with the frame
 * stretched to the bigger screen:
 *   - the top bar: the L label (OPCIONES in place of SLEEP: the port's options) stays on the
 *     left, STATUS R moves to the right edge, the L and R buttons twice as big in the corners,
 *     the name with its wings goes to the middle;
 *   - the frame's sides grow by repeating a straight row of the frame (y 84), and its right
 *     part moves to the right edge;
 *   - the bottom bar and the bottom right corner (A button, world map preview) move to the
 *     bottom right;
 *   - the map shows 80 more pixels each way, around the same middle.
 * The game keeps running its pause screen: this only shows it differently.
 */
#include <string.h>
#include "pc_platform.h"
#include "pause_wide_3ds.h"

#define W PAUSE_WIDE_W
#define H PAUSE_WIDE_H
#define EXTRA_X (W - GBA_SCREEN_W) /* 80 */
#define EXTRA_Y (H - GBA_SCREEN_H) /* 80 */
#define NONE -1

/* The top bar's pieces: L SLEEP ends at x 56, STATUS R starts at 184 (the bar is symmetric) */
#define TOP_LEFT_END 56
#define TOP_RIGHT_START (GBA_SCREEN_W - TOP_LEFT_END)
#define TOP_FILL_X 52
/* The L and R buttons at the bar's ends (with their outline), drawn twice as big */
#define BUTTON_W 12
#define BUTTON_H 10
/* The left label (SLEEP) becomes OPCIONES: longer by repeating its plain column x 16 */
#define PILL_REPEAT_X 16
#define PILL_EXTRA 22
#define LABEL_X (BUTTON_W + 17)
#define LABEL_Y 3
/* The menu: VOLVER is a little longer than SLEEP; the map's empty grid (BG3 tile) */
#define MENU_PILL_EXTRA 6
#define MENU_GRID_TILE 0x1140
/* The frame's sides grow by repeating this row, straight on both sides */
#define FRAME_REPEAT_Y 84
#define FRAME_REPEAT_H 1
/* The hint at the bottom (SELECT: change areas, in BG1 and BG2) goes to the bottom middle */
#define HINT_Y 136
#define HINT_X0 88
#define HINT_X1 168
#define HINT_FILL_LEFT 90
#define HINT_FILL_RIGHT 164

extern uint8_t gPcPauseMapOamStart;

/* Sprites drawn this frame: palette entry and priority of each pixel (4: none) */
static uint16_t sObjIndex[W * H];
static uint8_t sObjPrio[W * H];

/*
 * The composed layers, kept while the game changes nothing but colors (the pause screen
 * cycles a few palette entries): each pixel's front and back palette entries (BACKDROP: the
 * backdrop) and its color effect (BLEND_*)
 */
enum { BLEND_NONE, BLEND_ALPHA, BLEND_BRIGHTER, BLEND_DARKER };
#define BACKDROP 0
static uint16_t sFront[W * H], sBack[W * H];
static uint8_t sBlend[W * H];
static uint8_t sSeenVram[PC_VRAM_SIZE], sSeenOam[PC_OAM_SIZE], sSeenIo[0x60];
static uint8_t sSeenPal[PC_PALRAM_SIZE] __attribute__((aligned(4)));
static int sComposed;

/*
 * Where the layers come from: the emulated memory (the pause screen), or the options menu's own
 * copy of the pause screen's graphics (sMenu: the map's grid and the frame, without the map, the
 * sprites, the A button and STATUS R; the frame's right side mirrors its left side)
 */
static const uint8_t* sVram = gPcVram;
static const uint8_t* sPal = gPcPalram;
static const uint8_t* sIo = gPcIo;
static int sMenu;
/* sMenu for the gameplay's interface (PcPauseWideVisor): the L button's whole box, no hint */
static int sVisor;
/* The left label's extra length (OPCIONES, or the menu's VOLVER) and the name box's (menu: the
   section's name) */
static int sPillExtra = PILL_EXTRA;
static int sNameExtra;

static inline uint16_t PcIo16(uint32_t offset)
{
    return (uint16_t)(sIo[offset] | (sIo[offset + 1] << 8));
}

/* Whether the whole screen fades (to black or white): the GPU does it over the images */
static int PcFadeAll(void)
{
    uint16_t bldcnt = PcIo16(IO_BLDCNT);

    return !sMenu && (bldcnt & 0x80) && (bldcnt & 0x3F) == 0x3F;
}

/* ---------------------------------------------------------------- Where each layer comes from */

/* BG1: the top bar, the bottom bar, the A button. Source pixel of screen pixel (x, y), or NONE */
static int PcBg1Source(int x, int y, int* sx, int* sy)
{
    /* The menu: no STATUS R (the bar's dark top to the right edge), no A button, no hint */
    if (sMenu && x >= TOP_RIGHT_START + EXTRA_X / 2 + sNameExtra / 2 && y < 16)
    {
        *sx = GBA_SCREEN_W - 1 - TOP_FILL_X;
        *sy = y;
        return 0;
    }
    if (sMenu && y >= 16 && y < H - 8 && !(sVisor && y < 2 * BUTTON_H && x < 2 * BUTTON_W))
        return NONE;
    /* The L and R buttons, twice as big in the corners */
    if (y < 2 * BUTTON_H && (x < 2 * BUTTON_W || x >= W - 2 * BUTTON_W))
    {
        *sx = x < 2 * BUTTON_W ? x / 2 : GBA_SCREEN_W - BUTTON_W + (x - (W - 2 * BUTTON_W)) / 2;
        *sy = y / 2;
        return 0;
    }
    if (y < 16)
    {
        /*
         * (L) SLEEP | the name and its wings | STATUS (R), joined by the bar's dark top (x 52).
         * The side pieces move inwards by the buttons' extra width; the left one's label is
         * longer (OPCIONES in place of SLEEP: L opens the port's options).
         */
        *sy = y;
        if (x < BUTTON_W + PILL_REPEAT_X)
            *sx = x - BUTTON_W;
        else if (x < BUTTON_W + PILL_REPEAT_X + sPillExtra)
            *sx = PILL_REPEAT_X;
        else if (x < TOP_LEFT_END + BUTTON_W + sPillExtra)
            *sx = x - BUTTON_W - sPillExtra;
        else if (x < TOP_LEFT_END + EXTRA_X / 2 - sNameExtra / 2)
            *sx = TOP_FILL_X;
        else if (x < W / 2 - sNameExtra / 2)
            *sx = x - EXTRA_X / 2 + sNameExtra / 2;
        else if (x < W / 2 + sNameExtra / 2)
            *sx = GBA_SCREEN_W / 2; /* the name box's middle, repeated */
        else if (x < TOP_RIGHT_START + EXTRA_X / 2 + sNameExtra / 2)
            *sx = x - EXTRA_X / 2 - sNameExtra / 2;
        else if (x < TOP_RIGHT_START + EXTRA_X - BUTTON_W)
            *sx = GBA_SCREEN_W - 1 - TOP_FILL_X;
        else
            *sx = x - EXTRA_X + BUTTON_W;
        return 0;
    }
    if (y >= H - 8)
    {
        /* The bottom bar: its halves at either edge */
        *sy = y - EXTRA_Y;
        if (x < 120)
            *sx = x;
        else if (x >= 120 + EXTRA_X)
            *sx = x - EXTRA_X;
        else
            return NONE;
        return 0;
    }
    /* The hint, to the bottom middle */
    if (y >= HINT_Y + EXTRA_Y && x >= HINT_X0 + EXTRA_X / 2 && x < HINT_X1 + EXTRA_X / 2)
    {
        *sx = x - EXTRA_X / 2;
        *sy = y - EXTRA_Y;
        return 0;
    }
    /* The bottom right corner (the A button) */
    if (x >= HINT_X1 + EXTRA_X && y >= 80 + EXTRA_Y)
    {
        *sx = x - EXTRA_X;
        *sy = y - EXTRA_Y;
        return 0;
    }
    return NONE;
}

/* BG2: the frame. Its left half stays, its right half moves right; the rows grow at row 10 */
static int PcBg2Source(int x, int y, int* sx, int* sy)
{
    /* The menu: the right side mirrors the left one (no world map preview) */
    if (sMenu && x >= W / 2)
        x = W - 1 - x;
    if (y >= HINT_Y + EXTRA_Y)
    {
        /* The bottom: the hint (SELECT: change areas) to the middle, joined by the frame's edge */
        *sy = y - EXTRA_Y;
        if (x < HINT_X0)
            *sx = x;
        else if (sMenu)
            *sx = HINT_FILL_LEFT; /* the menu: no hint, the frame's edge */
        else if (x < HINT_X0 + EXTRA_X / 2)
            *sx = HINT_FILL_LEFT;
        else if (x < HINT_X1 + EXTRA_X / 2)
            *sx = x - EXTRA_X / 2;
        else if (x < HINT_X1 + EXTRA_X)
            *sx = HINT_FILL_RIGHT;
        else
            *sx = x - EXTRA_X;
        return 0;
    }
    if (x < 120)
        *sx = x;
    else if (x >= 120 + EXTRA_X)
        *sx = x - EXTRA_X;
    else
        return NONE;
    if (y < FRAME_REPEAT_Y + FRAME_REPEAT_H)
        *sy = y;
    else if (y < FRAME_REPEAT_Y + FRAME_REPEAT_H + EXTRA_Y)
        *sy = FRAME_REPEAT_Y + (y - FRAME_REPEAT_Y) % FRAME_REPEAT_H;
    else
        *sy = y - EXTRA_Y;
    return 0;
}

/* ---------------------------------------------------------------- The left label */

/*
 * In the style of the bar's own letters (SLEEP): 5 rows, color 0xB with 0xC on the rounded
 * corners, on 3 (the label's background). S, P, E and L are the game's.
 */
struct PcLabelGlyph {
    char c;
    const char* rows[5];
};

static const struct PcLabelGlyph sLabelFont[] = {
    { 'O', { "cbbc", "b..b", "b..b", "b..b", "cbbc" } },
    { 'P', { "bbbc", "b..b", "bbbc", "b...", "b..." } },
    { 'C', { "cbbb", "b...", "b...", "b...", "cbbb" } },
    { 'I', { "bbb", ".b.", ".b.", ".b.", "bbb" } },
    { 'N', { "b..b", "bb.b", "b.bb", "b..b", "b..b" } },
    { 'E', { "bbb", "b..", "bbb", "b..", "bbb" } },
    { 'S', { "cbb", "b..", ".b.", "..b", "bbc" } },
    { 'V', { "b..b", "b..b", "b..b", "cbbc", ".bb." } },
    { 'L', { "b..", "b..", "b..", "b..", "bbb" } },
    { 'R', { "bbbc", "b..b", "bbbc", "b.b.", "b..b" } },
};

/* The game's own label, moved right by the longer label, ends before this */
#define LABEL_CLEAR_END (BUTTON_W + sPillExtra + 40)
#define LABEL_TEXT -2

static const char* sLabel = "OPCIONES";

static const struct PcLabelGlyph* PcLabelGlyphOf(char c)
{
    int i;

    for (i = 0; i < (int)(sizeof(sLabelFont) / sizeof(sLabelFont[0])); i++)
        if (sLabelFont[i].c == c)
            return &sLabelFont[i];
    return NULL;
}

/* The label's color (low 4 bits of the palette entry) at (x, y): -1 outside it, LABEL_TEXT
   where the game's own letters are to be cleared */
static int PcLabelColor(int x, int y)
{
    const char* c;
    int gx = x - LABEL_X;

    if (y < LABEL_Y || y >= LABEL_Y + 5 || gx < 0 || x >= LABEL_CLEAR_END)
        return -1;
    for (c = sLabel; *c != '\0'; c++)
    {
        const struct PcLabelGlyph* g = PcLabelGlyphOf(*c);
        const char* row = g != NULL ? g->rows[y - LABEL_Y] : "...";
        int w = (int)strlen(row);

        if (gx < w)
            return row[gx] == 'b' ? 0xB : (row[gx] == 'c' ? 0xC : 3);
        gx -= w + 1;
        if (gx < 0)
            return 3;
    }
    return LABEL_TEXT;
}

/* ---------------------------------------------------------------- Layers */

static inline uint16_t PcPal(int index)
{
    return (uint16_t)(sPal[index * 2] | (sPal[index * 2 + 1] << 8));
}

/* Color index (palette entry, 0 = transparent) of pixel (px, py) of text BG `bg` */
static int PcBgPixel(int bg, int px, int py)
{
    uint16_t cnt = PcIo16(IO_BG0CNT + bg * 2);
    int size = cnt >> 14, mapW = (size & 1) ? 512 : 256, mapH = (size & 2) ? 512 : 256;
    uint32_t charBase = ((cnt >> 2) & 3) * 0x4000, screenBase = ((cnt >> 8) & 0x1F) * 0x800;
    int tx, ty, block = 0;
    uint16_t entry;
    uint32_t tile;
    int fx, fy, index;

    px &= mapW - 1;
    py &= mapH - 1;
    tx = px >> 3;
    ty = py >> 3;
    if (tx >= 32)
    {
        block += 1;
        tx -= 32;
    }
    if (ty >= 32)
    {
        block += (mapW == 512) ? 2 : 1;
        ty -= 32;
    }
    entry = *(const uint16_t*)&sVram[screenBase + block * 0x800 + (ty * 32 + tx) * 2];
    tile = entry & 0x3FF;
    fx = (entry & 0x400) ? 7 - (px & 7) : (px & 7);
    fy = (entry & 0x800) ? 7 - (py & 7) : (py & 7);
    if (cnt & 0x80)
    {
        uint32_t at = charBase + tile * 64 + fy * 8 + fx;

        index = at < 0x10000 ? sVram[at] : 0;
        return index;
    }
    {
        uint32_t at = charBase + tile * 32 + fy * 4 + (fx >> 1);
        int b = at < 0x10000 ? sVram[at] : 0;

        index = (fx & 1) ? (b >> 4) : (b & 0xF);
    }
    return index ? (entry >> 12) * 16 + index : 0;
}

/* Where a sprite goes on the bigger screen: the ones on the map with it, around the middle; the
   others with the part of the screen they are on, as BG1 */
static void PcObjOffset(int x, int y, int* dx, int* dy)
{
    if (y < 24)
    {
        *dy = 0;
        *dx = x < TOP_LEFT_END ? BUTTON_W + PILL_EXTRA : (x >= TOP_RIGHT_START ? EXTRA_X - BUTTON_W : EXTRA_X / 2);
    }
    else if (y < 80 && (x < 24 || x >= 200))
    {
        /* The arrows of the map's side edges */
        *dx = x < 24 ? 0 : EXTRA_X;
        *dy = EXTRA_Y / 2;
    }
    else if (x >= 168 && y >= 80)
    {
        /* The bottom right corner: the world map's preview */
        *dx = EXTRA_X;
        *dy = EXTRA_Y;
    }
    else if (y >= 128)
    {
        /* At the bottom: the arrow of the map's bottom edge, the hint (SELECT: change areas) */
        *dx = EXTRA_X / 2;
        *dy = EXTRA_Y;
    }
    else
    {
        *dx = EXTRA_X / 2;
        *dy = EXTRA_Y / 2;
    }
}

static const uint8_t sObjSizes[3][4][2] = {
    { { 8, 8 }, { 16, 16 }, { 32, 32 }, { 64, 64 } },
    { { 16, 8 }, { 32, 8 }, { 32, 16 }, { 64, 32 } },
    { { 8, 16 }, { 8, 32 }, { 16, 32 }, { 32, 64 } },
};

/* The 8x8 blocks with a sprite, now and at the last composition */
static uint8_t sObjBlocks[(W / 8) * (H / 8)], sObjBlocksOld[(W / 8) * (H / 8)];

struct PcObj {
    int x, y, w, h, is8bpp, palette, prio, hflip, vflip, mapping1D;
    uint32_t tile;
};

/* The sprite in OAM slot `slot`; FALSE if it shows nothing (hidden; there are no affine ones) */
static int PcObjGet(int slot, struct PcObj* o)
{
    const uint16_t* a = (const uint16_t*)&gPcOam[slot * 8];
    int shape = a[0] >> 14, size = a[1] >> 14;

    if ((a[0] & 0x300) != 0 || shape == 3 || ((a[0] >> 10) & 3) >= 2)
        return 0;
    o->w = sObjSizes[shape][size][0];
    o->h = sObjSizes[shape][size][1];
    o->y = a[0] & 0xFF;
    o->x = a[1] & 0x1FF;
    if (o->y + o->h > 256)
        o->y -= 256;
    if (o->x >= 256)
        o->x -= 512;
    o->is8bpp = (a[0] >> 13) & 1;
    o->palette = a[2] >> 12;
    o->prio = (a[2] >> 10) & 3;
    o->hflip = (a[1] >> 12) & 1;
    o->vflip = (a[1] >> 13) & 1;
    o->tile = a[2] & 0x3FF;
    o->mapping1D = (PcIo16(IO_DISPCNT) >> 6) & 1;
    return 1;
}

/* Palette entry (0: transparent) of the sprite's pixel (px, py) */
static int PcObjPixel(const struct PcObj* o, int px, int py)
{
    int tx = o->hflip ? o->w - 1 - px : px, ty = o->vflip ? o->h - 1 - py : py, step = o->is8bpp ? 2 : 1, b;
    uint32_t tile = o->tile + (ty >> 3) * (o->mapping1D ? (o->w >> 3) * step : 32) + (tx >> 3) * step;
    uint32_t at = 0x10000 + (tile & 0x3FF) * 32 + (ty & 7) * 4 * step + ((tx & 7) >> (2 - step));

    b = at < PC_VRAM_SIZE ? gPcVram[at] : 0;
    if (o->is8bpp)
        return b ? 256 + b : 0;
    b = (tx & 1) ? (b >> 4) : (b & 0xF);
    return b ? 256 + o->palette * 16 + b : 0;
}

/* The sprites that are not on the map: the names, the hint, the arrows */
static void PcDrawSprites(void)
{
    struct PcObj o;
    int i, ox, oy, px, py;

    memset(sObjPrio, 4, sizeof(sObjPrio));
    /* Lower OAM slots go on top: draw from the last */
    for (i = (gPcPauseMapOamStart < 128 ? gPcPauseMapOamStart : 128) - 1; i >= 0; i--)
    {
        if (!PcObjGet(i, &o))
            continue;
        PcObjOffset(o.x, o.y, &ox, &oy);
        o.x += ox;
        o.y += oy;

        for (py = (o.y & ~7); py < o.y + o.h; py += 8)
            for (px = (o.x & ~7); px < o.x + o.w; px += 8)
                if (px >= 0 && px < W && py >= 0 && py < H)
                    sObjBlocks[(py >> 3) * (W / 8) + (px >> 3)] = 1;

        for (py = 0; py < o.h; py++)
        {
            for (px = 0; px < o.w; px++)
            {
                int sx = o.x + px, sy = o.y + py, index;

                if (sx < 0 || sx >= W || sy < 0 || sy >= H || sObjPrio[sy * W + sx] <= o.prio)
                    continue;
                index = PcObjPixel(&o, px, py);
                if (index == 0)
                    continue;
                sObjIndex[sy * W + sx] = (uint16_t)index;
                sObjPrio[sy * W + sx] = (uint8_t)o.prio;
            }
        }
    }
}

/* ---------------------------------------------------------------- Composition */

static inline uint16_t PcBlend(uint16_t a, uint16_t b, int eva, int evb)
{
    int r = ((a & 31) * eva + (b & 31) * evb) >> 4;
    int g = (((a >> 5) & 31) * eva + ((b >> 5) & 31) * evb) >> 4;
    int bl = (((a >> 10) & 31) * eva + ((b >> 10) & 31) * evb) >> 4;

    if (r > 31) r = 31;
    if (g > 31) g = 31;
    if (bl > 31) bl = 31;
    return (uint16_t)(r | (g << 5) | (bl << 10));
}

/* BGR555 -> RGB565 */
static inline uint16_t PcTo565(uint16_t c)
{
    return (uint16_t)(((c & 31) << 11) | (((c >> 5) & 31) << 6) | ((c >> 10) & 31));
}

/*
 * The work is kept to what changes: the bars and the frame (BG1, BG2) are looked up once and kept;
 * the layers are composed again when something moves, noting the 8x8 blocks that differ; and only
 * those blocks, and the ones with a palette entry that changed, are colored again.
 */
#define BLOCKS_W (W / 8)
#define BLOCKS_H (H / 8)
static uint8_t sBars[W * H], sFrame[W * H];
uint8_t gPcPauseWideDirty[BLOCKS_W * BLOCKS_H];
/* The palette entries (low 6 bits) in each block */
static uint32_t sBlockPal[BLOCKS_W * BLOCKS_H][2];
static uint16_t sColors[512];

/* BG1 and BG2 of rows y0 to y1 - 1, where they go on the bigger screen */
static void PcComposeStill(int y0, int y1)
{
    uint16_t dispcnt = PcIo16(IO_DISPCNT);
    int hofs1 = PcIo16(IO_BG0HOFS + 4) & 0x1FF, vofs1 = PcIo16(IO_BG0VOFS + 4) & 0x1FF;
    int hofs2 = PcIo16(IO_BG0HOFS + 8) & 0x1FF, vofs2 = PcIo16(IO_BG0VOFS + 8) & 0x1FF;
    int x, y, sx, sy;

    for (y = y0; y < y1; y++)
    {
        for (x = 0; x < W; x++)
        {
            int bar = 0, frame = 0;

            if ((dispcnt & 0x0200) && PcBg1Source(x, y, &sx, &sy) == 0)
            {
                int label = PcLabelColor(x, y);

                bar = PcBgPixel(1, sx + hofs1, sy + vofs1);
                if (label >= 0 && bar != 0)
                    bar = (bar & ~0xF) | label;
                else if (label == LABEL_TEXT && ((bar & 0xF) == 0xB || (bar & 0xF) == 0xC))
                    bar = (bar & ~0xF) | 3;
            }
            if ((dispcnt & 0x0400) && PcBg2Source(x, y, &sx, &sy) == 0)
                frame = PcBgPixel(2, sx + hofs2, sy + vofs2);
            sBars[y * W + x] = (uint8_t)bar;
            sFrame[y * W + x] = (uint8_t)frame;
        }
    }
}

/* `n` pixels of a row of BG3 (the map: 16 colors), a tile at a time */
static void PcMapRow(uint8_t* row, int px, int py, int n)
{
    uint16_t cnt = PcIo16(IO_BG0CNT + 6);
    int maskX = (cnt & 0x4000) ? 511 : 255, maskY = (cnt & 0x8000) ? 511 : 255, x = 0;
    uint32_t charBase = ((cnt >> 2) & 3) * 0x4000, screenBase = ((cnt >> 8) & 0x1F) * 0x800;

    py &= maskY;
    if (py >= 256)
        screenBase += maskX == 511 ? 0x1000 : 0x800;
    while (x < n)
    {
        int tx = (px + x) & maskX, fx = tx & 7;
        uint16_t entry = *(const uint16_t*)&sVram[screenBase + (tx >= 256 ? 0x800 : 0) +
            ((py & 255) >> 3) * 64 + ((tx & 255) >> 3) * 2];
        uint32_t at = charBase + (entry & 0x3FF) * 32 + ((entry & 0x800) ? 7 - (py & 7) : (py & 7)) * 4;
        uint32_t bits = at < 0x10000 ? *(const uint32_t*)&sVram[at] : 0;
        int bank = (entry >> 12) * 16;

        for (; fx < 8 && x < n; fx++, x++)
        {
            int c = (bits >> (((entry & 0x400) ? 7 - fx : fx) * 4)) & 0xF;

            row[x] = (uint8_t)(c ? bank + c : 0);
        }
    }
}

/*
 * Composes rows y0 to y1 - 1 (multiples of 8) into sFront, sBack and sBlend; marks the blocks that
 * changed in gPcPauseWideDirty. Unless `all`, only the blocks with sprites. The map (BG3) is only
 * the menu's grid: the pause screen's is a texture of its own, below what is composed here.
 */
static void PcPauseWideCompose(int y0, int y1, int all)
{
    uint16_t dispcnt = PcIo16(IO_DISPCNT), bldcnt = PcIo16(IO_BLDCNT);
    int effect = (bldcnt >> 6) & 3;
    int prio[4], bg, x, y, i, j, ordered, map8bpp, by, bx, end;
    int hofs3 = PcIo16(IO_BG0HOFS + 12) & 0x1FF, vofs3 = PcIo16(IO_BG0VOFS + 12) & 0x1FF;
    uint8_t blend[6][6], mapRow[W];
    /* Below everything: the backdrop, or the map */
    int behind = sMenu ? 5 : 3;

    for (bg = 0; bg < 4; bg++)
        prio[bg] = PcIo16(IO_BG0CNT + bg * 2) & 3;
    ordered = prio[1] <= prio[2] && prio[2] <= prio[3];
    map8bpp = (PcIo16(IO_BG0CNT + 6) >> 7) & 1;
    /* The color effect for each pair of front layers (0-3 BG, 4 OBJ, 5 backdrop) */
    for (i = 0; i < 6; i++)
        for (j = 0; j < 6; j++)
        {
            if (!((bldcnt >> i) & 1) || PcFadeAll())
                blend[i][j] = BLEND_NONE;
            else if (effect == 1)
                blend[i][j] = i < 5 && ((bldcnt >> (8 + j)) & 1) ? BLEND_ALPHA : BLEND_NONE;
            else
                blend[i][j] = effect == 2 ? BLEND_BRIGHTER : (effect == 3 ? BLEND_DARKER : BLEND_NONE);
        }

    memcpy(sObjBlocksOld, sObjBlocks, sizeof(sObjBlocks));
    memset(sObjBlocks, 0, sizeof(sObjBlocks));
    if ((dispcnt & 0x1000) && !sMenu)
        PcDrawSprites();
    else
        memset(sObjPrio, 4, sizeof(sObjPrio));

    for (by = y0 / 8; by < y1 / 8; by++)
    {
        uint8_t need[BLOCKS_W + 1];

        for (bx = 0; bx < BLOCKS_W; bx++)
        {
            int block = by * BLOCKS_W + bx;

            need[bx] = all || sObjBlocks[block] || sObjBlocksOld[block];
        }
        need[BLOCKS_W] = 0;

        /* Each run of blocks to compose */
        for (bx = 0; bx < BLOCKS_W; bx = end)
        {
            for (end = bx + 1; end < BLOCKS_W && need[end] == need[bx]; end++)
                ;
            if (!need[bx])
                continue;
            for (y = by * 8; y < by * 8 + 8; y++)
            {
                uint8_t* dirty = &gPcPauseWideDirty[by * BLOCKS_W];
                int x0 = bx * 8, x1 = end * 8;

                if (!(dispcnt & 0x0800) || !sMenu)
                    memset(mapRow, 0, sizeof(mapRow));
                else if (map8bpp)
                    for (x = x0; x < x1; x++)
                        mapRow[x] = (uint8_t)PcBgPixel(3, x - EXTRA_X / 2 + hofs3, y - EXTRA_Y / 2 + vofs3);
                else
                    PcMapRow(mapRow + x0, x0 + hofs3 - EXTRA_X / 2, y - EXTRA_Y / 2 + vofs3, x1 - x0);

                for (x = x0; x < x1; x++)
                {
                    int at = y * W + x, c0 = BACKDROP, c1 = BACKDROP, l0 = 5, l1 = behind, b;
                    int bar = sBars[at], frame = sFrame[at], map = mapRow[x];

                    if (ordered && sObjPrio[at] == 4)
                    {
                        if (bar)
                        {
                            c0 = bar; l0 = 1;
                            if (frame) { c1 = frame; l1 = 2; }
                            else if (map) { c1 = map; l1 = 3; }
                        }
                        else if (frame)
                        {
                            c0 = frame; l0 = 2;
                            if (map) { c1 = map; l1 = 3; }
                        }
                        else if (map)
                        {
                            c0 = map; l0 = 3;
                        }
                    }
                    else
                    {
                        int index[4], c[2] = { BACKDROP, BACKDROP }, layer[2] = { 5, behind }, found = 0, p;

                        index[1] = bar;
                        index[2] = frame;
                        index[3] = map;
                        for (p = 0; p < 4 && found < 2; p++)
                        {
                            if (sObjPrio[at] == p)
                            {
                                c[found] = sObjIndex[at];
                                layer[found++] = 4;
                            }
                            for (bg = 1; bg < 4 && found < 2; bg++)
                            {
                                if (prio[bg] == p && index[bg] != 0)
                                {
                                    c[found] = index[bg];
                                    layer[found++] = bg;
                                }
                            }
                        }
                        c0 = c[0];
                        c1 = c[1];
                        l0 = layer[0];
                        l1 = layer[1];
                    }
                    b = blend[l0][l1];
                    /* The layer behind only counts when blended */
                    if (b != BLEND_ALPHA)
                        c1 = BACKDROP;
                    if (sFront[at] != c0 || sBack[at] != c1 || sBlend[at] != b)
                    {
                        sFront[at] = (uint16_t)c0;
                        sBack[at] = (uint16_t)c1;
                        sBlend[at] = (uint8_t)b;
                        dirty[x >> 3] = 1;
                    }
                }
            }
        }
    }
}

/* Colors the blocks marked in gPcPauseWideDirty (RGB565) */
static void PcPauseWideColors(uint16_t* out)
{
    uint16_t bldalpha = PcIo16(IO_BLDALPHA);
    int eva = bldalpha & 0x1F, evb = (bldalpha >> 8) & 0x1F, evy = PcIo16(IO_BLDY) & 0x1F, i, block;

    if (eva > 16) eva = 16;
    if (evb > 16) evb = 16;
    if (evy > 16) evy = 16;
    for (i = 0; i < 512; i++)
        sColors[i] = PcTo565(PcPal(i));
    for (block = 0; block < BLOCKS_W * BLOCKS_H; block++)
    {
        int x0 = (block % BLOCKS_W) * 8, y0 = (block / BLOCKS_W) * 8, x, y;
        uint32_t used[2] = { 0, 0 };

        if (!gPcPauseWideDirty[block])
            continue;
        for (y = y0; y < y0 + 8; y++)
        {
            for (x = x0; x < x0 + 8; x++)
            {
                int at = y * W + x, front = sFront[at], back = sBack[at];

                used[(front >> 5) & 1] |= 1u << (front & 31);
                if (sBlend[at] == BLEND_NONE)
                {
                    out[at] = sColors[front];
                    continue;
                }
                if (sBlend[at] == BLEND_ALPHA)
                {
                    used[(back >> 5) & 1] |= 1u << (back & 31);
                    out[at] = PcTo565(PcBlend(PcPal(front), PcPal(back), eva, evb));
                }
                else
                    out[at] = PcTo565(PcBlend(PcPal(front), sBlend[at] == BLEND_BRIGHTER ? 0x7FFF : 0, 16 - evy, evy));
            }
        }
        sBlockPal[block][0] = used[0];
        sBlockPal[block][1] = used[1];
    }
}

/* The same for the pause screen, whose map goes below: 0xRRGGBBAA, see-through where nothing is
   drawn and where the frame is blended with the map */
static void PcPauseWideUiColors(uint32_t* out)
{
    uint16_t bldalpha = PcIo16(IO_BLDALPHA);
    int eva = bldalpha & 0x1F, evb = (bldalpha >> 8) & 0x1F, evy = PcIo16(IO_BLDY) & 0x1F, block;

    if (eva > 16) eva = 16;
    if (evb > 16) evb = 16;
    if (evy > 16) evy = 16;
    for (block = 0; block < BLOCKS_W * BLOCKS_H; block++)
    {
        int x0 = (block % BLOCKS_W) * 8, y0 = (block / BLOCKS_W) * 8, x, y;
        uint32_t used[2] = { 0, 0 };

        if (!gPcPauseWideDirty[block])
            continue;
        for (y = y0; y < y0 + 8; y++)
        {
            for (x = x0; x < x0 + 8; x++)
            {
                int at = y * W + x, front = sFront[at], back = sBack[at], alpha = 255;
                uint32_t c, r, g, b;

                if (front == BACKDROP)
                {
                    out[at] = 0;
                    continue;
                }
                used[(front >> 5) & 1] |= 1u << (front & 31);
                c = PcPal(front);
                if (sBlend[at] == BLEND_ALPHA && back == BACKDROP)
                    alpha = eva * 255 / 16;
                else if (sBlend[at] == BLEND_ALPHA)
                {
                    used[(back >> 5) & 1] |= 1u << (back & 31);
                    c = PcBlend((uint16_t)c, PcPal(back), eva, evb);
                }
                else if (sBlend[at] != BLEND_NONE)
                    c = PcBlend((uint16_t)c, sBlend[at] == BLEND_BRIGHTER ? 0x7FFF : 0, 16 - evy, evy);
                r = c & 31;
                g = (c >> 5) & 31;
                b = (c >> 10) & 31;
                out[at] = (((r << 3) | (r >> 2)) << 24) | (((g << 3) | (g >> 2)) << 16) | (((b << 3) | (b >> 2)) << 8) |
                    (uint32_t)alpha;
            }
        }
        sBlockPal[block][0] = used[0];
        sBlockPal[block][1] = used[1];
    }
}

/* ---------------------------------------------------------------- The map */

/*
 * The area's map, 32 x 32 cells, with the sprites that are on it (Samus, bosses, targets): a
 * texture the GPU moves and enlarges. Only the cells that change are drawn again.
 */
#define MAP_CELLS PAUSE_MAP_CELLS
#define MAP_PX (MAP_CELLS * 8)
uint8_t gPcPauseMapDirty[MAP_CELLS * MAP_CELLS];
static uint16_t sMapEntries[MAP_CELLS * MAP_CELLS];
static uint32_t sMapPal[MAP_CELLS * MAP_CELLS][2];
/* The cells with a sprite */
static uint8_t sMapObj[MAP_CELLS * MAP_CELLS];
static uint16_t sMapColors[512];
static int sMapDrawn, sMapOamStart, sMapHofs, sMapVofs;
/* Whether the map's empty cells look as the grid around it: then they are left see-through, and
   a change of every color (the pause screen fades its palette) only draws the explored ones */
static int sEmptyClear;
/* The cells that show something, in map pixels: x0, y0, x1, y1 */
static int sMapBox[4] = { 0, 0, MAP_PX, MAP_PX };

/* BG3's scroll, as the map pixel at the left (top) of the game's screen */
static int PcMapScroll(uint32_t offset)
{
    int v = PcIo16(offset) & 0x1FF;

    return v >= 256 ? v - 512 : v;
}

/* A color of the map's texture: RGBA5551, opaque */
static inline uint16_t PcTo5551(uint16_t c)
{
    return (uint16_t)(((c & 31) << 11) | (((c >> 5) & 31) << 6) | (((c >> 10) & 31) << 1) | 1);
}

static int PcCellEmpty(uint16_t entry)
{
    return (entry & 0x3FF) == (MENU_GRID_TILE & 0x3FF);
}

/* The 64 pixels of a map entry, colored; `row` is the length of a row of `to` */
static void PcMapCell(uint16_t* to, int row, uint16_t entry, uint32_t* used)
{
    uint32_t charBase = ((PcIo16(IO_BG0CNT + 6) >> 2) & 3) * 0x4000;
    int x, y, bank = (entry >> 12) * 16;

    used[0] = used[1] = 0;
    for (y = 0; y < 8; y++, to += row)
    {
        uint32_t at = charBase + (entry & 0x3FF) * 32 + ((entry & 0x800) ? 7 - y : y) * 4;
        uint32_t bits = at < 0x10000 ? *(const uint32_t*)&sVram[at] : 0;

        for (x = 0; x < 8; x++)
        {
            int c = (bits >> (((entry & 0x400) ? 7 - x : x) * 4)) & 0xF;

            c = c ? bank + c : 0;
            used[(c >> 5) & 1] |= 1u << (c & 31);
            to[x] = sMapColors[c];
        }
    }
}

/* Draws what changed of the map (map: MAP_PX a row) and of the grid around it (8 x 8);
   `vram`, `oam`: whether they changed. Returns PAUSE_MAP and PAUSE_GRID */
static int PcMapRender(uint16_t* map, uint16_t* grid, int vram, int oam)
{
    uint16_t bldcnt = PcIo16(IO_BLDCNT);
    uint32_t changed[2] = { 0, 0 }, used[2];
    uint32_t screenBase = ((PcIo16(IO_BG0CNT + 6) >> 8) & 0x1F) * 0x800;
    int effect = (bldcnt >> 6) & 3, evy = PcIo16(IO_BLDY) & 0x1F, hofs, vofs, i, objects, flags = 0, all = !sMapDrawn, fadeAll = PcFadeAll();
    struct PcObj o;

    if (evy > 16)
        evy = 16;
    objects = all || vram || oam || sMapOamStart != gPcPauseMapOamStart;
    for (i = 0; i < 512; i++)
    {
        uint16_t c = PcPal(i);

        /* A fade of some layers */
        if (effect >= 2 && !fadeAll && ((bldcnt >> (i < 256 ? 3 : 4)) & 1))
            c = PcBlend(c, effect == 2 ? 0x7FFF : 0, 16 - evy, evy);
        c = PcTo5551(c);
        if (c == sMapColors[i])
            continue;
        sMapColors[i] = c;
        if (i < 256)
            changed[(i >> 5) & 1] |= 1u << (i & 31);
        else
            objects = 1;
    }

    memset(gPcPauseMapDirty, 0, sizeof(gPcPauseMapDirty));
    if (all || vram)
    {
        const uint16_t* entries = (const uint16_t*)&sVram[screenBase];

        /* The tiles' own graphics hardly ever change: then every cell */
        if (vram && memcmp(sSeenVram + 0x8000, gPcVram + 0x8000, 0x4000) != 0)
            all = 1;
        sMapBox[0] = sMapBox[1] = MAP_PX;
        sMapBox[2] = sMapBox[3] = 0;
        for (i = 0; i < MAP_CELLS * MAP_CELLS; i++)
        {
            int x = (i % MAP_CELLS) * 8, y = (i / MAP_CELLS) * 8;

            if (all || sMapEntries[i] != entries[i])
                gPcPauseMapDirty[i] = 1;
            sMapEntries[i] = entries[i];
            if (PcCellEmpty(entries[i]))
                continue;
            if (x < sMapBox[0]) sMapBox[0] = x;
            if (y < sMapBox[1]) sMapBox[1] = y;
            if (x + 8 > sMapBox[2]) sMapBox[2] = x + 8;
            if (y + 8 > sMapBox[3]) sMapBox[3] = y + 8;
        }
        if (sMapBox[2] == 0)
        {
            sMapBox[0] = sMapBox[1] = 0;
            sMapBox[2] = sMapBox[3] = MAP_PX;
        }
    }
    if (all || vram || changed[0] || changed[1])
    {
        uint16_t empty[64];
        int clear;

        PcMapCell(grid, 8, MENU_GRID_TILE, used);
        flags |= PAUSE_GRID;
        /* The area's empty cells may be of another palette */
        PcMapCell(empty, 8, MENU_GRID_TILE & 0x3FF, used);
        clear = memcmp(empty, grid, sizeof(empty)) == 0;
        if (clear != sEmptyClear)
            for (i = 0; i < MAP_CELLS * MAP_CELLS; i++)
                if (PcCellEmpty(sMapEntries[i]))
                    gPcPauseMapDirty[i] = 1;
        sEmptyClear = clear;
    }
    for (i = 0; i < MAP_CELLS * MAP_CELLS; i++)
        if ((sMapPal[i][0] & changed[0]) | (sMapPal[i][1] & changed[1]))
            gPcPauseMapDirty[i] = 1;

    /* The sprites are placed on the game's screen: on the map, with its scroll */
    hofs = PcMapScroll(IO_BG0HOFS + 12);
    vofs = PcMapScroll(IO_BG0VOFS + 12);
    if (objects || hofs != sMapHofs || vofs != sMapVofs)
    {
        /* The cells the sprites leave and those they are on */
        for (i = 0; i < MAP_CELLS * MAP_CELLS; i++)
            gPcPauseMapDirty[i] |= sMapObj[i];
        memset(sMapObj, 0, sizeof(sMapObj));
        for (i = gPcPauseMapOamStart; i < 128; i++)
        {
            int x, y;

            if (!PcObjGet(i, &o))
                continue;
            for (y = (o.y + vofs) >> 3; y <= (o.y + vofs + o.h - 1) >> 3; y++)
                for (x = (o.x + hofs) >> 3; x <= (o.x + hofs + o.w - 1) >> 3; x++)
                    if (x >= 0 && x < MAP_CELLS && y >= 0 && y < MAP_CELLS)
                        sMapObj[y * MAP_CELLS + x] = gPcPauseMapDirty[y * MAP_CELLS + x] = 1;
        }
        sMapOamStart = gPcPauseMapOamStart;
        sMapHofs = hofs;
        sMapVofs = vofs;
    }

    for (i = 0; i < MAP_CELLS * MAP_CELLS; i++)
        if (gPcPauseMapDirty[i])
        {
            uint16_t* to = &map[(i / MAP_CELLS) * 8 * MAP_PX + (i % MAP_CELLS) * 8];
            int y;

            if (sEmptyClear && (sMapEntries[i] == MENU_GRID_TILE || sMapEntries[i] == (MENU_GRID_TILE & 0x3FF)))
            {
                for (y = 0; y < 8; y++)
                    memset(&to[y * MAP_PX], 0, 8 * sizeof(*to));
                sMapPal[i][0] = sMapPal[i][1] = 0;
            }
            else
                PcMapCell(to, MAP_PX, sMapEntries[i], sMapPal[i]);
            flags |= PAUSE_MAP;
        }
    /* The sprites, over the cells drawn; lower slots on top */
    for (i = 127; (flags & PAUSE_MAP) && i >= gPcPauseMapOamStart; i--)
    {
        int px, py;

        if (!PcObjGet(i, &o))
            continue;
        for (py = 0; py < o.h; py++)
            for (px = 0; px < o.w; px++)
            {
                int x = o.x + hofs + px, y = o.y + vofs + py, index;

                if (x < 0 || x >= MAP_PX || y < 0 || y >= MAP_PX || !gPcPauseMapDirty[(y >> 3) * MAP_CELLS + (x >> 3)])
                    continue;
                index = PcObjPixel(&o, px, py);
                if (index)
                    map[y * MAP_PX + x] = sMapColors[index];
            }
    }

    sMapDrawn = 1;
    return flags;
}

/* ---------------------------------------------------------------- What changed */

/* Whether VRAM changed since it was last copied. A write counter tells at once; a part is compared
   at each call too, for the writes that go around it */
static uint32_t sSeenWrites;
static int sSlice;
#define VRAM_SLICE (PC_VRAM_SIZE / 16)

static int PcVramChanged(void)
{
    int at = sSlice * VRAM_SLICE;

    sSlice = (sSlice + 1) & 15;
    if (sSeenWrites != gPcVramWrites)
    {
        sSeenWrites = gPcVramWrites;
        return memcmp(sSeenVram, gPcVram, PC_VRAM_SIZE) != 0;
    }
    return memcmp(sSeenVram + at, gPcVram + at, VRAM_SLICE) != 0;
}

/* Whether a register changed besides BG3's scroll and the fade levels */
static int PcStillIoChanged(void)
{
    return memcmp(sSeenIo, gPcIo, IO_BG0HOFS + 12) != 0 ||
        memcmp(sSeenIo + IO_BG0HOFS + 16, gPcIo + IO_BG0HOFS + 16, IO_BLDCNT + 2 - IO_BG0HOFS - 16) != 0;
}

/* Whether sBars and sFrame are the pause screen's, for the VRAM last seen */
static int sStillValid;

/* Whether the graphics of BG1 and BG2 changed (all of VRAM but the map's tiles and cells, and the
   sprites): they are the same each time the pause screen opens */
static int PcStillVramChanged(void)
{
    return memcmp(sSeenVram, gPcVram, 0x8000) != 0 || memcmp(sSeenVram + 0xC000, gPcVram + 0xC000, 0x2000) != 0;
}

/* The texture was used for something else: every block goes there again */
static int sUiLost;

int PcPauseWideRender(uint32_t* ui, uint16_t* map, uint16_t* grid)
{
    int all, vram, oam, io, i, flags, any = 0;
    uint32_t changed[2] = { 0, 0 };

    /* After the menu's background, the layers are the menu's */
    if (sMenu)
        sComposed = 0;
    sVram = gPcVram;
    sPal = gPcPalram;
    sIo = gPcIo;
    sMenu = 0;
    sPillExtra = PILL_EXTRA;
    sNameExtra = 0;
    sLabel = "OPCIONES";

    all = !sComposed;
    vram = PcVramChanged();
    oam = memcmp(sSeenOam, gPcOam, PC_OAM_SIZE) != 0;
    flags = PcMapRender(map, grid, all || vram, all || oam);

    /* New fade levels: every color */
    memset(gPcPauseWideDirty, all || memcmp(sSeenIo + IO_BLDCNT, gPcIo + IO_BLDCNT, (PcFadeAll() ? IO_BLDY : IO_BLDY + 2) - IO_BLDCNT) != 0,
        sizeof(gPcPauseWideDirty));

    if (all || vram || oam || memcmp(sSeenIo, gPcIo, sizeof(sSeenIo)) != 0)
    {
        io = PcStillIoChanged();
        if (!sStillValid || io || ((all || vram) && PcStillVramChanged()))
            PcComposeStill(0, H);
        sStillValid = 1;
        if (all || vram)
            memcpy(sSeenVram, gPcVram, PC_VRAM_SIZE);
        memcpy(sSeenOam, gPcOam, PC_OAM_SIZE);
        memcpy(sSeenIo, gPcIo, sizeof(sSeenIo));
        PcPauseWideCompose(0, H, all || vram || io);
        sComposed = 1;
    }

    /* The blocks with a color that changed */
    if (memcmp(sSeenPal, gPcPalram, PC_PALRAM_SIZE) != 0)
    {
        for (i = 0; i < 512; i++)
            if (((const uint16_t*)sSeenPal)[i] != ((const uint16_t*)gPcPalram)[i])
                changed[(i >> 5) & 1] |= 1u << (i & 31);
        memcpy(sSeenPal, gPcPalram, PC_PALRAM_SIZE);
    }
    for (i = 0; i < BLOCKS_W * BLOCKS_H; i++)
    {
        if ((sBlockPal[i][0] & changed[0]) | (sBlockPal[i][1] & changed[1]))
            gPcPauseWideDirty[i] = 1;
        any |= gPcPauseWideDirty[i];
    }
    if (any)
    {
        PcPauseWideUiColors(ui);
        flags |= PAUSE_UI;
    }
    if (sUiLost)
    {
        memset(gPcPauseWideDirty, 1, sizeof(gPcPauseWideDirty));
        flags |= PAUSE_UI;
        sUiLost = 0;
    }
    return flags;
}

/* ---------------------------------------------------------------- The options menu's background */

#include "data/menus/pause_screen_data.h"
#include "data/menus/pause_screen_map_data.h"
#include "syscall_wrappers.h"

static uint8_t sMenuVram[0x10000] __attribute__((aligned(4)));
static uint8_t sMenuPal[0x200];
static uint8_t sMenuIo[0x60];
static uint16_t sMenuTilemap[1024];
static int sMenuLoaded;

static void PcMenuIoWrite(uint32_t offset, uint16_t value)
{
    sMenuIo[offset] = (uint8_t)value;
    sMenuIo[offset + 1] = (uint8_t)(value >> 8);
}

/* Loads the pause screen's map graphics as PauseScreenInit does, into the menu's own copy */
static void PcMenuLoad(void)
{
    int i;

    memcpy(sMenuPal, sMinimapTilesPal, sizeof(sMinimapTilesPal));
    memcpy(sMenuPal + 0xA0, sPauseScreen_3fcef0, sizeof(sPauseScreen_3fcef0));

    /* The map's tiles (the game copies 0x3000 bytes: these two arrays, one after the other) */
    memcpy(sMenuVram + 0x8000, sMinimapTilesGfx, sizeof(sMinimapTilesGfx));
    memcpy(sMenuVram + 0x8000 + sizeof(sMinimapTilesGfx), sPauseScreen_40f4c4, sizeof(sPauseScreen_40f4c4));
    memcpy(sMenuVram + 0xAC20, sMenuVram + 0xA820, 0x3E0);
    CallLZ77UncompVram(sPauseScreenHudGfx, sMenuVram + 0x1000);
    CallLZ77UncompVram(sMenuNamesEnglishGfx, sMenuVram + 0xC00);

    /* BG3: the map's empty grid everywhere */
    for (i = 0; i < 0x2000; i += 2)
    {
        sMenuVram[0xE000 + i] = (uint8_t)MENU_GRID_TILE;
        sMenuVram[0xE000 + i + 1] = (uint8_t)(MENU_GRID_TILE >> 8);
    }
    /* BG1: the visor's bars; BG2: its frame */
    CallLZ77UncompWram(sMapScreenVisorOverlayTilemap, sMenuTilemap);
    memcpy(sMenuVram + 0xC800, sMenuTilemap, sizeof(sMenuTilemap));
    CallLZ77UncompWram(sMapScreenOverlayTilemap, sMenuTilemap);
    memcpy(sMenuVram + 0xD000, sMenuTilemap, sizeof(sMenuTilemap));

    /* The pause screen's registers (map screen) */
    PcMenuIoWrite(IO_DISPCNT, 0x0E00);
    PcMenuIoWrite(IO_BG0CNT + 2, 0x1901);
    PcMenuIoWrite(IO_BG0CNT + 4, 0x1A02);
    PcMenuIoWrite(IO_BG0CNT + 6, 0xDC0B);
    PcMenuIoWrite(IO_BLDCNT, 0x3844);
    PcMenuIoWrite(IO_BLDALPHA, 0x060A);
    sMenuLoaded = 1;
}

void PcPauseWideMenu(uint16_t* out, const char* label, int nameExtra, int barOnly)
{
    int rows = barOnly ? 16 : H;

    if (!sMenuLoaded)
        PcMenuLoad();
    sVram = sMenuVram;
    sPal = sMenuPal;
    sIo = sMenuIo;
    sMenu = 1;
    sPillExtra = MENU_PILL_EXTRA;
    sNameExtra = nameExtra;
    sLabel = label;
    PcComposeStill(0, rows);
    sStillValid = 0;
    PcPauseWideCompose(0, rows, 1);
    memset(gPcPauseWideDirty, 0, sizeof(gPcPauseWideDirty));
    memset(gPcPauseWideDirty, 1, rows / 8 * BLOCKS_W);
    PcPauseWideColors(out);
    /* The pause screen's map composes everything again */
    sComposed = 0;
}

/* Composes everything again on the next render (the pause screen was opened again) */
/* ---------------------------------------------------------------- The gameplay's interface */

#define ABGR(c) (0xFF000000 | ((uint32_t)PcTo8((c) >> 10) << 16) | ((uint32_t)PcTo8((c) >> 5) << 8) | PcTo8(c))
/* The status screen's background: this tile of the pause screen's graphics, with this palette */
#define GLASS_TILE 0x2E0
#define GLASS_PAL 0xB
/* The inside of the L button's box, without the button: a plate of the bar's metal */
#define PLATE_X0 3
#define PLATE_X1 20
#define PLATE_Y0 3
#define PLATE_Y1 18

static uint32_t PcTo8(uint32_t c)
{
    c &= 31;
    return (c << 3) | (c >> 2);
}

void PcPauseWideVisor(uint32_t* out)
{
    int x, y, k;

    if (!sMenuLoaded)
        PcMenuLoad();
    sVram = sMenuVram;
    sPal = sMenuPal;
    sIo = sMenuIo;
    sMenu = sVisor = 1;
    sPillExtra = MENU_PILL_EXTRA;
    sNameExtra = 0;
    sLabel = "";
    /* Without the map's grid (BG3): see-through behind the frame */
    PcMenuIoWrite(IO_DISPCNT, 0x0600);
    PcComposeStill(0, H);
    PcPauseWideCompose(0, H, 1);
    memset(gPcPauseWideDirty, 1, sizeof(gPcPauseWideDirty));
    PcPauseWideUiColors(out);
    PcMenuIoWrite(IO_DISPCNT, 0x0E00);
    sVisor = 0;
    /* The pause screen's map composes everything again */
    sStillValid = 0;
    sComposed = 0;

    /* The corners: the L button's box, a plate in place of the button, on both sides. The bar
       between them: its plain part and the name box's wing, the right side's on the left too */
    for (y = 0; y < 2 * BUTTON_H; y++)
    {
        uint32_t* row = &out[y * W];

        for (x = 2 * BUTTON_W; x < W / 2 - 28; x++)
            row[x] = y < 16 ? row[W - 1 - x] : 0;
        for (x = 0; x < 2 * BUTTON_W; x++)
        {
            if (x >= PLATE_X0 && x <= PLATE_X1 && y >= PLATE_Y0 && y <= PLATE_Y1)
                row[x] = x == PLATE_X0 || x == PLATE_X1 || y == PLATE_Y0 || y == PLATE_Y1 ? 0x101810FF : 0x314231FF;
            row[W - 1 - x] = row[x];
        }
        if (y >= 16)
            for (x = W / 2; x < W - 2 * BUTTON_W; x++)
                row[x] = 0;
    }

    /* The status screen's background behind it all, darker toward the edges, as a visor's glass */
    for (y = 0; y < H; y++)
        for (x = 0; x < W; x++)
        {
            uint32_t over = out[y * W + x], a = over & 0xFF, c = 0;
            int dx = x - W / 2, dy = y - H / 2;
            /* 205 / 256 in the middle, down to 97 / 256 */
            int light = 205 - 97 * dx * dx / 40000 - 97 * dy * dy / 22500;
            int at = GLASS_TILE * 32 + (y & 7) * 4 + ((x & 7) >> 1);
            int i = (x & 1) ? sMenuVram[at] >> 4 : sMenuVram[at] & 0xF;
            uint32_t glass = ABGR(PcPal(GLASS_PAL * 16 + i));

            if (light < 97)
                light = 97;
            for (k = 0; k < 3; k++)
            {
                uint32_t g = (((glass >> (k * 8)) & 0xFF) * (uint32_t)light) >> 8;
                uint32_t o = (over >> (24 - k * 8)) & 0xFF;

                c |= ((o * a + g * (255 - a)) / 255) << (k * 8);
            }
            /* The bars: marked, to go over the cards (PAUSE_VISOR_BAR) */
            out[y * W + x] = c | (a == 255 ? PAUSE_VISOR_BAR : 0xFF000000);
        }
}

/* The pause screen's sprites the interface uses, as in its VRAM (from OBJ tile 0) */
static uint8_t sHudObj[0x8000] __attribute__((aligned(4)));

/* `n` tiles in a row, 1:1 (color 0 is left alone) */
static void PcObjTiles(uint32_t* dst, int pitch, int tile, int n, int pal)
{
    int x, y;

    if (sHudObj[0x3000 + 0x2F40] == 0 && sHudObj[0x800] == 0)
    {
        CallLZ77UncompVram(sMapScreenAreaNamesEnglishGfx, sHudObj + 0x800);
        CallLZ77UncompVram(sTankIconsGfx, sHudObj + 0x3000);
    }
    for (y = 0; y < 8; y++)
        for (x = 0; x < n * 8; x++)
        {
            uint8_t b = sHudObj[(tile + (x >> 3)) * 32 + y * 4 + ((x & 7) >> 1)];
            int i = (x & 1) ? b >> 4 : b & 0xF;

            if (i != 0)
                dst[y * pitch + x] = ABGR(sTankIconsPal[pal * 16 + i]);
        }
}

void PcPauseWideAreaName(uint32_t* dst, int pitch, int area)
{
    static const uint8_t tiles[] = { 0x46, 0x4C, 0x52, 0x58, 0x5E, 0x40, 0x64 };

    if (area >= 0 && area < (int)sizeof(tiles))
        PcObjTiles(dst, pitch, tiles[area], 6, 5);
}

void PcPauseWideSamus(uint32_t* dst, int pitch, int suitless, int frame)
{
    static const uint16_t tiles[] = { 0x2FA, 0x2FC, 0x2FE, 0x312 };

    /* Without the suit it is a tile, in the middle of the two */
    if (suitless)
        PcObjTiles(dst + 4, pitch, 0x280 + frame, 1, 6);
    else
        PcObjTiles(dst, pitch, tiles[frame], 2, 6);
}

void PcPauseWideReset(void)
{
    sUiLost = 1;
}

/* ---------------------------------------------------------------- The view: moving and enlarging the map */

/* GBA buttons */
#define GBA_A     0x0001
#define GBA_RIGHT 0x0010
#define GBA_LEFT  0x0020
#define GBA_UP    0x0040
#define GBA_DOWN  0x0080
#define GBA_R     0x0100
#define GBA_L     0x0200
#define GBA_PAD   (GBA_RIGHT | GBA_LEFT | GBA_UP | GBA_DOWN)

/* The touch zones: the top bar's sides (L, R) and the bottom right corner (A: the world map) */
#define ZONE_TOP_H (2 * BUTTON_H + 4)
#define ZONE_SIDE_W (TOP_LEFT_END + BUTTON_W)
#define ZONE_A_X (HINT_X1 + EXTRA_X)
#define ZONE_A_Y (H - 64)

/* Frames a touched button stays pressed */
#define PRESS_FRAMES 2
/* Screen pixels the + pad moves the map a frame */
#define PAD_STEP 4
/* The zoom goes this part of the way a frame, and is there when closer than this */
#define ZOOM_EASE 0.35f
#define ZOOM_SNAP 0.03f
/* The arrows show when more than this of the map is past the frame (screen pixels) */
#define EDGE 16

enum { TOUCH_NONE, TOUCH_DRAG, TOUCH_BUTTON };

/* The map pixel in the middle of the screen, and the zoom: as shown, and where it is going */
static float sCenterX, sCenterY, sZoom = 1.0f;
static int sZoomTo = 1;
/* While the zoom changes, the map pixel (sPinX, sPinY) stays at (sPinScreenX, sPinScreenY) */
static float sPinX, sPinY;
static float sPinScreenX, sPinScreenY;
/* Whether the player moved the view since it was centered */
static int sViewMoved;
/* The game's own view when the map was last centered: another one, another area */
static int sGameX, sGameY, sGameArea = -1, sPlaced;
static int sTouch, sLastX, sLastY;
static uint16_t sPressKey;
static int sPressFrames, sZoomChanged;

/* Centers the map where the game does; enlarged, on Samus if in this area */
static void PcPlaceView(void)
{
    int x = PcMapScroll(IO_BG0HOFS + 12), y = PcMapScroll(IO_BG0VOFS + 12), samusX, samusY;
    int area = PcGamePauseArea(&samusX, &samusY);

    if (sPlaced && x == sGameX && y == sGameY && area == sGameArea)
        return;
    sPlaced = 1;
    sViewMoved = 0;
    sGameX = x;
    sGameY = y;
    sGameArea = area;
    sCenterX = (float)(x + GBA_SCREEN_W / 2);
    sCenterY = (float)(y + GBA_SCREEN_H / 2);
    sZoomTo = gPcConfig.mapZoom;
    sZoom = (float)sZoomTo;
    if (sZoomTo > 1 && samusX >= 0)
    {
        sCenterX = (float)(samusX * 8 + 4);
        sCenterY = (float)(samusY * 8 + 4);
    }
}

/* Moves the view, with its middle always over the explored part of the map */
static float PcMoveCenter(float center, float by, int lo, int hi)
{
    float to = center + by;

    if (by < 0.0f && to < (float)lo)
        to = center < (float)lo ? center : (float)lo;
    if (by > 0.0f && to > (float)hi)
        to = center > (float)hi ? center : (float)hi;
    return to;
}

static void PcMoveView(float dx, float dy)
{
    if (dx == 0.0f && dy == 0.0f)
        return;
    sViewMoved = 1;
    sCenterX = PcMoveCenter(sCenterX, dx, sMapBox[0], sMapBox[2]);
    sCenterY = PcMoveCenter(sCenterY, dy, sMapBox[1], sMapBox[3]);
    /* A zoom still going on goes on around the new middle */
    sPinScreenX = sPinScreenY = 0.0f;
    sPinX = sCenterX;
    sPinY = sCenterY;
}

void PcPauseWideZoom(void)
{
    int samusX, samusY;

    PcGamePauseArea(&samusX, &samusY);
    /* Around the middle of the screen... */
    sPinScreenX = sPinScreenY = 0.0f;
    sPinX = sCenterX;
    sPinY = sCenterY;
    if (!sViewMoved && samusX >= 0)
    {
        /* ...or, until the map is moved, between the game's view and Samus, twice as big */
        float x = (float)(sGameX + GBA_SCREEN_W / 2), y = (float)(sGameY + GBA_SCREEN_H / 2);

        sPinScreenX = 2.0f * (samusX * 8 + 4 - x);
        sPinScreenY = 2.0f * (samusY * 8 + 4 - y);
        sPinX = x + sPinScreenX;
        sPinY = y + sPinScreenY;
    }
    sZoomTo = sZoomTo == 1 ? 2 : 1;
    gPcConfig.mapZoom = sZoomTo;
    sZoomChanged = 1;
}

/* The game draws the arrows of the edges the map goes past */
static void PcSetArrows(void)
{
    float w = (W / 2 - EDGE) / sZoom, h = (H / 2 - EDGE) / sZoom;

    gPcPauseArrows = PAUSE_ARROWS_ON | ((float)sMapBox[2] > sCenterX + w ? PAUSE_ARROW_RIGHT : 0) |
        ((float)sMapBox[0] < sCenterX - w ? PAUSE_ARROW_LEFT : 0) | ((float)sMapBox[1] < sCenterY - h ? PAUSE_ARROW_UP : 0) |
        ((float)sMapBox[3] > sCenterY + h ? PAUSE_ARROW_DOWN : 0);
}

uint16_t PcPauseWideTouch(uint16_t keys, int touching, int x, int y)
{
    sIo = gPcIo;
    PcPlaceView();

    if (!touching)
    {
        sTouch = TOUCH_NONE;
    }
    else if (sTouch == TOUCH_NONE)
    {
        /* A new touch: a button, or the map to drag */
        uint16_t key = 0;

        if (y < ZONE_TOP_H && x < ZONE_SIDE_W)
            key = GBA_L;
        else if (y < ZONE_TOP_H && x >= W - ZONE_SIDE_W)
            key = GBA_R;
        else if (x >= ZONE_A_X && y >= ZONE_A_Y)
            key = GBA_A;
        if (key)
        {
            sTouch = TOUCH_BUTTON;
            sPressKey = key;
            sPressFrames = PRESS_FRAMES;
        }
        else
        {
            sTouch = TOUCH_DRAG;
        }
        sLastX = x;
        sLastY = y;
    }
    else if (sTouch == TOUCH_DRAG)
    {
        /* The map follows the finger */
        PcMoveView((sLastX - x) / sZoom, (sLastY - y) / sZoom);
        sLastX = x;
        sLastY = y;
    }

    /* The + pad moves it too, smoothly, in place of the game's moves by a cell */
    if (keys & GBA_PAD)
    {
        float step = PAD_STEP / sZoom;

        PcMoveView((keys & GBA_RIGHT) ? step : ((keys & GBA_LEFT) ? -step : 0.0f),
            (keys & GBA_DOWN) ? step : ((keys & GBA_UP) ? -step : 0.0f));
        keys &= ~GBA_PAD;
    }

    if (sZoom != (float)sZoomTo)
    {
        float left = (float)sZoomTo - sZoom;

        sZoom = left < ZOOM_SNAP && left > -ZOOM_SNAP ? (float)sZoomTo : sZoom + left * ZOOM_EASE;
        sCenterX = sPinX - sPinScreenX / sZoom;
        sCenterY = sPinY - sPinScreenY / sZoom;
    }
    PcSetArrows();

    if (sPressFrames > 0)
    {
        sPressFrames--;
        keys |= sPressKey;
    }
    return keys;
}

void PcPauseWideTouchReset(void)
{
    sTouch = TOUCH_NONE;
    sPressFrames = 0;
    gPcPauseArrows = 0;
}

void PcPauseWideClosed(void)
{
    sPlaced = 0;
    if (sZoomChanged)
        PcConfigSave();
    sZoomChanged = 0;
}

int PcPauseWideView(float* left, float* top, float* zoom, int* fade)
{
    float x, y;
    int evy;

    sIo = gPcIo;
    /* Black while the pause screen loads */
    if (((PcIo16(IO_BLDCNT) >> 6) & 3) == 3 && (PcIo16(IO_BLDCNT) & 0x3F) == 0x3F && (PcIo16(IO_BLDY) & 0x1F) >= 16)
        return 0;
    evy = PcIo16(IO_BLDY) & 0x1F;
    if (evy > 16)
        evy = 16;
    *fade = !PcFadeAll() ? 0 : ((PcIo16(IO_BLDCNT) & 0x40) ? -evy : evy);
    PcPlaceView();
    /* On whole screen pixels, so the map's are all the same size */
    x = sCenterX * sZoom - W / 2;
    y = sCenterY * sZoom - H / 2;
    x = (float)(int)(x + 4096.5f) - 4096.0f;
    y = (float)(int)(y + 4096.5f) - 4096.0f;
    *left = x / sZoom;
    *top = y / sZoom;
    *zoom = sZoom;
    return 1;
}
