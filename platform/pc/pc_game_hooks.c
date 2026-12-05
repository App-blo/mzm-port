/*
 * Small queries about the game's state for the platform layer. Compiled with the game's
 * headers, unlike the rest of platform/pc.
 */
#include "types.h"
#include "gba.h"
#include "constants/game_state.h"
#include "constants/room.h"
#include "structs/game_state.h"
#include "structs/room.h"
#include "room.h"

/* Whether the widescreen margins make sense this frame: gameplay, without a full screen picture */
int PcGameWantsWideView(void)
{
    if (gMainGameMode != GM_INGAME && gMainGameMode != GM_DEMO)
        return FALSE;

    /*
     * Close-up rooms (Samus' face during the landing) show a 240 pixel picture in BG0. While
     * it is displayed, keep the regular screen instead of repeating the picture in the margins.
     */
    if (gCurrentRoomEntry.bg0Prop == BG_PROP_CLOSE_UP && (READ_16(REG_DISPCNT) & DCNT_BG0))
    {
        u16 bldcnt = READ_16(REG_BLDCNT);

        /* After the fade the picture stays enabled, but alpha blended with a weight of 0 */
        if (!((bldcnt & BLDCNT_ALPHA_BLENDING_EFFECT) && (bldcnt & BLDCNT_BG0_FIRST_TARGET_PIXEL) &&
            (READ_16(REG_BLDALPHA) & 0x1F) == 0))
            return FALSE;
    }

    return TRUE;
}

/* Reloads the visible tilemaps, after the widescreen margin changed during gameplay */
void PcGameRefreshTilemaps(void)
{
    if (gMainGameMode != GM_INGAME || gSubGameMode1 != SUB_GAME_MODE_PLAYING)
        return;

    RoomSetInitialTilemap(0);
    RoomSetInitialTilemap(1);
    RoomSetInitialTilemap(2);
}
