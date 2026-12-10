#ifndef PC_WIDESCREEN_H
#define PC_WIDESCREEN_H

/*
 * Widescreen for the PC port (platform/pc/pc_main.c).
 *
 * During gameplay the renderer draws gPcWideMargin extra pixels on each side of the 240 pixel
 * screen. The game logic keeps its 240 pixel camera (gBg1XPosition is still the left edge of
 * the GBA screen); these helpers widen what depends on the visible area: camera limits,
 * tilemap streaming and sprite culling. On GBA everything here is 0.
 */

#include "types.h"

#ifdef PLATFORM_PC

// Pixels drawn past each side of the GBA screen during gameplay (0 = widescreen off)
extern s32 gPcWideMargin;

// Horizontal area the camera may show, in world sub-pixels. The renderer blacks out the rest,
// so the wide view never reveals what is past the edges of the room or of the current scroll
extern s32 gPcViewLimitLeft;
extern s32 gPcViewLimitRight;

// Number of OAM slots used by the HUD (the first ones), drawn even past those limits
extern s32 gPcHudOamCount;

// The HUD (energy, ammo, minimap) is shown elsewhere (the 3DS bottom screen): the game draws none
extern s32 gPcHudElsewhere;

#define PC_WIDE_MARGIN (gPcWideMargin)
#define PC_WIDE_MARGIN_SUB_PIXEL (gPcWideMargin * PIXEL_SIZE)
// Extra blocks to keep loaded on each side (a block is 16 pixels)
#define PC_WIDE_MARGIN_BLOCKS ((gPcWideMargin + PIXEL_PER_BLOCK - 1) / PIXEL_PER_BLOCK)

#define PC_SET_VIEW_LIMITS(left, right) \
    do { gPcViewLimitLeft = (left); gPcViewLimitRight = (right); } while (0)

#else

#define PC_WIDE_MARGIN 0
#define PC_WIDE_MARGIN_SUB_PIXEL 0
#define PC_WIDE_MARGIN_BLOCKS 0
#define PC_SET_VIEW_LIMITS(left, right) do {} while (0)

#endif // PLATFORM_PC

#endif // PC_WIDESCREEN_H
