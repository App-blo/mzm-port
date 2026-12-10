/* The bottom screen (bottom_3ds.c) */
#ifndef BOTTOM_3DS_H
#define BOTTOM_3DS_H

/* Once a frame, before PcGpuCompose: redraws the bottom screen when something on it changed */
void PcBottomFrame(unsigned frame);
/* A touch at (x, y): 1 if it asks for the options menu */
int PcBottomTouch(int x, int y);

#endif
