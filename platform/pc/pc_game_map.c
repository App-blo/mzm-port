/*
 * The area map, as the 3DS bottom screen shows it (platform/3ds/bottom_3ds.c): the pause
 * screen's own map tiles and palettes, read from the game's state. Compiled with the game's
 * headers, unlike the rest of platform/pc.
 */
#include "types.h"
#include "gba.h"
#include "constants/game_state.h"
#include "constants/minimap.h"
#include "structs/game_state.h"
#include "structs/connection.h"
#include "structs/minimap.h"
#include "data/menus/pause_screen_data.h"
#include "data/menus/pause_screen_map_data.h"
#include "macros.h"
#include "input.h"
#include "audio_wrappers.h"
#include "constants/audio.h"
#include "constants/samus.h"
#include "structs/samus.h"
#include "data/hud_data.h"
#include "temp_globals.h"
#include "data/shortcut_pointers.h"
#include "structs/menus/pause_screen.h"

/* Test builds (MZM_BOTTOM_DEMO): the title screen's demos count as gameplay */
#ifdef MZM_BOTTOM_DEMO
#define PC_IN_GAMEPLAY() (gMainGameMode == GM_INGAME || gMainGameMode == GM_DEMO)
#else
#define PC_IN_GAMEPLAY() (gMainGameMode == GM_INGAME)
#endif

/* The map's tiles: sMinimapTilesGfx, then sPauseScreen_40f4c4 (the pause screen copies both) */
#define MAP_TILES_FIRST_PART (sizeof(sMinimapTilesGfx) / 32)
#define MAP_TILES_COUNT (MAP_TILES_FIRST_PART + sizeof(sPauseScreen_40f4c4) / 32)

/* What the bottom screen shows: 0 nothing, 1 gameplay, the game itself: 2 the pause screens (1:1),
   3 the cutscenes (enlarged) */
int PcGameBottomMode(void)
{
#ifdef MZM_BOTTOM_DEMO_SWAP
    /* Test builds: the demos take turns on each screen, 5 s each */
    static int sTestFrames;

    if (gMainGameMode == GM_DEMO)
        return ((sTestFrames++ / 300) & 1) ? 2 + ((sTestFrames / 600) & 1) : 1;
#endif
    if (PC_IN_GAMEPLAY())
        return 1;
    if (gMainGameMode == GM_MAP_SCREEN)
        return 2;
    if (gMainGameMode == GM_CUTSCENE)
        return 3;
    return 0;
}

int PcGameSuitless(void)
{
    return gEquipment.suitType == SUIT_SUITLESS;
}

/* Whether the pause screen shows a map (its area's or the world's): L there is the easy sleep */
int PcGamePauseOnMap(void)
{
    return gMainGameMode == GM_MAP_SCREEN && PAUSE_SCREEN_DATA.stateInfo.state == PAUSE_SCREEN_STATE_MAP_SCREEN &&
        !(PAUSE_SCREEN_DATA.typeFlags & (PAUSE_SCREEN_TYPE_CHOZO_STATUE_HINT | PAUSE_SCREEN_TYPE_DOWNLOADING_MAP));
}

/*
 * Whether the pause screen shows its map plainly (not the world map, the status screen, a
 * download or a hint), or is still black while it opens
 */
int PcGamePauseWide(void)
{
    u16 bldcnt;

    if (gMainGameMode != GM_MAP_SCREEN)
        return FALSE;
    if (PAUSE_SCREEN_DATA.stateInfo.state == PAUSE_SCREEN_STATE_MAP_SCREEN && !PAUSE_SCREEN_DATA.onWorldMap &&
        !(PAUSE_SCREEN_DATA.typeFlags & (PAUSE_SCREEN_TYPE_CHOZO_STATUE_HINT | PAUSE_SCREEN_TYPE_DOWNLOADING_MAP)))
        return TRUE;

    /* The first frame: the screen is faded to black while the pause screen loads */
    bldcnt = READ_16(REG_BLDCNT);
    return (bldcnt & BLDCNT_BRIGHTNESS_DECREASE_EFFECT) == BLDCNT_BRIGHTNESS_DECREASE_EFFECT && (bldcnt & 0x3F) == 0x3F &&
        READ_16(REG_BLDY) >= BLDY_MAX_VALUE;
}

/* First OAM slot of the pause screen's sprites placed on the map (set by PauseScreenProcessOam) */
u8 gPcPauseMapOamStart = 128;
/* The arrows of the pause screen's map (PAUSE_ARROW_*, read by PauseScreenUpdateMapArrows) */
u8 gPcPauseArrows;

/* The area whose map the pause screen shows, and the cell Samus is in (-1: in another area) */
int PcGamePauseArea(int* samusX, int* samusY)
{
    int here = PAUSE_SCREEN_DATA.currentArea == gCurrentArea;

    *samusX = here ? gMinimapX : -1;
    *samusY = here ? gMinimapY : -1;
    return PAUSE_SCREEN_DATA.currentArea;
}

/* Whether the frame is plain gameplay: no fade, no room loading */
int PcGameSteady(void)
{
    return PC_IN_GAMEPLAY() && gSubGameMode1 == SUB_GAME_MODE_PLAYING;
}

/* During gameplay: the current area and the map cell Samus is in */
int PcGameMapInfo(int* area, int* x, int* y)
{
    if (!PC_IN_GAMEPLAY())
        return FALSE;

    *area = gCurrentArea;
    *x = gMinimapX;
    *y = gMinimapY;
    return TRUE;
}

/* The current area's map, 32 x 32 entries as on the pause screen (explored and downloaded) */
const u16* PcGameMapTiles(void)
{
    return gDecompressedMinimapVisitedTiles;
}

/* Whether a map entry shows nothing but the background */
int PcGameMapEmpty(u16 entry)
{
    return (entry & 0x3FF) == MINIMAP_TILE_BACKGROUND;
}

static u32 PcGameMapColor(u32 index)
{
    u16 c;
    u32 r, g, b;

    if (index < ARRAY_SIZE(sMinimapTilesPal))
        c = sMinimapTilesPal[index];
    else
        c = sPauseScreen_3fcef0[index - ARRAY_SIZE(sMinimapTilesPal)];

    r = c & 0x1F;
    g = (c >> 5) & 0x1F;
    b = (c >> 10) & 0x1F;
    r = (r << 3) | (r >> 2);
    g = (g << 3) | (g >> 2);
    b = (b << 3) | (b >> 2);
    return 0xFF000000 | (b << 16) | (g << 8) | r;
}

/* Draws map entry `entry` as an 8x8 tile at dst (ABGR8888, `pitch` pixels a row); color 0 is left alone */
void PcGameMapDrawTile(u32* dst, int pitch, u16 entry)
{
    u32 tile = entry & 0x3FF;
    u32 palette = entry >> 12;
    u32 flip = (entry >> 10) & 3;
    const u8* gfx;
    int x, y;

    if (tile >= MAP_TILES_COUNT)
        return;
    if (tile < MAP_TILES_FIRST_PART)
        gfx = &sMinimapTilesGfx[tile * 32];
    else
        gfx = (const u8*)sPauseScreen_40f4c4 + (tile - MAP_TILES_FIRST_PART) * 32;

    for (y = 0; y < 8; y++)
    {
        int sy = (flip & 2) ? 7 - y : y;

        for (x = 0; x < 8; x++)
        {
            int sx = (flip & 1) ? 7 - x : x;
            u32 b = gfx[sy * 4 + sx / 2];
            u32 index = (sx & 1) ? b >> 4 : b & 0xF;

            if (index != 0)
                dst[y * pitch + x] = PcGameMapColor(palette * 16 + index);
        }
    }
}

/* ---------------------------------------------------------------- Weapons */

/* Samus's energy now and at most (FALSE outside gameplay) */
int PcGameEnergy(int* energy, int* maxEnergy)
{
    if (!PC_IN_GAMEPLAY())
        return FALSE;
    *energy = gEquipment.currentEnergy;
    *maxEnergy = gEquipment.maxEnergy;
    return TRUE;
}

/* Samus's ammo and weapon state, for the bottom screen's weapon buttons (FALSE outside gameplay) */
int PcGameWeapons(int* ammo, int* maxAmmo, int* superSelected, int* morph, int* armed)
{
    if (!PC_IN_GAMEPLAY())
        return FALSE;

    ammo[0] = gEquipment.currentMissiles;
    ammo[1] = gEquipment.currentSuperMissiles;
    ammo[2] = gEquipment.currentPowerBombs;
    maxAmmo[0] = gEquipment.maxMissiles;
    maxAmmo[1] = gEquipment.maxSuperMissiles;
    maxAmmo[2] = gEquipment.maxPowerBombs;
    *superSelected = gSamusWeaponInfo.missilesSelected;
    *armed = gSamusWeaponInfo.weaponHighlighted;

    switch (gSamusData.pose)
    {
        case SPOSE_MORPH_BALL:
        case SPOSE_ROLLING:
        case SPOSE_MORPH_BALL_MIDAIR:
        case SPOSE_MORPH_BALL_ON_ZIPLINE:
        case SPOSE_GETTING_HURT_IN_MORPH_BALL:
        case SPOSE_GETTING_KNOCKED_BACK_IN_MORPH_BALL:
            *morph = TRUE;
            break;

        default:
            *morph = FALSE;
            break;
    }
    return TRUE;
}

/* Picks missiles or super missiles, as SELECT would */
void PcGameSelectSuperMissiles(int super)
{
    if (gMainGameMode != GM_INGAME || gSamusWeaponInfo.missilesSelected == (super != 0))
        return;
    gSamusWeaponInfo.missilesSelected = super != 0;
    SoundPlay(SOUND_MISSILE_TOGGLE);
}

/* The button that arms weapons */
u16 PcGameArmKey(void)
{
    return gButtonAssignments.armWeapon;
}

/* Draws the part (x0, y0, w, h) of 8x8 4bpp tile `tile` in the HUD's colors, `scale` times bigger;
   color 0 is left as it was */
static void PcDrawHudTile(u32* dst, int pitch, const u8* tile, int x0, int y0, int w, int h, int scale)
{
    int x, y, i, j;

    for (y = 0; y < h; y++)
    {
        for (x = 0; x < w; x++)
        {
            int sx = x0 + x, sy = y0 + y;
            u8 b = tile[sy * 4 + sx / 2];
            int index = (sx & 1) ? (b >> 4) : (b & 0xF);
            u16 c;
            u32 abgr;

            if (index == 0)
                continue;
            c = sCommonSpritesPal[2 * 16 + index];
            abgr = 0xFF000000u | ((u32)((c >> 10) & 0x1F) << 19) | ((u32)((c >> 5) & 0x1F) << 11) |
                ((u32)(c & 0x1F) << 3);
            for (j = 0; j < scale; j++)
                for (i = 0; i < scale; i++)
                    dst[(y * scale + j) * pitch + x * scale + i] = abgr;
        }
    }
}

/* Draws energy digit `digit` (7x7, the HUD's yellow with a black edge) `scale` times bigger */
void PcGameDrawEnergyDigit(u32* dst, int pitch, int digit, int scale)
{
    PcDrawHudTile(dst, pitch, &sEnergyDigitsOnesGfx[digit * 32], 0, 1, 7, 7, scale);
}

/* Draws an energy tank (6x6, the HUD's), full or empty, `scale` times bigger */
void PcGameDrawEnergyTank(u32* dst, int pitch, int full, int scale)
{
    /* The second tank of the two-tank bar: empty in its first picture, full in its third */
    PcDrawHudTile(dst, pitch, &sEnergyTanksGfx_Two[(full ? 2 : 0) * 160 + 32], 0, 1, 6, 6, scale);
}

/* Draws HUD icon `weapon` (0 missile, 1 super missile, 2 power bomb; 16x8) `scale` times bigger
   at dst (ABGR8888, `pitch` pixels a row); `active`: its armed look, else its normal one;
   `upright`: turned a quarter left (8x16, the missiles pointing up) */
void PcGameDrawWeaponIcon(u32* dst, int pitch, int weapon, int active, int scale, int upright)
{
    static const u8* const icons[3][2] = {
        { sMissileHudGfx_Inactive, sMissileHudGfx_Active },
        { sSuperMissileHudGfx_Inactive, sSuperMissileHudGfx_Active },
        { sPowerBombHudGfx_Inactive, sPowerBombHudGfx_Active },
    };
    const u8* gfx = icons[weapon][active != 0];
    int x, y, i, j;

    for (y = 0; y < 8; y++)
    {
        for (x = 0; x < 16; x++)
        {
            u32 b = gfx[(x / 8) * 32 + y * 4 + (x % 8) / 2];
            u32 index = (x & 1) ? b >> 4 : b & 0xF;
            u16 c;
            u32 abgr;

            if (index == 0)
                continue;
            /* The HUD draws them with OBJ palette 4, where sCommonSpritesPal starts at 2 */
            c = sCommonSpritesPal[2 * 16 + index];
            abgr = 0xFF000000 | ((u32)((c >> 10) & 0x1F) << 19) | ((u32)((c >> 5) & 0x1F) << 11) | ((u32)(c & 0x1F) << 3);
            for (j = 0; j < scale; j++)
            {
                for (i = 0; i < scale; i++)
                {
                    if (upright)
                        dst[((15 - x) * scale + j) * pitch + y * scale + i] = abgr;
                    else
                        dst[(y * scale + j) * pitch + x * scale + i] = abgr;
                }
            }
        }
    }
}
