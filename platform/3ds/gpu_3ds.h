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
/* The options menu (320 x 240, ABGR8888, alpha 0 where it draws nothing) on the bottom screen */
void PcGpuShowMenu(const uint32_t* menu, int y0, int y1, float scale, int filter);
/* Debug: the last composed frame as ABGR8888, w x 160 (the GPU must be idle) */
void PcGpuReadFrame(uint32_t* out, int w);
int PcGpuDrawCalls(void);
/*
 * The bottom screen (bottom_3ds.c): its interface (BOTTOM_UI_TEX_W x BOTTOM_UI_TEX_H, the screen
 * in its top left, see-through where the map shows, and Samus's icon beside it), RGBA5551, and the
 * map's 32 x 32 cells (BOTTOM_MAP_TEX_W x BOTTOM_MAP_TEX_H), RGB565; in the GPU's tiled layout: 8x8 blocks of 64 texels, Z-ordered inside.
 */
#define BOTTOM_UI_TEX_W 512
#define BOTTOM_UI_TEX_H 256
#define BOTTOM_MAP_TEX_W 256
#define BOTTOM_MAP_TEX_H 256
/* The textures, to write into (waits for the GPU to be done with them), and their flush */
uint16_t* PcGpuBottomUi(void);
uint16_t* PcGpuBottomMap(void);
void PcGpuBottomFlush(int ui, int map);
/* The pause screen (pause_wide_3ds.c): its map and the grid cell around it (RGBA5551, tiled); its
   frame goes in the menu's texture (BOTTOM_UI_TEX_W a row, 0xRRGGBBAA, tiled) */
#define PAUSE_MAP_TEX_W 256
uint16_t* PcGpuPauseMap(void);
uint16_t* PcGpuPauseGrid(void);
uint32_t* PcGpuPauseUi(void);
void PcGpuPauseFlush(int map, int grid, int ui);
/* What the bottom screen shows */
struct PcBottomView
{
    int show;                       /* 0: black */
    int viewX, viewY, viewW, viewH; /* where the map goes on the screen */
    int mapX, mapY, zoom;           /* the map's texel at its top left, and how much bigger */
    /* An icon over it, under the interface, when iconW > 0: its place on the screen, and in the
       interface's texture; `zoom` times bigger too */
    int iconX, iconY, iconW, iconH, iconTexX, iconTexY;
    /* The pause screen instead: its map's pixel at the screen's top left, and its zoom */
    int pause;
    float pauseX, pauseY, pauseZoom;
    int pauseFade;                  /* -16 (black) to 16 (white) */
};
/* Where the game draws: PC_GAME_TOP, or on the bottom screen (1:1 in a frame, or enlarged to its
   width) with the top showing the last gameplay frame blurred and darkened. `blurCapture`: this
   frame is gameplay to keep for that */
enum { PC_GAME_TOP, PC_GAME_BOTTOM_1X, PC_GAME_BOTTOM_FIT,
    /* The bottom screen shows its own view (PcGpuSetBottom) in place of the game */
    PC_GAME_BOTTOM_VIEW };
void PcGpuSetGameScreen(int where, int blurCapture);
/* Next frame, the bottom screen shows `view` (and keeps showing it) */
void PcGpuSetBottom(const struct PcBottomView* view);

#endif
