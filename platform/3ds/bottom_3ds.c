/*
 * The bottom screen during gameplay, as the inside of Samus's visor: the pause screen's frame and
 * bars (with the area's name) over the status screen's background, and on it cards with Samus's
 * energy, the area's map around her (her icon on it), and a button for each weapon with its ammo;
 * a button in the bottom bar presses START: the map, and from it the options. The top screen's HUD is hidden: all of it is
 * here. Outside gameplay the screen is black (touching it still opens the options).
 *
 * Touching a weapon arms it until touched again (as if its button stayed held): missiles and
 * super missiles while standing, power bombs in the Morph Ball.
 *
 * The CPU draws the interface into a canvas and copies only the parts that changed into a
 * texture; the whole 32 x 32 map stays in another texture and the GPU shows, enlarged, the part
 * around Samus through a window in the interface, so following her costs the CPU nothing. The CPU
 * redraws only the map cells that changed, a few a frame. The GPU redraws the screen only in the
 * frames something changed.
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

/* The cards: the energy hangs from the top bar, the map, the weapons on the right */
#define ENERGY_X 24
#define ENERGY_Y 9
#define ENERGY_W 272
#define ENERGY_H 37
#define MAP_X 13
#define MAP_Y 50
#define MAP_W 221
#define MAP_H 178
#define BUTTON_X 238
#define BUTTON_Y 50
#define BUTTON_W 69
#define BUTTON_H 58
#define BUTTON_STEP 60
#define WEAPON_COUNT 3
/* How much their corners are cut */
#define CUT 7
/* The name box: its inside; the MENU button, the same box upside down in the bottom bar */
#define NAME_X 136
#define NAME_Y 3
#define BOX_X 132
#define BOX_W 56
#define BOX_H 16
/* What touching reaches of the MENU button: more than what shows */
#define MENU_TOUCH_X 112
#define MENU_TOUCH_W 96
#define MENU_TOUCH_Y 212

/* Where the map goes (the card's edge covers its border), and the part of the map it shows */
#define VIEW_X (MAP_X + 1)
#define VIEW_Y (MAP_Y + 1)
#define VIEW_W (MAP_W - 1)
#define VIEW_H (MAP_H - 2)
#define VIEW_MAP_W (VIEW_W / ZOOM)
#define VIEW_MAP_H (VIEW_H / ZOOM)
/* The view moves this fraction of the way to Samus a frame */
#define VIEW_EASE 4

/* Cells drawn a frame at most: a new area takes 8 frames */
#define CELLS_PER_FRAME 128
/* Samus's icon: beside the screen in the interface's texture, a frame below the other */
#define ICON_X BOTTOM_W
#define ICON_W 16
#define ICON_H 8
#define ICON_FRAMES 4
/* The digits and tanks of the energy, the weapons' icons and their ammo, enlarged */
#define ENERGY_SCALE 3
#define TANK_SCALE 2
#define TANK_STEP 16
#define ICON_SCALE 3
#define AMMO_SCALE 2

/* 0xAABBGGRR */
#define COLOR_EDGE       0xFFB5BD42
#define COLOR_EDGE_IN    0xFF524A10
#define COLOR_PICKED     0xFF30D8F8
#define COLOR_PICKED_IN  0xFF0A5A6E
#define COLOR_OFF        0xFF686428
#define COLOR_OFF_IN     0xFF2C280C
/* What a card's inside mixes with the visor behind it: dark, or lit */
#define COLOR_CARD       0xFF060800
#define COLOR_CARD_ON    0xFF1890E8
#define COLOR_MENU_TEXT  0xFF58F8F8

/* A map entry no map has: the cell must be drawn */
#define CELL_UNDRAWN 0xFFFF
/* The pause screen's empty grid */
#define EMPTY_CELL 0x1140

/* The interface as drawn, before its parts are copied into the texture */
static uint32_t sCanvas[BOTTOM_W * BOTTOM_H];
/* The visor without the cards, made once */
static uint32_t sVisor[BOTTOM_W * BOTTOM_H];
static int sVisorMade;
static int sUiDrawn;
/* What each part of the interface shows: redrawn when it changes */
static int sShownEnergy[2] = { -1, -1 };
static int sShownArea = -2;
static int sShownSuitless = -1;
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
/* Frames START stays pressed after touching the MENU button */
#define START_KEY 0x0008
#define START_FRAMES 3
static int sStartFrames;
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

/* As the interface's texture takes it: see-through where alpha is 0 */
static inline uint16_t PcRgba5551(uint32_t c)
{
    return (uint16_t)(((c & 0xF8) << 8) | ((c >> 5) & 0x7C0) | ((c >> 18) & 0x3E) | ((c >> 24) != 0));
}

/* ---------------------------------------------------------------- Interface */

/* Copies a part of the canvas into the interface texture */
static void PcCommit(int x0, int y0, int w, int h)
{
    uint16_t* tex = PcGpuBottomUi();
    int x, y;

    for (y = y0; y < y0 + h; y++)
        for (x = x0; x < x0 + w; x++)
            tex[PcTexel(BOTTOM_UI_TEX_W, x, y)] = PcRgba5551(sCanvas[y * BOTTOM_W + x]);
}

/* 3 parts of a and 7 of b */
static uint32_t PcMix(uint32_t a, uint32_t b)
{
    uint32_t rb = ((a & 0xFF00FF) * 77 + (b & 0xFF00FF) * 179) >> 8, g = ((a & 0xFF00) * 77 + (b & 0xFF00) * 179) >> 8;

    return 0xFF000000 | (rb & 0xFF00FF) | (g & 0xFF00);
}

/* A card, over the visor: a line around it, a darker one inside. Two of its corners are cut: the
   top left and the bottom right, or both at the bottom for the one that hangs from the top bar.
   Its inside mixes `inside` with the visor; 0 leaves a window */
static void PcCard(int x0, int y0, int w, int h, uint32_t edge, uint32_t edgeIn, uint32_t inside, int hangs)
{
    int x, y;

    for (y = 0; y < h; y++)
    {
        int up = h - 1 - y, left = CUT - (hangs ? up : y), right = w - 1 - (up < CUT ? CUT - up : 0);

        if (left < 0)
            left = 0;
        for (x = 0; x < w; x++)
        {
            uint32_t back = sVisor[(y0 + y) * BOTTOM_W + x0 + x], c = back;

            if (x >= left && x <= right && (back & 0xFF000000) != PAUSE_VISOR_BAR)
            {
                int d = x - left < right - x ? x - left : right - x;

                if (up < d)
                    d = up;
                if (!hangs && y < d)
                    d = y;
                c = d == 0 ? edge : (d == 1 ? edgeIn : (inside != 0 ? PcMix(back, inside) : 0));
            }
            sCanvas[(y0 + y) * BOTTOM_W + x0 + x] = c;
        }
    }
}

static void PcDrawEnergy(int energy, int maxEnergy)
{
    int tanks = maxEnergy / 100, full = energy / 100, rest = energy % 100, i;
    uint32_t* row = &sCanvas[(ENERGY_Y + 10) * BOTTOM_W + ENERGY_X];

    PcCard(ENERGY_X, ENERGY_Y, ENERGY_W, ENERGY_H, COLOR_EDGE, COLOR_EDGE_IN, COLOR_CARD, 1);
    PcGameDrawEnergyDigit(row + 9, BOTTOM_W, rest / 10, ENERGY_SCALE);
    PcGameDrawEnergyDigit(row + 32, BOTTOM_W, rest % 10, ENERGY_SCALE);
    for (i = 0; i < tanks && i < 12; i++)
        PcGameDrawEnergyTank(row + 4 * BOTTOM_W + 68 + i * TANK_STEP, BOTTOM_W, i < full, TANK_SCALE);
    PcCommit(ENERGY_X, ENERGY_Y, ENERGY_W, ENERGY_H);
}

static void PcDrawName(int area)
{
    PcPauseWideAreaName(&sCanvas[NAME_Y * BOTTOM_W + NAME_X], BOTTOM_W, area);
    PcCommit(NAME_X, NAME_Y, 48, 8);
}

static void PcDrawButton(int i, int owned, int on, int picked, int ammo)
{
    int y0 = BUTTON_Y + i * BUTTON_STEP, x, y, x0 = 16 * ICON_SCALE, x1 = 0, n;
    static uint32_t icon[16 * ICON_SCALE * 8 * ICON_SCALE];
    uint32_t* to;
    char text[8];

    PcCard(BUTTON_X, y0, BUTTON_W, BUTTON_H, picked ? COLOR_PICKED : (owned ? COLOR_EDGE : COLOR_OFF),
        picked ? COLOR_PICKED_IN : (owned ? COLOR_EDGE_IN : COLOR_OFF_IN), on ? COLOR_CARD_ON : COLOR_CARD, 0);
    if (owned)
    {
        /* The icon, without the black around it, in the middle by what shows of it */
        memset(icon, 0, sizeof(icon));
        PcGameDrawWeaponIcon(icon, 16 * ICON_SCALE, i, 0, ICON_SCALE, 0);
        for (n = 0; n < (int)(sizeof(icon) / sizeof(icon[0])); n++)
        {
            x = n % (16 * ICON_SCALE);
            if ((icon[n] & 0xFFFFFF) == 0)
                continue;
            if (x < x0) x0 = x;
            if (x > x1) x1 = x;
        }
        to = &sCanvas[(y0 + 7) * BOTTOM_W + BUTTON_X + (BUTTON_W - (x1 - x0 + 1)) / 2 - x0];
        for (y = 0; y < 8 * ICON_SCALE; y++)
            for (x = x0; x <= x1; x++)
                if ((icon[y * 16 * ICON_SCALE + x] & 0xFFFFFF) != 0)
                    to[y * BOTTOM_W + x] = icon[y * 16 * ICON_SCALE + x];

        /* The ammo, dimmed when there is none */
        n = snprintf(text, sizeof(text), "%d", ammo);
        to = &sCanvas[(y0 + 36) * BOTTOM_W + BUTTON_X + (BUTTON_W - n * 7 * AMMO_SCALE) / 2 + 1];
        for (x = 0; x < n; x++)
            PcGameDrawEnergyDigit(to + x * 7 * AMMO_SCALE, BOTTOM_W, text[x] - '0', AMMO_SCALE);
        if (ammo == 0)
            for (y = 0; y < 7 * AMMO_SCALE; y++)
                for (x = 0; x < 7 * AMMO_SCALE; x++)
                    to[y * BOTTOM_W + x] = PcMix(to[y * BOTTOM_W + x], COLOR_CARD);
    }
    PcCommit(BUTTON_X, y0, BUTTON_W, BUTTON_H);
}

/* The MENU button: the name box upside down in the bottom bar, in the area names' letters */
static void PcDrawMenuButton(void)
{
    static const char* const text[7] = {
        "#....#.#####.##...#.#....#",
        "##..##.#.....###..#.#....#",
        "######.#.....#.#..#.#....#",
        "#.##.#.####..#.##.#.#....#",
        "#....#.#.....#..#.#.#....#",
        "#....#.#.....#..###.#....#",
        "#....#.#####.#...##.######",
    };
    int x, y, w = (int)strlen(text[0]);

    for (y = 0; y < BOX_H; y++)
        for (x = BOX_X; x < BOX_X + BOX_W; x++)
            if ((sVisor[y * BOTTOM_W + x] & 0xFF000000) == PAUSE_VISOR_BAR)
                sCanvas[(BOTTOM_H - 1 - y) * BOTTOM_W + x] = sVisor[y * BOTTOM_W + x];
    for (y = 0; y < 7; y++)
        for (x = 0; x < w; x++)
            if (text[y][x] == '#')
                sCanvas[(BOTTOM_H - NAME_Y - 8 + y) * BOTTOM_W + (BOTTOM_W - w) / 2 + x] = COLOR_MENU_TEXT;
}

/* Samus's icon, with or without her suit, in the texture beside the screen */
static void PcDrawSamus(int suitless)
{
    uint32_t icon[ICON_W * ICON_H];
    uint16_t* tex = PcGpuBottomUi();
    int f, i;

    for (f = 0; f < ICON_FRAMES; f++)
    {
        memset(icon, 0, sizeof(icon));
        PcPauseWideSamus(icon, ICON_W, suitless, f);
        for (i = 0; i < ICON_W * ICON_H; i++)
            tex[PcTexel(BOTTOM_UI_TEX_W, ICON_X + i % ICON_W, f * ICON_H + i / ICON_W)] = PcRgba5551(icon[i]);
    }
}

void PcBottomPrepare(void)
{
    if (!sVisorMade)
        PcPauseWideVisor(sVisor);
    sVisorMade = 1;
}

/* The parts that never change: the visor, the map's card and the MENU button */
static void PcDrawStatic(void)
{
    PcBottomPrepare();
    memcpy(sCanvas, sVisor, sizeof(sCanvas));
    PcCard(MAP_X, MAP_Y, MAP_W, MAP_H, COLOR_EDGE, COLOR_EDGE_IN, 0, 0);
    PcDrawMenuButton();
    PcCommit(0, 0, BOTTOM_W, BOTTOM_H);
}

/* Redraws what changed; whether anything did */
static int PcUpdateUi(int area)
{
    int energy = 0, maxEnergy = 0, changed = 0, i;
    int ammo[WEAPON_COUNT], maxAmmo[WEAPON_COUNT], superSelected, morph, armed, suitless;

    if (!sUiDrawn)
    {
        PcDrawStatic();
        sUiDrawn = 1;
        changed = 1;
        sShownEnergy[0] = sShownArea = sShownSuitless = -2;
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

    suitless = PcGameSuitless();
    if (suitless != sShownSuitless)
    {
        sShownSuitless = suitless;
        PcDrawSamus(suitless);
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
        for (x = 0; x < CELL * CELL; x++)
            cell[x] = 0xFF000000;
        PcGameMapDrawTile(cell, CELL, tiles != NULL && !PcGameMapEmpty(entry) ? entry : EMPTY_CELL);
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

/* The frame Samus's icon shows, as on the pause screen: it flashes and goes; -1: gone */
static int PcSamusFrame(unsigned frame)
{
    static const struct { uint8_t until; int8_t icon; } steps[] = {
        { 20, 0 }, { 28, 1 }, { 36, 2 }, { 40, 3 }, { 60, -1 }, { 62, 3 }, { 64, 2 }, { 66, 1 },
    };
    unsigned i, t = frame % 66;

    for (i = 0; t >= steps[i].until; i++)
        ;
    return steps[i].icon;
}

void PcBottomFrame(unsigned frame)
{
    struct PcBottomView view;
    int mode = PcGameBottomMode(), area, x, y, changed = 0, icon;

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
        icon = PcSamusFrame(frame);
        if (icon >= 0)
        {
            view.iconW = ICON_W;
            view.iconH = ICON_H;
            view.iconX = VIEW_X + (x * CELL + CELL / 2 - ICON_W / 2 - sViewX) * ZOOM;
            view.iconY = VIEW_Y + (y * CELL + CELL / 2 - ICON_H / 2 - sViewY) * ZOOM;
            view.iconTexX = ICON_X;
            view.iconTexY = icon * ICON_H;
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
    if (y >= MENU_TOUCH_Y && x >= MENU_TOUCH_X && x < MENU_TOUCH_X + MENU_TOUCH_W)
    {
        sStartFrames = START_FRAMES;
        return 0;
    }
    if (x < BUTTON_X - 2 || y < BUTTON_Y)
        return 0;
    if (!PcGameWeapons(ammo, maxAmmo, &superSelected, &morph, &armed))
        return 0;

    weapon = (y - BUTTON_Y) / BUTTON_STEP;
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

    if (sStartFrames > 0)
    {
        sStartFrames--;
        keys |= START_KEY;
    }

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
