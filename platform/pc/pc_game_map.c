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
