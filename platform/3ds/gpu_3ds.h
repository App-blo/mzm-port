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

#endif
