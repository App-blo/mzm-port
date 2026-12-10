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
 * The bottom screen (bottom_3ds.c): a map texture and a bar texture, RGB565 in the GPU's tiled
 * layout (8x8 blocks of 64 texels, Z-ordered inside). The map texture holds the 32 x 32 cells of
 * the map in its top left BOTTOM_MAP_PX x BOTTOM_MAP_PX texels.
 */
#define BOTTOM_MAP_TEX_W 512
#define BOTTOM_MAP_TEX_H 256
#define BOTTOM_BAR_TEX_W 512
#define BOTTOM_BAR_TEX_H 32
#define BOTTOM_SIDE_TEX_W 64
#define BOTTOM_SIDE_TEX_H 256
#define BOTTOM_MAP_PX 256
/* On the screen: the map above the bar, the side panel on its right */
#define BOTTOM_MAP_H 216
#define BOTTOM_MAP_W 256
/* The textures, to write into (waits for the GPU to be done with them), and their flush */
uint16_t* PcGpuBottomMap(void);
uint16_t* PcGpuBottomBar(void);
uint16_t* PcGpuBottomSide(void);
void PcGpuBottomFlush(int map, int bar, int side);
/*
 * Next frame, the bottom screen shows the map texture from texel (mapX, mapY), enlarged `zoom`
 * times, with a marker of `color` (0xAABBGGRR, screen pixels) when mw > 0
 */
void PcGpuSetBottom(int mapX, int mapY, int zoom, int mx, int my, int mw, int mh, uint32_t color);

#endif
