/*
 * The bottom screen: the current area's map, Samus's cell blinking on it, and a bar with the
 * area's name and a MENU button.
 *
 * The whole 32 x 32 map stays in a texture (gpu_3ds.c); the GPU shows the part around Samus,
 * enlarged twice (only part of the area: the pause screen still has the whole map), so following
 * her costs the CPU nothing. The CPU only redraws the map cells that changed (an 8x8 cell
 * is one 8x8 block of the tiled texture), a few a frame: a whole new area takes some frames.
 * The GPU redraws the screen only in the frames something on it changed.
 */
#include <3ds.h>
#include <string.h>
#include "pc_platform.h"
#include "gpu_3ds.h"
#include "bottom_3ds.h"

#define BOTTOM_W 320
#define BOTTOM_H 240
#define CELL 8
#define MAP_SIZE 32
#define BAR_H (BOTTOM_H - BOTTOM_MAP_H)
#define ZOOM 2
/* The part of the map on the screen, in map pixels */
#define VIEW_W (BOTTOM_W / ZOOM)
#define VIEW_H (BOTTOM_MAP_H / ZOOM)
/* The view moves this fraction of the way to Samus a frame */
#define VIEW_EASE 4

/* Cells drawn a frame at most: a new area takes 8 frames */
#define CELLS_PER_FRAME 128

/* The MENU button, on the right of the bar */
#define MENU_W 72
#define MENU_X (BOTTOM_W - MENU_W - 4)

/* Frames the marker stays lit, and dark */
#define BLINK_FRAMES 16

/* 0xAABBGGRR */
#define COLOR_BACKGROUND 0xFF200C04
#define COLOR_GRID       0xFF301808
#define COLOR_BAR        0xFF281410
#define COLOR_BAR_LINE   0xFF805030
#define COLOR_BUTTON     0xFF583018
#define COLOR_TEXT       0xFFE8E8E8
#define COLOR_MARKER     0xC0F0F0F0

/* A map entry no map has: the cell must be drawn */
#define CELL_UNDRAWN 0xFFFF

static const char* const sAreaNames[] = {
    "BRINSTAR", "KRAID", "NORFAIR", "RIDLEY", "TOURIAN", "CRATERIA", "CHOZODIA",
};

/* The map entry each cell of the texture shows */
static uint16_t sShownTiles[MAP_SIZE * MAP_SIZE];
static int sShownArea = -2;
/* Top left of the view, in map pixels */
static int sViewX = -1, sViewY = -1;
static int sInit;
/* What the screen shows */
static int sShownState[4] = { -1, -1, -1, -1 };

/* Index of texel (x, y) of a tiled texture `width` texels wide */
static inline uint32_t PcTexel(int width, int x, int y)
{
    return (uint32_t)((y >> 3) * (width / 8) * 64 + (x >> 3) * 64 + ((x & 1) | ((x & 2) << 1) | ((x & 4) << 2)) +
                      (((y & 1) << 1) | ((y & 2) << 2) | ((y & 4) << 3)));
}

static inline uint16_t PcRgb565(uint32_t c)
{
    return (uint16_t)(((c & 0xF8) << 8) | ((c >> 5) & 0x7E0) | ((c >> 19) & 0x1F));
}

/* An empty cell of the pause screen's grid: a line on its top and left */
static void PcEmptyCell(uint32_t* cell)
{
    int i;

    for (i = 0; i < CELL * CELL; i++)
        cell[i] = (i < CELL || i % CELL == 0) ? COLOR_GRID : COLOR_BACKGROUND;
}

/* Copies an 8x8 ABGR cell into the map texture's cell (cx, cy) */
static void PcPutCell(uint16_t* tex, int cx, int cy, const uint32_t* cell)
{
    int x, y;

    for (y = 0; y < CELL; y++)
        for (x = 0; x < CELL; x++)
            tex[PcTexel(BOTTOM_MAP_TEX_W, cx * CELL + x, cy * CELL + y)] = PcRgb565(cell[y * CELL + x]);
}

static void PcBarFill(uint32_t* bar, int x, int y, int w, int h, uint32_t color)
{
    int i, j;

    for (j = y; j < y + h; j++)
        for (i = x; i < x + w; i++)
            bar[j * BOTTOM_W + i] = color;
}

/* The bar: the area's name and the MENU button */
static void PcDrawBar(int area)
{
    static uint32_t bar[BOTTOM_W * BAR_H];
    uint16_t* tex;
    const char* name;
    int x, y;

    PcBarFill(bar, 0, 0, BOTTOM_W, BAR_H, COLOR_BAR);
    PcBarFill(bar, 0, 0, BOTTOM_W, 1, COLOR_BAR_LINE);
    name = area >= 0 && area < (int)(sizeof(sAreaNames) / sizeof(sAreaNames[0])) ? sAreaNames[area] : "";
    PcDrawTextScaled(bar, BOTTOM_W, BOTTOM_W, BAR_H, 8, 6, name, COLOR_TEXT, 2);
    PcBarFill(bar, MENU_X, 3, MENU_W, BAR_H - 5, COLOR_BUTTON);
    PcDrawTextScaled(bar, BOTTOM_W, BOTTOM_W, BAR_H, MENU_X + (MENU_W - PcTextWidthScaled("MENU", 2)) / 2, 6, "MENU",
        COLOR_TEXT, 2);

    tex = PcGpuBottomBar();
    for (y = 0; y < BAR_H; y++)
        for (x = 0; x < BOTTOM_W; x++)
            tex[PcTexel(BOTTOM_BAR_TEX_W, x, y)] = PcRgb565(bar[y * BOTTOM_W + x]);
    PcGpuBottomFlush(0, 1);
}

/* Redraws up to CELLS_PER_FRAME cells that differ from `tiles`; whether any was */
static int PcUpdateCells(const uint16_t* tiles)
{
    uint16_t* tex = NULL;
    uint32_t cell[CELL * CELL];
    int i, drawn = 0;

    for (i = 0; i < MAP_SIZE * MAP_SIZE && drawn < CELLS_PER_FRAME; i++)
    {
        uint16_t entry = tiles != NULL ? tiles[i] : CELL_UNDRAWN;

        if (entry == sShownTiles[i])
            continue;
        if (tex == NULL)
            tex = PcGpuBottomMap();
        PcEmptyCell(cell);
        if (tiles != NULL && !PcGameMapEmpty(entry))
            PcGameMapDrawTile(cell, CELL, entry);
        PcPutCell(tex, i % MAP_SIZE, i / MAP_SIZE, cell);
        sShownTiles[i] = entry;
        drawn++;
    }
    if (drawn)
        PcGpuBottomFlush(1, 0);
    return drawn != 0;
}

/* One step of the view toward `target`, at least a pixel */
static int PcEase(int view, int target)
{
    int step = (target - view) / VIEW_EASE;

    if (step == 0)
        step = target > view ? 1 : (target < view ? -1 : 0);
    return view + step;
}

static int PcClamp(int v, int lo, int hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

void PcBottomFrame(unsigned frame)
{
    int area = -1, x = 0, y = 0, changed = 0, inGame;
    const uint16_t* tiles = NULL;
    int state[4];

    if (!sInit)
    {
        /* Every cell drawn empty on the first frames */
        memset(sShownTiles, 0, sizeof(sShownTiles));
        sInit = 1;
        changed = 1;
    }

    inGame = PcGameMapInfo(&area, &x, &y);
    if (inGame)
        tiles = PcGameMapTiles();
    else
        area = sShownArea < -1 ? -1 : sShownArea;

    if (area != sShownArea)
    {
        PcDrawBar(area);
        sShownArea = area;
        changed = 1;
    }
    if (inGame)
    {
        /* Samus's cell in the middle, unless the map's edge is closer */
        int targetX = PcClamp(x * CELL + CELL / 2 - VIEW_W / 2, 0, MAP_SIZE * CELL - VIEW_W);
        int targetY = PcClamp(y * CELL + CELL / 2 - VIEW_H / 2, 0, MAP_SIZE * CELL - VIEW_H);

        changed |= PcUpdateCells(tiles);
        if (sViewX < 0 || area != sShownState[0])
        {
            sViewX = targetX;
            sViewY = targetY;
        }
        else
        {
            sViewX = PcEase(sViewX, targetX);
            sViewY = PcEase(sViewY, targetY);
        }
    }
    else if (sShownArea < 0)
    {
        changed |= PcUpdateCells(NULL);
        sViewX = sViewY = 0;
    }

    state[0] = area;
    state[1] = sViewX;
    state[2] = sViewY;
    state[3] = inGame && ((frame / BLINK_FRAMES) & 1) == 0;

    if (changed || memcmp(state, sShownState, sizeof(state)) != 0)
    {
        memcpy(sShownState, state, sizeof(state));
        PcGpuSetBottom(sViewX, sViewY, ZOOM, (x * CELL + 1 - sViewX) * ZOOM, (y * CELL + 1 - sViewY) * ZOOM,
            state[3] ? (CELL - 1) * ZOOM : 0, (CELL - 1) * ZOOM, COLOR_MARKER);
    }
}

int PcBottomTouch(int x, int y)
{
    return y >= BOTTOM_MAP_H && x >= MENU_X - 4;
}
