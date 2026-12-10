/* The bottom screen (bottom_3ds.c) */
#ifndef BOTTOM_3DS_H
#define BOTTOM_3DS_H

#include <stdint.h>

/* Once a frame, before PcGpuCompose: redraws the bottom screen when something on it changed */
void PcBottomFrame(unsigned frame);
/* A touch at (x, y): 1 if it asks for the options menu */
int PcBottomTouch(int x, int y);
/* The game's buttons (GBA bits) with the arm button added while a touched weapon stays armed */
uint16_t PcBottomKeys(uint16_t keys);

#endif
