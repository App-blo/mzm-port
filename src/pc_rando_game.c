/*
 * Randomizer, game side: keeps the placement of a random game, gives the item placed at each
 * location and shows the abilities placed in tank blocks. The placement itself comes from
 * platform/pc/pc_rando.c.
 */
#ifdef PLATFORM_PC

#include "pc_rando_game.h"
#include "../platform/pc/pc_rando.h"

#include "gba.h"
#include "macros.h"
#include "event.h"
#include "bg_clip.h"
#include "minimap.h"

#include "data/block_data.h"
#include "data/rooms_data.h"

#include "constants/block.h"
#include "constants/clipdata.h"
#include "constants/event.h"
#include "constants/game_state.h"
#include "constants/samus.h"
#include "constants/text.h"

#include "structs/bg_clip.h"
#include "structs/clipdata.h"
#include "structs/connection.h"
#include "structs/game_state.h"
#include "structs/room.h"
#include "structs/samus.h"

// Platform layer (platform/pc/pc_config.c): the settings of new random games
u32 PcRandoChooseSeed(void);
s32 PcRandoChoosePool(void);
s32 PcRandoChooseHints(void);

// src/pc_rando_gfx.c
extern const u8 sPcRandoAbilityBlockGfx[PC_RANDO_ITEM_COUNT - PC_RANDO_ITEM_LONG][3][128];

#define PC_RANDO_SAVE_MAGIC 'R'
#define PC_RANDO_SAVE_VERSION 1

struct PcRandoGame {
    boolu8 active;
    u8 pool;
    boolu8 hints; // The hint statues stand and give the original game's hints
    u32 seed;
    u8 placement[PC_RANDO_LOCATION_COUNT];
    // Locations of item sprites already taken (tank blocks are tracked by the game)
    u8 collected[(PC_RANDO_LOCATION_COUNT + 7) / 8];
};

struct PcRandoGame gPcRandoGame;
static boolu8 sPcRandoRequested;

// ---- Abilities shown in tank blocks ----

// BG1 block values (common tilemap) used to draw them, one per ability in the room
#define PC_RANDO_SLOT_COUNT 4
#define PC_RANDO_SLOT_BLOCK(slot) (CLIPDATA_TILEMAP_FLAG | (0xF0 + (slot)))
#define PC_RANDO_NO_SLOT 0xFF

struct PcRandoBlock {
    u16 xPosition;
    u16 yPosition;
    u8 location;
    s8 slot; // Hidden block with an ability: slot drawing it once revealed, else -1
};

static struct PcRandoBlock sPcRandoBlocks[8];
static u8 sPcRandoBlockCount;
// Ability drawn by each slot (index from PC_RANDO_ITEM_LONG), or PC_RANDO_NO_SLOT
static u8 sPcRandoSlotAbility[PC_RANDO_SLOT_COUNT];
// VRAM address of the 4 tiles of each slot, 0 = no room for it
static u32 sPcRandoSlotVram[PC_RANDO_SLOT_COUNT];
static u8 sPcRandoAnimFrame;
static u8 sPcRandoAnimTimer;

boolu8 PcRandoIsActive(void)
{
    return gPcRandoGame.active;
}

u32 PcRandoSeed(void)
{
    return gPcRandoGame.seed;
}

boolu8 PcRandoHintStatuesSeated(void)
{
    return gPcRandoGame.active && !gPcRandoGame.hints;
}

boolu8 PcRandoUnknownItemsUsable(void)
{
    // The logic counts on them as soon as they are collected
    return gPcRandoGame.active;
}

void PcRandoRequestNewGame(boolu8 random)
{
    sPcRandoRequested = random;
}

void PcRandoOnNewFile(void)
{
    s32 i;

    for (i = 0; i < (s32)sizeof(gPcRandoGame); i++)
        ((u8*)&gPcRandoGame)[i] = 0;

    if (!sPcRandoRequested)
        return;

    sPcRandoRequested = FALSE;
    gPcRandoGame.active = TRUE;
    gPcRandoGame.pool = PcRandoChoosePool();
    gPcRandoGame.hints = PcRandoChooseHints() != 0;
    gPcRandoGame.seed = PcRandoChooseSeed();
    PcRandoSetHintStatues(gPcRandoGame.hints);
    PcRandoGenerate(gPcRandoGame.seed, gPcRandoGame.pool, gPcRandoGame.placement);
    PcRandoTestOverride(gPcRandoGame.placement);
    PcRandoPrintSpoiler(gPcRandoGame.seed, gPcRandoGame.pool, gPcRandoGame.placement);
}

/*
 * Layout in the free space of the save file:
 * 'R', version, pool (bit 7: hint statues standing), seed (4 bytes, little endian), placement, collected
 */
void PcRandoWriteSave(u8* pData)
{
    s32 i;

    if (!gPcRandoGame.active)
    {
        pData[0] = 0;
        return;
    }

    *pData++ = PC_RANDO_SAVE_MAGIC;
    *pData++ = PC_RANDO_SAVE_VERSION;
    *pData++ = gPcRandoGame.pool | (gPcRandoGame.hints ? 0x80 : 0);
    for (i = 0; i < 4; i++)
        *pData++ = gPcRandoGame.seed >> (i * 8);
    for (i = 0; i < PC_RANDO_LOCATION_COUNT; i++)
        *pData++ = gPcRandoGame.placement[i];
    for (i = 0; i < (s32)sizeof(gPcRandoGame.collected); i++)
        *pData++ = gPcRandoGame.collected[i];
}

void PcRandoReadSave(const u8* pData)
{
    s32 i;

    for (i = 0; i < (s32)sizeof(gPcRandoGame); i++)
        ((u8*)&gPcRandoGame)[i] = 0;

    if (pData[0] != PC_RANDO_SAVE_MAGIC || pData[1] != PC_RANDO_SAVE_VERSION)
        return;

    pData += 2;
    gPcRandoGame.active = TRUE;
    gPcRandoGame.hints = (*pData & 0x80) != 0;
    gPcRandoGame.pool = *pData++ & 0x7F;
    for (i = 0; i < 4; i++)
        gPcRandoGame.seed |= (u32)*pData++ << (i * 8);
    for (i = 0; i < PC_RANDO_LOCATION_COUNT; i++)
        gPcRandoGame.placement[i] = *pData++;
    for (i = 0; i < (s32)sizeof(gPcRandoGame.collected); i++)
        gPcRandoGame.collected[i] = *pData++;
}

// ---- Giving items ----

static const u8 sPcRandoAbilityMessages[PC_RANDO_ITEM_COUNT] = {
    [PC_RANDO_ITEM_LONG] = MESSAGE_LONG_BEAM,
    [PC_RANDO_ITEM_CHARGE] = MESSAGE_CHARGE_BEAM,
    [PC_RANDO_ITEM_ICE] = MESSAGE_ICE_BEAM,
    [PC_RANDO_ITEM_WAVE] = MESSAGE_WAVE_BEAM,
    [PC_RANDO_ITEM_PLASMA] = MESSAGE_UKNOWN_ITEM_PLASMA,
    [PC_RANDO_ITEM_BOMB] = MESSAGE_BOMB,
    [PC_RANDO_ITEM_VARIA] = MESSAGE_VARIA_SUIT,
    [PC_RANDO_ITEM_GRAVITY] = MESSAGE_UNKNOWN_ITEM_GRAVITY,
    [PC_RANDO_ITEM_MORPH] = MESSAGE_MORPH_BALL,
    [PC_RANDO_ITEM_SPEED] = MESSAGE_SPEED_BOOSTER,
    [PC_RANDO_ITEM_HI] = MESSAGE_HIGH_JUMP,
    [PC_RANDO_ITEM_SCREW] = MESSAGE_SCREW_ATTACK,
    [PC_RANDO_ITEM_SPACE] = MESSAGE_UNKNOWN_ITEM_SPACE_JUMP,
    [PC_RANDO_ITEM_GRIP] = MESSAGE_POWER_GRIP,
};

/**
 * @brief Gives an item, as collecting it would
 *
 * @param item Item (PcRandoItem)
 * @return s32 Message to show
 */
static s32 PcRandoGiveItem(u8 item)
{
    const struct TankList* pIncrease = &sTankIncreaseAmount[gDifficulty];
    boolu8 first;

    switch (item)
    {
        case PC_RANDO_ITEM_ENERGY:
            gEquipment.maxEnergy += pIncrease->energy;
            gEquipment.currentEnergy = gEquipment.maxEnergy;
            return MESSAGE_ENERGY_TANK_ACQUIRED;

        case PC_RANDO_ITEM_MISSILE:
            first = gEquipment.maxMissiles == 0;
            gEquipment.maxMissiles += pIncrease->missile;
            gEquipment.currentMissiles += pIncrease->missile;
            return first ? MESSAGE_FIRST_MISSILE_TANK : MESSAGE_MISSILE_TANK_ACQUIRED;

        case PC_RANDO_ITEM_SUPER:
            first = gEquipment.maxSuperMissiles == 0;
            gEquipment.maxSuperMissiles += pIncrease->superMissile;
            gEquipment.currentSuperMissiles += pIncrease->superMissile;
            return first ? MESSAGE_FIRST_SUPER_MISSILE_TANK : MESSAGE_SUPER_MISSILE_TANK_ACQUIRED;

        case PC_RANDO_ITEM_POWER:
            first = gEquipment.maxPowerBombs == 0;
            gEquipment.maxPowerBombs += pIncrease->powerBomb;
            gEquipment.currentPowerBombs += pIncrease->powerBomb;
            return first ? MESSAGE_FIRST_POWER_BOMB_TANK : MESSAGE_POWER_BOMB_TANK_ACQUIRED;

        case PC_RANDO_ITEM_LONG:
            gEquipment.beamBombs |= BBF_LONG_BEAM;
            break;

        case PC_RANDO_ITEM_CHARGE:
            gEquipment.beamBombs |= BBF_CHARGE_BEAM;
            SET_EVENT(EVENT_CHARGE_BEAM_OBTAINED);
            break;

        case PC_RANDO_ITEM_ICE:
            gEquipment.beamBombs |= BBF_ICE_BEAM;
            break;

        case PC_RANDO_ITEM_WAVE:
            gEquipment.beamBombs |= BBF_WAVE_BEAM;
            break;

        case PC_RANDO_ITEM_PLASMA:
            gEquipment.beamBombs |= BBF_PLASMA_BEAM;
            SET_EVENT(EVENT_PLASMA_BEAM_OBTAINED);
            break;

        case PC_RANDO_ITEM_BOMB:
            gEquipment.beamBombs |= BBF_BOMBS;
            break;

        case PC_RANDO_ITEM_VARIA:
            gEquipment.suitMisc |= SMF_VARIA_SUIT;
            SET_EVENT(EVENT_VARIA_SUIT_OBTAINED);
            break;

        case PC_RANDO_ITEM_GRAVITY:
            gEquipment.suitMisc |= SMF_GRAVITY_SUIT;
            SET_EVENT(EVENT_GRAVITY_SUIT_OBTAINED);
            break;

        case PC_RANDO_ITEM_MORPH:
            gEquipment.suitMisc |= SMF_MORPH_BALL;
            break;

        case PC_RANDO_ITEM_SPEED:
            gEquipment.suitMisc |= SMF_SPEEDBOOSTER;
            break;

        case PC_RANDO_ITEM_HI:
            gEquipment.suitMisc |= SMF_HIGH_JUMP;
            SET_EVENT(EVENT_HIGH_JUMP_OBTAINED);
            break;

        case PC_RANDO_ITEM_SCREW:
            gEquipment.suitMisc |= SMF_SCREW_ATTACK;
            SET_EVENT(EVENT_SCREW_ATTACK_OBTAINED);
            break;

        case PC_RANDO_ITEM_SPACE:
            gEquipment.suitMisc |= SMF_SPACE_JUMP;
            SET_EVENT(EVENT_SPACE_JUMP_OBTAINED);
            break;

        case PC_RANDO_ITEM_GRIP:
            gEquipment.suitMisc |= SMF_POWER_GRIP;
            SET_EVENT(EVENT_POWER_GRIP_OBTAINED);
            break;

        default:
            return MESSAGE_NONE;
    }

    return sPcRandoAbilityMessages[item];
}

// ---- Item sprites ----

// The location of the room's item sprite: the room's location of an ability in the original game
static s32 PcRandoSpriteLocationHere(void)
{
    s32 i;

    for (i = 0; i < PC_RANDO_LOCATION_COUNT; i++)
    {
        const struct PcRandoLocation* pLocation = &gPcRandoLocations[i];

        if (pLocation->area == gCurrentArea && pLocation->room == gCurrentRoom &&
            !PC_RANDO_ITEM_IS_TANK(pLocation->item))
            return i;
    }

    return -1;
}

s32 PcRandoTakenHere(void)
{
    s32 location;

    if (!gPcRandoGame.active)
        return -1;

    location = PcRandoSpriteLocationHere();
    if (location < 0)
        return -1;

    return (gPcRandoGame.collected[location / 8] >> (location % 8)) & 1;
}

s32 PcRandoCollectHere(void)
{
    s32 location;
    s32 message;
    u8 item;

    if (!gPcRandoGame.active)
        return -1;

    location = PcRandoSpriteLocationHere();
    if (location < 0)
        return -1;

    gPcRandoGame.collected[location / 8] |= 1 << (location % 8);
    item = gPcRandoGame.placement[location];
    message = PcRandoGiveItem(item);

    // An ability's message registers it on the minimap when it ends, a tank's doesn't
    if (PC_RANDO_ITEM_IS_TANK(item))
    {
        BgClipSetItemAsCollected(SUB_PIXEL_TO_BLOCK(gSamusData.xPosition), SUB_PIXEL_TO_BLOCK(gSamusData.yPosition),
            ITEM_TYPE_ABILITY);
        MinimapUpdateForCollectedItem(SUB_PIXEL_TO_BLOCK(gSamusData.xPosition), SUB_PIXEL_TO_BLOCK(gSamusData.yPosition));
    }

    return message;
}

// Copies a BG tile (BG1 tiles start at 0x4000) for a tilemap entry, flipped as the entry says
static void PcRandoCopyBgTile(u16 entry, u32* pDst)
{
    const u32* pSrc = (const u32*)(VRAM_BASE + 0x4000 + (entry & 0x3FF) * 32);
    s32 row;

    for (row = 0; row < 8; row++)
    {
        u32 pixels = pSrc[(entry & 0x800) ? 7 - row : row];

        if (entry & 0x400)
        {
            u32 flipped = 0;
            s32 i;

            for (i = 0; i < 8; i++)
                flipped |= ((pixels >> (i * 4)) & 0xF) << ((7 - i) * 4);
            pixels = flipped;
        }
        pDst[row] = pixels;
    }
}

s32 PcRandoDrawStatueItem(u8 gfxSlot, u8 paletteRow, u8 frameCount)
{
    // 3 frames of a 16x16 icon: top left, top right, bottom left, bottom right tiles
    static u32 sTiles[3][4][8];
    const u16* pBgPalette;
    u16* pObjPalette;
    u32* pVram;
    s32 location;
    s32 frame;
    s32 i;
    s32 j;
    u16 palette;
    u32 tile;
    u8 item;

    if (!gPcRandoGame.active)
        return -1;

    location = PcRandoSpriteLocationHere();
    if (location < 0)
        return -1;

    item = gPcRandoGame.placement[location];
    if (item == gPcRandoLocations[location].item)
        return -1;

    if (PC_RANDO_ITEM_IS_TANK(item))
    {
        // The tank block of the room's tileset
        const u16* pEntry = &gCommonTilemap[(CLIPDATA_TILEMAP_ENERGY_TANK + item) * 4];

        palette = pEntry[0] >> 12;
        for (frame = 0; frame < 3; frame++)
        {
            for (i = 0; i < 4; i++)
                PcRandoCopyBgTile(pEntry[i], sTiles[frame][i]);
        }
    }
    else
    {
        // The ability's block, which uses the palette of the tanks
        palette = gCommonTilemap[CLIPDATA_TILEMAP_ENERGY_TANK * 4] >> 12;
        for (frame = 0; frame < 3; frame++)
        {
            const u32* pSrc = (const u32*)sPcRandoAbilityBlockGfx[item - PC_RANDO_ITEM_LONG][frame];

            for (i = 0; i < 4; i++)
            {
                for (j = 0; j < 8; j++)
                    sTiles[frame][i][j] = pSrc[i * 8 + j];
            }
        }
    }

    // The icon's frames are 16x16 at tiles 0x284, 0x286 and 0x288 of the sprite's graphics
    // (2 rows of 32 tiles per graphics slot)
    tile = 0x284 + gfxSlot * 64;
    pVram = (u32*)(VRAM_BASE + 0x10000 + tile * 32);
    for (j = 0; j < 8; j++)
    {
        if (pVram[j] != sTiles[0][0][j])
            break;
    }
    if (j == 8)
        return 0;

    for (frame = 0; frame < frameCount; frame++)
    {
        static const u8 sOffsets[4] = { 0, 1, 32, 33 };

        for (i = 0; i < 4; i++)
        {
            pVram = (u32*)(VRAM_BASE + 0x10000 + (tile + frame * 2 + sOffsets[i]) * 32);
            for (j = 0; j < 8; j++)
                pVram[j] = sTiles[frame][i][j];
        }
    }

    pBgPalette = (const u16*)PALRAM_BASE + palette * 16;
    pObjPalette = (u16*)PALRAM_OBJ + ((8 + gfxSlot + paletteRow) & 15) * 16;
    for (i = 0; i < 16; i++)
        pObjPalette[i] = pBgPalette[i];

    return 0;
}

// ---- Tank blocks ----

/**
 * @brief Finds the free tiles of BG1 for the slots: after the tileset's graphics, before the
 * background's (BG1 tiles start at 0x4000, and only 1024 of them can be used)
 *
 */
static void PcRandoPlaceSlots(void)
{
    const struct TilesetEntry* pEntry = &sTilesetEntries[gCurrentRoomEntry.tileset];
    u32 tilesetEnd;
    u32 backgroundStart;
    u32 top;
    s32 i;

    tilesetEnd = 0x5800 + (pEntry->pTileGraphics[0] >> 8);
    backgroundStart = 0xFDE0 - (((u8*)pEntry->pBackgroundGraphics)[2] << 8 | ((u8*)pEntry->pBackgroundGraphics)[1]);
    top = backgroundStart < 0x4000 + 1024 * 32 ? backgroundStart : 0x4000 + 1024 * 32;
    top &= ~31;

    for (i = 0; i < PC_RANDO_SLOT_COUNT; i++)
    {
        u32 address = top - (i + 1) * 128;

        sPcRandoSlotVram[i] = address >= tilesetEnd ? address : 0;
    }
}

// Writes the tiles of a slot's current frame and its entry in the common tilemap
static void PcRandoDrawSlot(s32 slot)
{
    u16 palette;
    u16 tile;
    u16* pEntry;
    s32 i;

    if (sPcRandoSlotAbility[slot] == PC_RANDO_NO_SLOT || sPcRandoSlotVram[slot] == 0)
        return;

    DmaTransfer(3, sPcRandoAbilityBlockGfx[sPcRandoSlotAbility[slot]][sPcRandoAnimFrame],
        VRAM_BASE + sPcRandoSlotVram[slot], 128, 16);

    // Same palette as the tanks
    palette = gCommonTilemap[CLIPDATA_TILEMAP_ENERGY_TANK * 4] & 0xF000;
    tile = (sPcRandoSlotVram[slot] - 0x4000) / 32;
    pEntry = &gCommonTilemap[(PC_RANDO_SLOT_BLOCK(slot) & ~CLIPDATA_TILEMAP_FLAG) * 4];
    for (i = 0; i < 4; i++)
        pEntry[i] = palette | (tile + i);
}

void PcRandoRefreshGfx(void)
{
    s32 i;

    if (!gPcRandoGame.active)
        return;

    PcRandoPlaceSlots();
    for (i = 0; i < PC_RANDO_SLOT_COUNT; i++)
        PcRandoDrawSlot(i);
}

void PcRandoUpdate(void)
{
    s32 i;

    if (!gPcRandoGame.active || sPcRandoSlotAbility[0] == PC_RANDO_NO_SLOT)
        return;

    sPcRandoAnimTimer++;
    if (sPcRandoAnimTimer < 8)
        return;

    sPcRandoAnimTimer = 0;
    sPcRandoAnimFrame = (sPcRandoAnimFrame + 1) % 3;
    for (i = 0; i < PC_RANDO_SLOT_COUNT; i++)
    {
        if (sPcRandoSlotAbility[i] != PC_RANDO_NO_SLOT && sPcRandoSlotVram[i] != 0)
        {
            DmaTransfer(3, sPcRandoAbilityBlockGfx[sPcRandoSlotAbility[i]][sPcRandoAnimFrame],
                VRAM_BASE + sPcRandoSlotVram[i], 128, 16);
        }
    }
}

// The slot drawing an ability, a new one if needed
static s32 PcRandoSlotFor(u8 ability)
{
    s32 i;

    for (i = 0; i < PC_RANDO_SLOT_COUNT; i++)
    {
        if (sPcRandoSlotAbility[i] == ability)
            return i;
        if (sPcRandoSlotAbility[i] == PC_RANDO_NO_SLOT)
        {
            sPcRandoSlotAbility[i] = ability;
            PcRandoDrawSlot(i);
            return sPcRandoSlotVram[i] != 0 ? i : -1;
        }
    }

    return -1;
}

void PcRandoRoomLoad(void)
{
    u32 x, y;
    s32 i;

    sPcRandoBlockCount = 0;
    for (i = 0; i < PC_RANDO_SLOT_COUNT; i++)
        sPcRandoSlotAbility[i] = PC_RANDO_NO_SLOT;

    if (!gPcRandoGame.active || gCurrentArea >= MAX_AMOUNT_OF_AREAS)
        return;

    PcRandoPlaceSlots();

    for (y = 0; y < gBgPointersAndDimensions.clipdataHeight; y++)
    {
        for (x = 0; x < gBgPointersAndDimensions.clipdataWidth; x++)
        {
            u32 position = y * gBgPointersAndDimensions.clipdataWidth + x;
            u32 behavior = gTilemapAndClipPointers.pClipBehaviors[gBgPointersAndDimensions.pClipDecomp[position]];
            u32 mapX, mapY;
            u32 kind;
            u8 item;
            s32 location;

            if (behavior < CLIP_BEHAVIOR_HIDDEN_ENERGY_TANK || behavior > CLIP_BEHAVIOR_UNDERWATER_POWER_BOMB_TANK)
                continue;

            // The location: the room's tank location on the same minimap tile
            mapX = (x - SCREEN_X_PADDING) / 15 + gCurrentRoomEntry.mapX;
            mapY = (y - SCREEN_Y_PADDING) / 10 + gCurrentRoomEntry.mapY;
            for (location = 0; location < PC_RANDO_LOCATION_COUNT; location++)
            {
                const struct PcRandoLocation* pLocation = &gPcRandoLocations[location];

                if (pLocation->area == gCurrentArea && pLocation->room == gCurrentRoom &&
                    pLocation->mapX == mapX && pLocation->mapY == mapY && PC_RANDO_ITEM_IS_TANK(pLocation->item))
                    break;
            }
            if (location == PC_RANDO_LOCATION_COUNT || sPcRandoBlockCount == ARRAY_SIZE(sPcRandoBlocks))
                continue;

            sPcRandoBlocks[sPcRandoBlockCount].xPosition = x;
            sPcRandoBlocks[sPcRandoBlockCount].yPosition = y;
            sPcRandoBlocks[sPcRandoBlockCount].location = location;
            sPcRandoBlocks[sPcRandoBlockCount].slot = -1;
            sPcRandoBlockCount++;

            // 0 = hidden, 1 = visible, 2 = underwater
            kind = (behavior - CLIP_BEHAVIOR_HIDDEN_ENERGY_TANK) / 4;
            item = gPcRandoGame.placement[location];
            PcRandoTraceBlock(x, y, location, item);

            if (PC_RANDO_ITEM_IS_TANK(item))
            {
                if (kind == 0)
                {
                    // Stays hidden: only the tank it reveals changes
                    gBgPointersAndDimensions.pClipDecomp[position] = CLIPDATA_HIDDEN_ENERGY_TANK + item;
                }
                else
                {
                    u16 value = CLIPDATA_TILEMAP_FLAG | ((kind == 1 ? CLIPDATA_TILEMAP_ENERGY_TANK :
                        CLIPDATA_TILEMAP_UNDERWATER_ENERGY_TANK) + item);

                    gBgPointersAndDimensions.pClipDecomp[position] = value;
                    gBgPointersAndDimensions.backgrounds[1].pDecomp[position] = value;
                }
            }
            else
            {
                // An ability: collected as a tank block, drawn with its own graphics
                s32 slot = PcRandoSlotFor(item - PC_RANDO_ITEM_LONG);
                u16 value = CLIPDATA_TILEMAP_FLAG | (kind == 2 ? CLIPDATA_TILEMAP_UNDERWATER_ENERGY_TANK :
                    CLIPDATA_TILEMAP_ENERGY_TANK);

                if (kind == 0)
                {
                    // Stays hidden as an energy tank block; PcRandoRevealedBlock draws the ability
                    gBgPointersAndDimensions.pClipDecomp[position] = CLIPDATA_HIDDEN_ENERGY_TANK;
                    sPcRandoBlocks[sPcRandoBlockCount - 1].slot = slot;
                    continue;
                }

                gBgPointersAndDimensions.pClipDecomp[position] = value;
                gBgPointersAndDimensions.backgrounds[1].pDecomp[position] = slot >= 0 ? PC_RANDO_SLOT_BLOCK(slot) : value;
            }
        }
    }
}

u16 PcRandoRevealedBlock(u16 xPosition, u16 yPosition, u16 value)
{
    s32 i;

    if (!gPcRandoGame.active)
        return value;

    for (i = 0; i < sPcRandoBlockCount; i++)
    {
        if (sPcRandoBlocks[i].xPosition == xPosition && sPcRandoBlocks[i].yPosition == yPosition)
            return sPcRandoBlocks[i].slot >= 0 ? PC_RANDO_SLOT_BLOCK(sPcRandoBlocks[i].slot) : value;
    }

    return value;
}

s32 PcRandoBlockPickup(u16 xPosition, u16 yPosition)
{
    s32 i;
    u8 item;

    if (!gPcRandoGame.active)
        return -1;

    for (i = 0; i < sPcRandoBlockCount; i++)
    {
        if (sPcRandoBlocks[i].xPosition == xPosition && sPcRandoBlocks[i].yPosition == yPosition)
            break;
    }
    if (i == sPcRandoBlockCount)
        return -1;

    item = gPcRandoGame.placement[sPcRandoBlocks[i].location];
    gPcRandoGame.collected[sPcRandoBlocks[i].location / 8] |= 1 << (sPcRandoBlocks[i].location % 8);
    if (PC_RANDO_ITEM_IS_TANK(item))
        return -1;

    return PcRandoGiveItem(item);
}

#endif // PLATFORM_PC
