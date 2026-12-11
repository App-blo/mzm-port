/* 3DS layer compositor (gpu_3ds.c) */
#ifndef GPU_3DS_H
#define GPU_3DS_H

#include <stdint.h>

int PcGpuInit(void);
void PcGpuExit(void);
/* Waits for the GPU to finish the last frame, before the PPU writes the layers */
void PcGpuFrameStart(void);
/* Composes the layers into a w x 160 frame and draws it on the top screen */
void PcGpuCompose(int w, float scale, int filter);
/* The last frame darkened, with `menu` (ABGR8888, w x 160, alpha 0 = nothing) on top */
void PcGpuShowMenu(const uint32_t* menu, int w, float scale, int filter);
/* Debug: the last composed frame as ABGR8888, w x 160 (the GPU must be idle) */
void PcGpuReadFrame(uint32_t* out, int w);
int PcGpuDrawCalls(void);
/*
 * The bottom screen (bottom_3ds.c): its interface (BOTTOM_UI_TEX_W x BOTTOM_UI_TEX_H, the screen
 * in its top left) and the map's 32 x 32 cells (BOTTOM_MAP_TEX_W x BOTTOM_MAP_TEX_H), RGB565 in
 * the GPU's tiled layout: 8x8 blocks of 64 texels, Z-ordered inside.
 */
#define BOTTOM_UI_TEX_W 512
#define BOTTOM_UI_TEX_H 256
#define BOTTOM_MAP_TEX_W 256
#define BOTTOM_MAP_TEX_H 256
/* The textures, to write into (waits for the GPU to be done with them), and their flush */
uint16_t* PcGpuBottomUi(void);
uint16_t* PcGpuBottomMap(void);
void PcGpuBottomFlush(int ui, int map);
/* What the bottom screen shows */
struct PcBottomView
{
    int show;                       /* 0: black */
    int viewX, viewY, viewW, viewH; /* where the map goes on the screen */
    int mapX, mapY, zoom;           /* the map's texel at its top left, and how much bigger */
    int markerX, markerY, markerW, markerH; /* a rectangle over it, when markerW > 0 */
    uint32_t markerColor;           /* 0xAABBGGRR */
};
/* Where the game draws: on the bottom screen, 1:1, with the top showing the last gameplay frame
   blurred and darkened; else on the top. `blurCapture`: this frame is gameplay to keep for that */
void PcGpuSetGameScreen(int onBottom, int blurCapture);
/* Next frame, the bottom screen shows `view` (and keeps showing it) */
void PcGpuSetBottom(const struct PcBottomView* view);

#endif
