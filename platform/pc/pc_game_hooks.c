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
#include "structs/save_file.h"
#include "macros.h"
#include "room.h"

extern s8 gLanguage;

/* Whether the game may be suspended: only during gameplay (and its pause screen and cutscenes) */
int PcGameCanSuspend(void)
{
    switch (gMainGameMode)
    {
        case GM_INGAME:
        case GM_MAP_SCREEN:
        case GM_CUTSCENE:
        case GM_TOURIAN_ESCAPE:
        case GM_CHOZODIA_ESCAPE:
            return TRUE;

        default:
            return FALSE;
    }
}

/* Number of languages the game has: the European version has five */
int PcGameLanguageCount(void)
{
#ifdef REGION_EU
    return LANGUAGE_COUNT - LANGUAGE_ENGLISH;
#else
    return 1;
#endif
}

/*
 * Sets the language chosen in the options (1 = English ... 5 = Spanish) over the one the game or a
 * save picked. The PC port has no language select screen.
 */
void PcGameApplyLanguage(int language)
{
#ifdef REGION_EU
    s32 i;

    if (language <= 0 || language > LANGUAGE_COUNT - LANGUAGE_ENGLISH)
        return;

    /*
     * The game sets gLanguage again from the save data (the files, the game completion info) and
     * loads graphics in the same frame, so the language is forced there too
     */
    gLanguage = LANGUAGE_ENGLISH + language - 1;
    gGameCompletion.language = gLanguage;
    for (i = 0; i < ARRAY_SIZE(gSaveFilesInfo); i++)
        gSaveFilesInfo[i].language = gLanguage;
#else
    (void)language;
#endif
}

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
