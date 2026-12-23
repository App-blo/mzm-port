/*
 * The pause screen's map, extended to the bottom screen with the game's own graphics
 * (pause_wide_3ds.c).
 */
#ifndef PAUSE_WIDE_3DS_H
#define PAUSE_WIDE_3DS_H

#include <stdint.h>

#define PAUSE_WIDE_W 320
#define PAUSE_WIDE_H 240

/* The area's map: 32 x 32 cells of 8 pixels */
#define PAUSE_MAP_CELLS 32

/*
 * Draws the pause screen as it is now, in three images: the map (`map`, 256 x 256 RGBA5551,
 * with Samus and the bosses on it, see-through where empty), the empty grid that goes on around it (`grid`, 8 x 8) and
 * the frame, bars and names over them (`ui`, PAUSE_WIDE_W a row, 0xRRGGBBAA). Only what changed
 * since the last call is drawn: returns which images did.
 */
enum { PAUSE_UI = 1, PAUSE_MAP = 2, PAUSE_GRID = 4 };
int PcPauseWideRender(uint32_t* ui, uint16_t* map, uint16_t* grid);
/* The 8x8 blocks of `ui` (40 a row) and cells of `map` the last render changed */
extern uint8_t gPcPauseWideDirty[(PAUSE_WIDE_W / 8) * (PAUSE_WIDE_H / 8)];
extern uint8_t gPcPauseMapDirty[PAUSE_MAP_CELLS * PAUSE_MAP_CELLS];

/* The map pixel at the screen's top left and how much bigger the map is; FALSE: a black
   screen. fade: -16 (black) to 16 (white), over everything */
int PcPauseWideView(float* left, float* top, float* zoom, int* fade);

/*
 * The options menu's background, with the pause screen's graphics: its grid, frame and bars, the
 * left label (`label`: VOLVER) and the name box nameExtra pixels wider (for the section's name).
 * RGB565, PAUSE_WIDE_W a row. barOnly: just the top bar (16 rows), the rest is already in `out`.
 */
void PcPauseWideMenu(uint16_t* out, const char* label, int nameExtra, int barOnly);

/* Forgets the last composition: the next render draws everything */
void PcPauseWideReset(void);

/*
 * The gameplay's interface, in the same style (bottom_3ds.c). The visor: the pause screen's frame
 * and bars, without its buttons, over the status screen's background (PAUSE_WIDE_W x PAUSE_WIDE_H,
 * ABGR). Its bars, which go over the cards, have PAUSE_VISOR_BAR as alpha.
 */
#define PAUSE_VISOR_BAR 0xFE000000u
void PcPauseWideVisor(uint32_t* out);
/* The name box's inside with an area's name (48 x 8), and Samus's icon (16 x 8, frames 0 to 3) */
void PcPauseWideAreaName(uint32_t* dst, int pitch, int area);
void PcPauseWideSamus(uint32_t* dst, int pitch, int suitless, int frame);

/*
 * The touch screen on the pause screen's map (touching: held, at x, y): the top bar's sides
 * press L and R, the bottom right corner A; dragging moves the map. The + pad
 * moves it too. Returns the game's keys with all that.
 */
uint16_t PcPauseWideTouch(uint16_t keys, int touching, int x, int y);
/* Enlarges the map twice, or back */
void PcPauseWideZoom(void);
/* While the map is not shown */
void PcPauseWideTouchReset(void);
/* Out of the pause screen: the next one centers the map again (saves the zoom, if changed) */
void PcPauseWideClosed(void);

#endif
