/*
 * The bottom screen: the current area's map, Samus's cell blinking on it; on its right a button
 * for each weapon (missiles, super missiles, power bombs) with its ammo; below, a bar with the
 * area's name and a MENU button.
 *
 * Touching a weapon arms it until touched again (as if its button stayed held): missiles and
 * super missiles while standing, power bombs in the Morph Ball.
 *
 * The whole 32 x 32 map stays in a texture (gpu_3ds.c); the GPU shows the part around Samus,
 * enlarged twice (only part of the area: the pause screen still has the whole map), so following
 * her costs the CPU nothing. The CPU only redraws the map cells that changed (an 8x8 cell
 * is one 8x8 block of the tiled texture), a few a frame: a whole new area takes some frames.
 * The GPU redraws the screen only in the frames something on it changed.
 */
#include <3ds.h>
#include <stdio.h>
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
#define VIEW_W (BOTTOM_MAP_W / ZOOM)
#define VIEW_H (BOTTOM_MAP_H / ZOOM)
/* The view moves this fraction of the way to Samus a frame */
#define VIEW_EASE 4

/* Cells drawn a frame at most: a new area takes 8 frames */
#define CELLS_PER_FRAME 128

/* The MENU button, on the right of the bar */
#define MENU_W 72
#define MENU_X (BOTTOM_W - MENU_W - 4)

/* The weapon buttons, one above another right of the map */
#define SIDE_W (BOTTOM_W - BOTTOM_MAP_W)
#define WEAPON_H (BOTTOM_MAP_H / 3)
#define WEAPON_COUNT 3
#define ICON_SCALE 3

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
#define COLOR_SIDE       0xFF1C0C08
#define COLOR_WEAPON     0xFF402010
#define COLOR_WEAPON_ON  0xFF2878C8
#define COLOR_EDGE       0xFF805030
#define COLOR_EDGE_SEL   0xFFF0F0F0
#define COLOR_DIM        0xFF606060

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

/* The weapon kept armed by a touch: 0 none, else 1 + its weapon */
static int sSticky;
/* The weapon panel's state when last drawn */
static int sShownSide[10] = { -1 };
/* The arm button as the player held it last frame */
static int sArmHeld;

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
    PcGpuBottomFlush(0, 1, 0);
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
        PcGpuBottomFlush(1, 0, 0);
    return drawn != 0;
}

static void PcSideFill(uint32_t* side, int x, int y, int w, int h, uint32_t color)
{
    int i, j;

    for (j = y; j < y + h; j++)
        for (i = x; i < x + w; i++)
            side[j * SIDE_W + i] = color;
}

/* The weapon buttons, redrawn when what they show changed */
static int PcUpdateSide(int inGame, const int* ammo, const int* maxAmmo, int superSelected)
{
    static uint32_t side[SIDE_W * BOTTOM_MAP_H];
    int state[10];
    uint16_t* tex;
    int i, x, y;

    for (i = 0; i < WEAPON_COUNT; i++)
    {
        state[i] = inGame ? ammo[i] : -1;
        state[3 + i] = inGame ? maxAmmo[i] : -1;
    }
    state[6] = superSelected;
    state[7] = sSticky;
    state[8] = inGame;
    state[9] = 0;
    if (memcmp(state, sShownSide, sizeof(state)) == 0)
        return 0;
    memcpy(sShownSide, state, sizeof(state));

    PcSideFill(side, 0, 0, SIDE_W, BOTTOM_MAP_H, COLOR_SIDE);
    for (i = 0; i < WEAPON_COUNT; i++)
    {
        int top = i * WEAPON_H;
        int owned = inGame && maxAmmo[i] > 0;
        int on = sSticky == i + 1;
        /* The one SELECT picks: missiles or super missiles */
        int picked = owned && i < 2 && (i == 1) == (superSelected != 0);
        char text[8];

        PcSideFill(side, 3, top + 3, SIDE_W - 6, WEAPON_H - 6, picked ? COLOR_EDGE_SEL : COLOR_EDGE);
        PcSideFill(side, 5, top + 5, SIDE_W - 10, WEAPON_H - 10, on ? COLOR_WEAPON_ON : COLOR_WEAPON);
        if (!owned)
            continue;
        PcGameDrawWeaponIcon(&side[(top + 12) * SIDE_W + (SIDE_W - 16 * ICON_SCALE) / 2], SIDE_W, i, on, ICON_SCALE);
        snprintf(text, sizeof(text), "%d", ammo[i]);
        PcDrawTextScaled(side, SIDE_W, SIDE_W, BOTTOM_MAP_H, (SIDE_W - PcTextWidthScaled(text, 2)) / 2, top + 44, text,
            ammo[i] > 0 ? COLOR_TEXT : COLOR_DIM, 2);
    }

    tex = PcGpuBottomSide();
    for (y = 0; y < BOTTOM_MAP_H; y++)
        for (x = 0; x < SIDE_W; x++)
            tex[PcTexel(BOTTOM_SIDE_TEX_W, x, y)] = PcRgb565(side[y * SIDE_W + x]);
    PcGpuBottomFlush(0, 0, 1);
    return 1;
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
    int ammo[WEAPON_COUNT] = { 0 }, maxAmmo[WEAPON_COUNT] = { 0 }, superSelected = 0, morph, armed;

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

    if (!PcGameWeapons(ammo, maxAmmo, &superSelected, &morph, &armed))
        superSelected = -1;
    changed |= PcUpdateSide(inGame, ammo, maxAmmo, superSelected);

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
    int ammo[WEAPON_COUNT], maxAmmo[WEAPON_COUNT], superSelected, morph, armed, weapon;

    if (y >= BOTTOM_MAP_H)
        return x >= MENU_X - 4;
    if (x < BOTTOM_MAP_W || !PcGameWeapons(ammo, maxAmmo, &superSelected, &morph, &armed))
        return 0;

    weapon = y / WEAPON_H;
    if (weapon >= WEAPON_COUNT || maxAmmo[weapon] == 0)
        return 0;
    if (sSticky == weapon + 1)
        sSticky = 0;
    else
    {
        sSticky = weapon + 1;
        if (weapon < 2)
            PcGameSelectSuperMissiles(weapon == 1);
    }
    return 0;
}

uint16_t PcBottomKeys(uint16_t keys)
{
    int ammo[WEAPON_COUNT], maxAmmo[WEAPON_COUNT], superSelected, morph, armed;
    uint16_t arm = PcGameArmKey();
    int held = (keys & arm) != 0;

    /* Pressing the arm button takes over from the touch */
    if (held && !sArmHeld)
        sSticky = 0;
    sArmHeld = held;

    if (sSticky == 0 || !PcGameWeapons(ammo, maxAmmo, &superSelected, &morph, &armed))
        return keys;

    /* SELECT switched between missiles and super missiles: the armed one follows */
    if (sSticky <= 2)
        sSticky = superSelected ? 2 : 1;
    if (ammo[sSticky - 1] == 0)
    {
        sSticky = 0;
        return keys;
    }
    if ((sSticky == 3) == (morph != 0))
        keys |= arm;
    return keys;
}
