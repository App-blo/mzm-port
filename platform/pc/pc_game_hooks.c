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

void PcRandoUpdate(void);
boolu8 PcRandoIsActive(void);
u32 PcRandoSeed(void);

/* Randomizer: the seed of the current game, when it is random */
int PcGameRandoSeed(u32* seed)
{
    if (!PcRandoIsActive())
        return FALSE;

    *seed = PcRandoSeed();
    return TRUE;
}

/* Every frame: the randomizer's animated blocks, during gameplay */
void PcGameTestPosition(void);

void PcGameTestCredits(void);

void PcGameFrame(void)
{
    PcGameTestCredits();
    if (gMainGameMode == GM_INGAME)
    {
        PcRandoUpdate();
        PcGameTestPosition();
    }
}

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

#ifdef PC_NO_SDL
#include <stdio.h>
#include <stdlib.h>
#include "structs/samus.h"
#include "structs/connection.h"

/*
 * Testing (headless only): a new game starts somewhere else.
 *   MZM_START_ROOM=area,room,door   start at that door of that room
 *   MZM_START_ITEMS=beams,misc      with those beam/bomb and suit/misc flags (hex)
 */
void PcGameTestStart(void)
{
    const char* room = getenv("MZM_START_ROOM");
    const char* items = getenv("MZM_START_ITEMS");
    unsigned area, roomId, door, beams, misc;

    if (room && sscanf(room, "%u,%u,%u", &area, &roomId, &door) == 3)
    {
        gCurrentArea = area;
        gAreaBeforeTransition = area;
        gCurrentRoom = roomId;
        gLastDoorUsed = door;
        gShipLandingFlag = FALSE;
    }

    if (items && sscanf(items, "%x,%x", &beams, &misc) == 2)
    {
        gEquipment.beamBombs = gEquipment.beamBombsActivation = beams;
        gEquipment.suitMisc = gEquipment.suitMiscActivation = misc;
    }
}

/* Testing: MZM_START_XY=x,y (blocks) moves Samus there on the first frame of gameplay */
void PcGameTestPosition(void)
{
    static int sDone;
    const char* xy = getenv("MZM_START_XY");
    unsigned x, y;

    if (sDone || gSubGameMode1 != SUB_GAME_MODE_PLAYING || !xy || sscanf(xy, "%u,%u", &x, &y) != 2)
        return;
    sDone = 1;
    /* The items again: a random game sets the equipment after PcGameTestStart */
    {
        const char* items = getenv("MZM_START_ITEMS");
        unsigned beams, misc;

        if (items && sscanf(items, "%x,%x", &beams, &misc) == 2)
        {
            gEquipment.beamBombs = gEquipment.beamBombsActivation = beams;
            gEquipment.suitMisc = gEquipment.suitMiscActivation = misc;
        }
    }
    gSamusData.xPosition = x * BLOCK_SIZE + HALF_BLOCK_SIZE;
    gSamusData.yPosition = y * BLOCK_SIZE + BLOCK_SIZE - 1;
}

/* Testing: MZM_TEST_CREDITS=1 goes from the title screen to the credits */
void PcGameTestCredits(void)
{
    static int sDone;

    if (sDone || gMainGameMode != GM_TITLE || !getenv("MZM_TEST_CREDITS"))
        return;
    sDone = 1;
    gMainGameMode = GM_CREDITS;
    gSubGameMode1 = 0;
}
#else
void PcGameTestCredits(void)
{
}

void PcGameTestStart(void)
{
}

void PcGameTestPosition(void)
{
}
#endif // PC_NO_SDL
