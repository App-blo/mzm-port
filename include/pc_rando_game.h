#ifndef PC_RANDO_GAME_H
#define PC_RANDO_GAME_H

/*
 * Randomizer, game side (src/pc_rando_game.c): a new game on the RANDOM difficulty gets its
 * items shuffled from a seed (platform/pc/pc_rando.c places them so the game can be finished).
 * Everything here does nothing in a game that isn't random.
 */

#include "types.h"

#ifdef PLATFORM_PC

// Whether the current game is random
boolu8 PcRandoIsActive(void);
// The seed of the current game
u32 PcRandoSeed(void);

// File select: the next new game is random (or not)
void PcRandoRequestNewGame(boolu8 random);
// A new game starts: shuffles its items when it was requested
void PcRandoOnNewFile(void);

// Save file: the randomizer data lives in the free space of the save file
void PcRandoWriteSave(u8* pData);
void PcRandoReadSave(const u8* pData);

// The room's tilemap and clipdata were loaded: puts the room's items in its tank blocks
void PcRandoRoomLoad(void);
// The room's tileset was (re)loaded: draws the abilities shown in tank blocks again
void PcRandoRefreshGfx(void);
// Every frame of gameplay: animates the abilities shown in tank blocks
void PcRandoUpdate(void);

/*
 * Samus touches the tank block at a position: gives an ability placed there and returns its
 * message. Returns -1 when the vanilla code should handle it (a tank, or not random).
 */
s32 PcRandoBlockPickup(u16 xPosition, u16 yPosition);
// BG1 value of a hidden tank block once revealed: the ability's graphics if it hides one
u16 PcRandoRevealedBlock(u16 xPosition, u16 yPosition, u16 value);

/*
 * The item of the room's item sprite (chozo statue, morph ball, charge beam, power grip):
 * -1 when not random, else whether it was taken
 */
s32 PcRandoTakenHere(void);
// Gives the item of the room's item sprite: -1 when not random, else the message to show
s32 PcRandoCollectHere(void);

/*
 * Draws the item placed at the room's chozo statue in its ball, over the icon of the original
 * item (frameCount frames of it, 1 to 3). Returns -1 when the original icon stays.
 */
s32 PcRandoDrawStatueItem(u8 gfxSlot, u8 paletteRow, u8 frameCount);

// Whether the unknown items (plasma beam, space jump, gravity suit) work before the fully powered suit
boolu8 PcRandoUnknownItemsUsable(void);
// Whether the hint statues are already seated: random games without the original hints (as MZMR)
boolu8 PcRandoHintStatuesSeated(void);

#endif // PLATFORM_PC

#endif // PC_RANDO_GAME_H
