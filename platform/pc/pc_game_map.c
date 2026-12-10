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

/* The map's tiles: sMinimapTilesGfx, then sPauseScreen_40f4c4 (the pause screen copies both) */
#define MAP_TILES_FIRST_PART (sizeof(sMinimapTilesGfx) / 32)
#define MAP_TILES_COUNT (MAP_TILES_FIRST_PART + sizeof(sPauseScreen_40f4c4) / 32)

/* During gameplay (and the title screen demos): the current area and the map cell Samus is in */
int PcGameMapInfo(int* area, int* x, int* y)
{
    if (gMainGameMode != GM_INGAME && gMainGameMode != GM_DEMO)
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

/* Samus's ammo and weapon state, for the bottom screen's weapon buttons (FALSE outside gameplay and the demos) */
int PcGameWeapons(int* ammo, int* maxAmmo, int* superSelected, int* morph, int* armed)
{
    if (gMainGameMode != GM_INGAME && gMainGameMode != GM_DEMO)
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

/* Draws HUD icon `weapon` (0 missile, 1 super missile, 2 power bomb; 16x8) `scale` times bigger
   at dst (ABGR8888, `pitch` pixels a row); `active`: its armed look, else its normal one */
void PcGameDrawWeaponIcon(u32* dst, int pitch, int weapon, int active, int scale)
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
                for (i = 0; i < scale; i++)
                    dst[(y * scale + j) * pitch + x * scale + i] = abgr;
        }
    }
}
