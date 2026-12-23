/*
 * The bottom screen during gameplay: Samus's energy, the area's map around her (her cell
 * blinking), the area's name, and on the right a button for each weapon with its ammo and a
 * MENU button. The top screen's HUD is hidden: all of it is here. Outside gameplay the screen
 * is black (touching it still opens the options).
 *
 * Touching a weapon arms it until touched again (as if its button stayed held): missiles and
 * super missiles while standing, power bombs in the Morph Ball.
 *
 * The CPU draws the interface into a canvas and copies only the parts that changed into a
 * texture; the whole 32 x 32 map stays in another texture and the GPU shows, enlarged, the part
 * around Samus, so following her costs the CPU nothing. The CPU redraws only the map cells
 * that changed, a few a frame. The GPU redraws the screen only in the frames something changed.
 */
#include <3ds.h>
#include <stdio.h>
#include <string.h>
#include "pc_platform.h"
#include "gpu_3ds.h"
#include "bottom_3ds.h"
#include "pause_wide_3ds.h"

#define BOTTOM_W 320
#define BOTTOM_H 240
#define CELL 8
#define MAP_SIZE 32
#define ZOOM 2

/* Panels: energy on top, the map, the area's name; the buttons on the right */
#define LEFT_X 4
#define LEFT_W 232
#define ENERGY_Y 4
#define ENERGY_H 26
#define MAP_Y 34
#define MAP_H 172
#define NAME_Y 210
#define NAME_H 26
#define BORDER 2
#define BUTTON_X 240
#define BUTTON_W 76
#define BUTTON_H 54
#define BUTTON_GAP 4
#define WEAPON_COUNT 3
#define MENU_Y (ENERGY_Y + WEAPON_COUNT * (BUTTON_H + BUTTON_GAP))
#define MENU_H (BOTTOM_H - 4 - MENU_Y)

/* The map inside its panel, and the part of the map it shows (map pixels) */
#define VIEW_X (LEFT_X + BORDER)
#define VIEW_Y (MAP_Y + BORDER)
#define VIEW_W (LEFT_W - 2 * BORDER)
#define VIEW_H (MAP_H - 2 * BORDER)
#define VIEW_MAP_W (VIEW_W / ZOOM)
#define VIEW_MAP_H (VIEW_H / ZOOM)
/* The view moves this fraction of the way to Samus a frame */
#define VIEW_EASE 4

/* Cells drawn a frame at most: a new area takes 8 frames */
#define CELLS_PER_FRAME 128
/* Frames the marker stays lit, and dark */
#define BLINK_FRAMES 16
/* Energy: the HUD's digits and tanks, twice as big */
#define HUD_SCALE 2
#define TANK_STEP (6 * HUD_SCALE + 1)

/* 0xAABBGGRR */
#define COLOR_SCREEN     0xFF301408
#define COLOR_FRAME      0xFFD0A050
#define COLOR_PANEL      0xFF200C04
#define COLOR_GRID       0xFF301808
#define COLOR_BUTTON     0xFF482410
#define COLOR_BUTTON_ON  0xFF2878C8
#define COLOR_FRAME_SEL  0xFFF0F0F0
#define COLOR_TEXT       0xFFE8E8E8
#define COLOR_DIM        0xFF606060
#define COLOR_MARKER     0xC0F0F0F0

/* A map entry no map has: the cell must be drawn */
#define CELL_UNDRAWN 0xFFFF

static const char* const sAreaNames[] = {
    "BRINSTAR", "KRAID", "NORFAIR", "RIDLEY", "TOURIAN", "CRATERIA", "CHOZODIA",
};

/* The interface as drawn, before its parts are copied into the texture */
static uint32_t sCanvas[BOTTOM_W * BOTTOM_H];
static int sUiDrawn;
/* What each part of the interface shows: redrawn when it changes */
static int sShownEnergy[2] = { -1, -1 };
static int sShownArea = -2;
static int sShownButton[WEAPON_COUNT][4];

/* The map entry each cell of the map texture shows */
static uint16_t sShownTiles[MAP_SIZE * MAP_SIZE];
static int sMapInit;
/* Top left of the view, in map pixels */
static int sViewX = -1, sViewY = -1;
/* What the screen shows */
static struct PcBottomView sShownView;
static int sViewSent;

/* The weapon kept armed by a touch: 0 none, else 1 + its weapon */
static int sSticky;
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

/* ---------------------------------------------------------------- Interface */

static void PcFill(int x, int y, int w, int h, uint32_t color)
{
    int i, j;

    for (j = y; j < y + h; j++)
        for (i = x; i < x + w; i++)
            sCanvas[j * BOTTOM_W + i] = color;
}

/* A panel: a frame and its inside */
static void PcPanel(int x, int y, int w, int h, uint32_t frame, uint32_t inside)
{
    PcFill(x, y, w, h, frame);
    PcFill(x + BORDER, y + BORDER, w - 2 * BORDER, h - 2 * BORDER, inside);
}

static void PcText(int x, int y, const char* text, uint32_t color)
{
    PcDrawTextScaled(sCanvas, BOTTOM_W, BOTTOM_W, BOTTOM_H, x, y, text, color, 2);
}

/* Copies a part of the canvas into the interface texture */
static void PcCommit(int x0, int y0, int w, int h)
{
    uint16_t* tex = PcGpuBottomUi();
    int x, y;

    for (y = y0; y < y0 + h; y++)
        for (x = x0; x < x0 + w; x++)
            tex[PcTexel(BOTTOM_UI_TEX_W, x, y)] = PcRgb565(sCanvas[y * BOTTOM_W + x]);
}

static void PcDrawEnergy(int energy, int maxEnergy)
{
    int tanks = maxEnergy / 100, full = energy / 100, rest = energy % 100, i;
    int digitY = ENERGY_Y + (ENERGY_H - 7 * HUD_SCALE) / 2;
    int tankY = ENERGY_Y + (ENERGY_H - 6 * HUD_SCALE) / 2;

    PcPanel(LEFT_X, ENERGY_Y, LEFT_W, ENERGY_H, COLOR_FRAME, COLOR_PANEL);
    PcText(LEFT_X + 8, ENERGY_Y + 6, "EN", COLOR_TEXT);
    PcGameDrawEnergyDigit(&sCanvas[digitY * BOTTOM_W + LEFT_X + 34], BOTTOM_W, rest / 10, HUD_SCALE);
    PcGameDrawEnergyDigit(&sCanvas[digitY * BOTTOM_W + LEFT_X + 34 + 7 * HUD_SCALE], BOTTOM_W, rest % 10, HUD_SCALE);
    for (i = 0; i < tanks && i < 12; i++)
        PcGameDrawEnergyTank(&sCanvas[tankY * BOTTOM_W + LEFT_X + 66 + i * TANK_STEP], BOTTOM_W, i < full, HUD_SCALE);
    PcCommit(LEFT_X, ENERGY_Y, LEFT_W, ENERGY_H);
}

static void PcDrawName(int area)
{
    const char* name = area >= 0 && area < (int)(sizeof(sAreaNames) / sizeof(sAreaNames[0])) ? sAreaNames[area] : "";

    PcPanel(LEFT_X, NAME_Y, LEFT_W, NAME_H, COLOR_FRAME, COLOR_PANEL);
    PcText(LEFT_X + (LEFT_W - PcTextWidthScaled(name, 2)) / 2, NAME_Y + 6, name, COLOR_TEXT);
    PcCommit(LEFT_X, NAME_Y, LEFT_W, NAME_H);
}

static void PcDrawButton(int i, int owned, int on, int picked, int ammo)
{
    int y = ENERGY_Y + i * (BUTTON_H + BUTTON_GAP);
    char text[8];

    PcPanel(BUTTON_X, y, BUTTON_W, BUTTON_H, picked ? COLOR_FRAME_SEL : COLOR_FRAME, on ? COLOR_BUTTON_ON : COLOR_BUTTON);
    if (owned)
    {
        /* The icon upright on the left (16 x 32), the ammo on its right */
        PcGameDrawWeaponIcon(&sCanvas[(y + (BUTTON_H - 32) / 2) * BOTTOM_W + BUTTON_X + 8], BOTTOM_W, i, on, 2, 1);
        snprintf(text, sizeof(text), "%d", ammo);
        PcText(BUTTON_X + 30 + (BUTTON_W - 34 - PcTextWidthScaled(text, 2)) / 2, y + (BUTTON_H - 14) / 2, text,
            ammo > 0 ? COLOR_TEXT : COLOR_DIM);
    }
    PcCommit(BUTTON_X, y, BUTTON_W, BUTTON_H);
}

/* The parts that never change: the background, the map's frame (the options open from the pause
   screen, with L) */
static void PcDrawStatic(void)
{
    PcFill(0, 0, BOTTOM_W, BOTTOM_H, COLOR_SCREEN);
    PcPanel(LEFT_X, MAP_Y, LEFT_W, MAP_H, COLOR_FRAME, COLOR_PANEL);
    PcCommit(0, 0, BOTTOM_W, BOTTOM_H);
}

/* Redraws what changed; whether anything did */
static int PcUpdateUi(int area)
{
    int energy = 0, maxEnergy = 0, changed = 0, i;
    int ammo[WEAPON_COUNT], maxAmmo[WEAPON_COUNT], superSelected, morph, armed;

    if (!sUiDrawn)
    {
        PcDrawStatic();
        sUiDrawn = 1;
        changed = 1;
        sShownEnergy[0] = sShownArea = -2;
        for (i = 0; i < WEAPON_COUNT; i++)
            sShownButton[i][0] = -2;
    }

    PcGameEnergy(&energy, &maxEnergy);
    if (energy != sShownEnergy[0] || maxEnergy != sShownEnergy[1])
    {
        sShownEnergy[0] = energy;
        sShownEnergy[1] = maxEnergy;
        PcDrawEnergy(energy, maxEnergy);
        changed = 1;
    }

    if (area != sShownArea)
    {
        sShownArea = area;
        PcDrawName(area);
        changed = 1;
    }

    if (PcGameWeapons(ammo, maxAmmo, &superSelected, &morph, &armed))
    {
        for (i = 0; i < WEAPON_COUNT; i++)
        {
            int state[4];

            state[0] = maxAmmo[i] > 0;
            state[1] = sSticky == i + 1;
            /* The one SELECT picks: missiles or super missiles */
            state[2] = state[0] && i < 2 && (i == 1) == (superSelected != 0);
            state[3] = ammo[i];
            if (memcmp(state, sShownButton[i], sizeof(state)) != 0)
            {
                memcpy(sShownButton[i], state, sizeof(state));
                PcDrawButton(i, state[0], state[1], state[2], state[3]);
                changed = 1;
            }
        }
    }

    if (changed)
        PcGpuBottomFlush(1, 0);
    return changed;
}

/* ---------------------------------------------------------------- Map */

/* An empty cell of the pause screen's grid: a line on its top and left */
static void PcEmptyCell(uint32_t* cell)
{
    int i;

    for (i = 0; i < CELL * CELL; i++)
        cell[i] = (i < CELL || i % CELL == 0) ? COLOR_GRID : COLOR_PANEL;
}

/* Redraws up to `limit` cells that differ from `tiles`; whether any was */
static int PcUpdateCells(const uint16_t* tiles, int limit)
{
    uint16_t* tex = NULL;
    uint32_t cell[CELL * CELL];
    int i, x, y, drawn = 0;

    for (i = 0; i < MAP_SIZE * MAP_SIZE && drawn < limit; i++)
    {
        uint16_t entry = tiles != NULL ? tiles[i] : CELL_UNDRAWN;

        if (entry == sShownTiles[i])
            continue;
        if (tex == NULL)
            tex = PcGpuBottomMap();
        PcEmptyCell(cell);
        if (tiles != NULL && !PcGameMapEmpty(entry))
            PcGameMapDrawTile(cell, CELL, entry);
        for (y = 0; y < CELL; y++)
            for (x = 0; x < CELL; x++)
                tex[PcTexel(BOTTOM_MAP_TEX_W, (i % MAP_SIZE) * CELL + x, (i / MAP_SIZE) * CELL + y)] =
                    PcRgb565(cell[y * CELL + x]);
        sShownTiles[i] = entry;
        drawn++;
    }
    if (drawn)
        PcGpuBottomFlush(0, 1);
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

/* ---------------------------------------------------------------- The pause screen's map */

/* The pause screen's map with the game's own graphics, extended to this screen, as drawn */
static uint32_t sPauseUi[PAUSE_WIDE_W * PAUSE_WIDE_H];
static uint16_t sPauseMap[PAUSE_MAP_TEX_W * PAUSE_MAP_TEX_W];

static void PcPauseWideFrame(struct PcBottomView* view)
{
    uint16_t grid[CELL * CELL];
    /* Where each texel of a block goes: a block is 64 texels in a row in the texture */
    static uint8_t order[CELL * CELL];
    int flags, i, k;

    if (order[1] == 0)
        for (i = 0; i < CELL * CELL; i++)
            order[i] = (uint8_t)PcTexel(CELL, i % CELL, i / CELL);

    view->pause = 1;
    view->show = PcPauseWideView(&view->pauseX, &view->pauseY, &view->pauseZoom, &view->pauseFade);
    if (!view->show)
        return;
    flags = PcPauseWideRender(sPauseUi, sPauseMap, grid);
    if (flags & PAUSE_UI)
    {
        uint32_t* tex = PcGpuPauseUi();

        for (i = 0; i < (PAUSE_WIDE_W / CELL) * (PAUSE_WIDE_H / CELL); i++)
        {
            int x = i % (PAUSE_WIDE_W / CELL) * CELL, y = i / (PAUSE_WIDE_W / CELL) * CELL;
            uint32_t* to = &tex[PcTexel(BOTTOM_UI_TEX_W, x, y)];
            const uint32_t* from = &sPauseUi[y * PAUSE_WIDE_W + x];

            if (gPcPauseWideDirty[i])
                for (k = 0; k < CELL * CELL; k++)
                    to[order[k]] = from[(k / CELL) * PAUSE_WIDE_W + k % CELL];
        }
    }
    if (flags & PAUSE_MAP)
    {
        uint16_t* tex = PcGpuPauseMap();

        for (i = 0; i < PAUSE_MAP_CELLS * PAUSE_MAP_CELLS; i++)
        {
            int x = i % PAUSE_MAP_CELLS * CELL, y = i / PAUSE_MAP_CELLS * CELL;
            uint16_t* to = &tex[PcTexel(PAUSE_MAP_TEX_W, x, y)];
            const uint16_t* from = &sPauseMap[y * PAUSE_MAP_TEX_W + x];

            if (gPcPauseMapDirty[i])
                for (k = 0; k < CELL * CELL; k++)
                    to[order[k]] = from[(k / CELL) * PAUSE_MAP_TEX_W + k % CELL];
        }
    }
    if (flags & PAUSE_GRID)
    {
        uint16_t* tex = PcGpuPauseGrid();

        for (k = 0; k < CELL * CELL; k++)
            tex[order[k]] = grid[k];
    }
    if (flags)
        PcGpuPauseFlush(flags & PAUSE_MAP, flags & PAUSE_GRID, flags & PAUSE_UI);
}

/* ---------------------------------------------------------------- Frame */

void PcBottomFrame(unsigned frame)
{
    struct PcBottomView view;
    int mode = PcGameBottomMode(), area, x, y, changed = 0;

    memset(&view, 0, sizeof(view));
    /* The pause screen's map: the game's own, extended to this screen */
    if (mode == 2 && PcGamePauseWide())
    {
        PcGpuSetGameScreen(PC_GAME_BOTTOM_VIEW, 0);
        PcPauseWideFrame(&view);
        sShownView = view;
        sViewSent = 0;
        PcGpuSetBottom(&view);
        return;
    }

    /* Other pause screens and cutscenes: the game draws itself on this screen; the interface comes back after */
    PcGpuSetGameScreen(mode == 2 ? PC_GAME_BOTTOM_1X : (mode == 3 ? PC_GAME_BOTTOM_FIT : PC_GAME_TOP),
        PcGameSteady() && (frame & 3) == 0);
    if (mode != 2)
        PcPauseWideClosed();
    if (mode >= 2)
    {
        sViewSent = 0;
        return;
    }

    if (mode == 1 && PcGameMapInfo(&area, &x, &y))
    {
        /* Samus's cell in the middle, unless the map's edge is closer */
        int targetX = PcClamp(x * CELL + CELL / 2 - VIEW_MAP_W / 2, 0, MAP_SIZE * CELL - VIEW_MAP_W);
        int targetY = PcClamp(y * CELL + CELL / 2 - VIEW_MAP_H / 2, 0, MAP_SIZE * CELL - VIEW_MAP_H);

        if (!sMapInit)
        {
            /* Every cell differs: drawn on the first frames */
            memset(sShownTiles, 0, sizeof(sShownTiles));
            sMapInit = 1;
        }
        if (area != sShownArea || sViewX < 0)
        {
            sViewX = targetX;
            sViewY = targetY;
        }
        else
        {
            sViewX = PcEase(sViewX, targetX);
            sViewY = PcEase(sViewY, targetY);
        }
        changed |= PcUpdateUi(area);
        changed |= PcUpdateCells(PcGameMapTiles(), CELLS_PER_FRAME);

        view.show = 1;
        view.viewX = VIEW_X;
        view.viewY = VIEW_Y;
        view.viewW = VIEW_W;
        view.viewH = VIEW_H;
        view.mapX = sViewX;
        view.mapY = sViewY;
        view.zoom = ZOOM;
        if (((frame / BLINK_FRAMES) & 1) == 0)
        {
            view.markerX = VIEW_X + (x * CELL + 1 - sViewX) * ZOOM;
            view.markerY = VIEW_Y + (y * CELL + 1 - sViewY) * ZOOM;
            view.markerW = view.markerH = (CELL - 1) * ZOOM;
            view.markerColor = COLOR_MARKER;
        }
    }

    if (changed || !sViewSent || memcmp(&view, &sShownView, sizeof(view)) != 0)
    {
        sShownView = view;
        sViewSent = 1;
        PcGpuSetBottom(&view);
    }
}

int PcBottomTouch(int x, int y)
{
    int ammo[WEAPON_COUNT], maxAmmo[WEAPON_COUNT], superSelected, morph, armed, weapon;

    /* The game on this screen: the touch is its own. Elsewhere outside gameplay, the screen is
       black: any touch opens the options */
    if (PcGameBottomMode() >= 2)
        return 0;
    if (PcGameBottomMode() != 1)
        return 1;
    if (x < BUTTON_X)
        return 0;
    if (!PcGameWeapons(ammo, maxAmmo, &superSelected, &morph, &armed))
        return 0;

    weapon = (y - ENERGY_Y) / (BUTTON_H + BUTTON_GAP);
    if (weapon < 0 || weapon >= WEAPON_COUNT || maxAmmo[weapon] == 0)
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
