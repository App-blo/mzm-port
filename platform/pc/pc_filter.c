/*
 * Display filters, done on the CPU: the frame is small (at most 400x160), so an upscaled copy
 * with the pattern drawn in costs little, and works with any SDL renderer.
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "pc_platform.h"

/* Color correction table, indexed by the 15-bit GBA color */
static uint32_t sColorTable[0x8000];
static int sColorTableReady;

/*
 * The GBA's LCD has a darker gamma and its color channels bleed into each other. This is the
 * usual model for it: linearize with a gamma of 4, mix the channels, re-encode for a 2.2 display.
 */
static void PcBuildColorTable(void)
{
    int c;

    for (c = 0; c < 0x8000; c++)
    {
        double r = pow((c & 0x1F) / 31.0, 4.0);
        double g = pow(((c >> 5) & 0x1F) / 31.0, 4.0);
        double b = pow(((c >> 10) & 0x1F) / 31.0, 4.0);
        double outR = (255 * r + 50 * g + 0 * b) / 255.0;
        double outG = (10 * r + 230 * g + 30 * b) / 255.0;
        double outB = (50 * r + 10 * g + 220 * b) / 255.0;
        uint32_t ir, ig, ib;

        outR = pow(outR > 1 ? 1 : outR, 1 / 2.2) * 255 * 255 / 280;
        outG = pow(outG > 1 ? 1 : outG, 1 / 2.2) * 255 * 255 / 280;
        outB = pow(outB > 1 ? 1 : outB, 1 / 2.2) * 255 * 255 / 280;
        ir = (uint32_t)outR;
        ig = (uint32_t)outG;
        ib = (uint32_t)outB;
        sColorTable[c] = 0xFF000000 | (ib << 16) | (ig << 8) | ir;
    }
    sColorTableReady = 1;
}

static inline uint32_t PcCorrectColor(uint32_t pixel)
{
    /* Frames hold 5-bit channels expanded to 8 bits, take the top 5 bits back */
    uint32_t c = ((pixel >> 3) & 0x1F) | (((pixel >> 11) & 0x1F) << 5) | (((pixel >> 19) & 0x1F) << 10);
    return sColorTable[c];
}

/* Multiplies a pixel by level / 256 */
static inline uint32_t PcShade(uint32_t pixel, uint32_t level)
{
    uint32_t r = ((pixel & 0xFF) * level) >> 8;
    uint32_t g = (((pixel >> 8) & 0xFF) * level) >> 8;
    uint32_t b = (((pixel >> 16) & 0xFF) * level) >> 8;
    return 0xFF000000 | (b << 16) | (g << 8) | r;
}

/* a * (256 - alpha) + b * alpha, alpha in 0..256 */
static inline uint32_t PcBlend(uint32_t a, uint32_t b, uint32_t alpha)
{
    uint32_t inv = 256 - alpha;
    uint32_t r = ((a & 0xFF) * inv + (b & 0xFF) * alpha) >> 8;
    uint32_t g = (((a >> 8) & 0xFF) * inv + ((b >> 8) & 0xFF) * alpha) >> 8;
    uint32_t bl = (((a >> 16) & 0xFF) * inv + ((b >> 16) & 0xFF) * alpha) >> 8;
    return 0xFF000000 | (bl << 16) | (g << 8) | r;
}

/* ---------------------------------------------------------------- Edge smoothing (xBR style) */

/*
 * An edge-directed scaler in the spirit of Hyllian's xBR. For each corner of every source pixel
 * it compares the color gradients along the two diagonals around that corner; where an edge runs
 * across the corner, the corner is filled with the color on the other side of the edge. Shallow
 * and steep edges (2:1 slopes) get a longer fill so stairs turn into straight lines. Flat areas
 * and isolated details keep their sharp pixels.
 *
 * The fill shapes are the parts of the output block past a line, measured per output pixel by
 * supersampling, so any scale works.
 */

#define XBR_MAX_SCALE 8

enum XbrShape {
    XBR_DIAGONAL,
    XBR_SHALLOW,
    XBR_STEEP,
    XBR_SHALLOW_AND_STEEP,
    XBR_SHAPE_COUNT
};

/* Coverage (0..256) of each output pixel of the block, per scale, shape and corner */
static uint16_t sXbrMask[XBR_MAX_SCALE + 1][XBR_SHAPE_COUNT][4][XBR_MAX_SCALE * XBR_MAX_SCALE];
static int sXbrMaskReady;

/* Brightness and color difference planes of the source, for the distances */
static int16_t sY[PC_MAX_SCREEN_W * GBA_SCREEN_H];
static int16_t sU[PC_MAX_SCREEN_W * GBA_SCREEN_H];
static int16_t sV[PC_MAX_SCREEN_W * GBA_SCREEN_H];

/* Corner k is the bottom right corner turned k quarter turns clockwise */
static void PcRotate(int k, int x, int y, int* outX, int* outY)
{
    while (k-- > 0)
    {
        int t = x;
        x = -y;
        y = t;
    }
    *outX = x;
    *outY = y;
}

static int PcXbrInside(int shape, double x, double y)
{
    /* Bottom right corner, block coordinates in [-1, 1] */
    int diagonal = x + y >= 1.0;
    int shallow = x + 2 * y >= 1.0 && y > 0;
    int steep = 2 * x + y >= 1.0 && x > 0;

    switch (shape)
    {
        case XBR_DIAGONAL: return diagonal;
        case XBR_SHALLOW: return shallow || diagonal;
        case XBR_STEEP: return steep || diagonal;
        default: return shallow || steep || diagonal;
    }
}

static void PcBuildXbrMasks(void)
{
    const int samples = 8;
    int scale, shape, corner, sx, sy, i, j;

    for (scale = 2; scale <= XBR_MAX_SCALE; scale++)
    {
        for (shape = 0; shape < XBR_SHAPE_COUNT; shape++)
        {
            for (corner = 0; corner < 4; corner++)
            {
                for (sy = 0; sy < scale; sy++)
                {
                    for (sx = 0; sx < scale; sx++)
                    {
                        int hits = 0;

                        for (j = 0; j < samples; j++)
                        {
                            for (i = 0; i < samples; i++)
                            {
                                /* Sample position in [-1, 1], then turned back to the canonical corner */
                                double u = ((sx + (i + 0.5) / samples) / scale) * 2 - 1;
                                double v = ((sy + (j + 0.5) / samples) / scale) * 2 - 1;
                                double cu = u, cv = v;
                                int k;

                                for (k = 0; k < (4 - corner) % 4; k++)
                                {
                                    double t = cu;
                                    cu = -cv;
                                    cv = t;
                                }
                                hits += PcXbrInside(shape, cu, cv);
                            }
                        }
                        sXbrMask[scale][shape][corner][sy * scale + sx] =
                            (uint16_t)((hits * 256 + samples * samples / 2) / (samples * samples));
                    }
                }
            }
        }
    }
    sXbrMaskReady = 1;
}

static inline int PcXbrDist(int a, int b)
{
    return 48 * abs(sY[a] - sY[b]) + 7 * abs(sU[a] - sU[b]) + 6 * abs(sV[a] - sV[b]);
}

static void PcXbr(const uint32_t* src, int w, int h, int scale, uint32_t* dst)
{
    static int sOffsets[4][12][2];
    static int sOffsetsReady;
    /* Canonical neighbors: E, F, H, I, C, G, D, B, F4, I4, H5, I5 */
    static const int base[12][2] = {
        { 0, 0 }, { 1, 0 }, { 0, 1 }, { 1, 1 }, { 1, -1 }, { -1, 1 },
        { -1, 0 }, { 0, -1 }, { 2, 0 }, { 2, 1 }, { 0, 2 }, { 1, 2 },
    };
    const int dstW = w * scale;
    int x, y, i, k;

    if (!sXbrMaskReady)
        PcBuildXbrMasks();
    if (!sOffsetsReady)
    {
        for (k = 0; k < 4; k++)
            for (i = 0; i < 12; i++)
                PcRotate(k, base[i][0], base[i][1], &sOffsets[k][i][0], &sOffsets[k][i][1]);
        sOffsetsReady = 1;
    }

    for (i = 0; i < w * h; i++)
    {
        int r = src[i] & 0xFF, g = (src[i] >> 8) & 0xFF, b = (src[i] >> 16) & 0xFF;

        sY[i] = (int16_t)((299 * r + 587 * g + 114 * b) / 1000);
        sU[i] = (int16_t)((-169 * r - 331 * g + 500 * b) / 1000);
        sV[i] = (int16_t)((500 * r - 419 * g - 81 * b) / 1000);
    }

    for (y = 0; y < h; y++)
    {
        for (x = 0; x < w; x++)
        {
            const uint32_t center = src[y * w + x];
            uint32_t* block = &dst[y * scale * dstW + x * scale];
            int sx, sy;

            for (sy = 0; sy < scale; sy++)
                for (sx = 0; sx < scale; sx++)
                    block[sy * dstW + sx] = center;

            for (k = 0; k < 4; k++)
            {
                int n[12];
                int e, ii, edge, shape;
                uint32_t fill;
                const uint16_t* mask;
                enum { E, F, H, I, C, G, D, B, F4, I4, H5, I5 };

                for (i = 0; i < 12; i++)
                {
                    int nx = x + sOffsets[k][i][0];
                    int ny = y + sOffsets[k][i][1];

                    nx = nx < 0 ? 0 : nx >= w ? w - 1 : nx;
                    ny = ny < 0 ? 0 : ny >= h ? h - 1 : ny;
                    n[i] = ny * w + nx;
                }

                if (src[n[E]] == src[n[F]] || src[n[E]] == src[n[H]])
                    continue;

                /* Gradient along the edge through the corner, against the one across it */
                e = PcXbrDist(n[E], n[C]) + PcXbrDist(n[E], n[G]) + PcXbrDist(n[I], n[F4]) +
                    PcXbrDist(n[I], n[H5]) + 4 * PcXbrDist(n[H], n[F]);
                ii = PcXbrDist(n[H], n[D]) + PcXbrDist(n[H], n[I5]) + PcXbrDist(n[F], n[I4]) +
                    PcXbrDist(n[F], n[B]) + 4 * PcXbrDist(n[E], n[I]);
                if (e >= ii)
                    continue;

                /* Keep single-pixel details (dots, thin corners) */
                edge = (src[n[F]] != src[n[B]] && src[n[H]] != src[n[D]]) ||
                    (src[n[E]] == src[n[I]] && src[n[F]] != src[n[I4]] && src[n[H]] != src[n[I5]]) ||
                    src[n[E]] == src[n[G]] || src[n[E]] == src[n[C]];
                if (!edge)
                    continue;

                fill = PcXbrDist(n[E], n[F]) <= PcXbrDist(n[E], n[H]) ? src[n[F]] : src[n[H]];

                {
                    int ke = PcXbrDist(n[F], n[G]);
                    int ki = PcXbrDist(n[H], n[C]);
                    int shallow = 2 * ke <= ki && src[n[E]] != src[n[G]] && src[n[D]] != src[n[G]];
                    int steep = ke >= 2 * ki && src[n[E]] != src[n[C]] && src[n[B]] != src[n[C]];

                    shape = shallow && steep ? XBR_SHALLOW_AND_STEEP :
                        shallow ? XBR_SHALLOW : steep ? XBR_STEEP : XBR_DIAGONAL;
                }

                mask = sXbrMask[scale][shape][k];
                for (sy = 0; sy < scale; sy++)
                {
                    for (sx = 0; sx < scale; sx++)
                    {
                        uint16_t alpha = mask[sy * scale + sx];

                        if (alpha != 0)
                            block[sy * dstW + sx] = PcBlend(block[sy * dstW + sx], fill, alpha);
                    }
                }
            }
        }
    }
}

/* ---------------------------------------------------------------- Entry point */

void PcFilterApply(const uint32_t* src, int srcW, int srcH, int scale, int filter, int colorCorrection,
    uint32_t* dst)
{
    static uint32_t sCorrected[PC_MAX_SCREEN_W * GBA_SCREEN_H];
    int x, y, sx, sy;

    if (colorCorrection)
    {
        if (!sColorTableReady)
            PcBuildColorTable();
        for (x = 0; x < srcW * srcH; x++)
            sCorrected[x] = PcCorrectColor(src[x]);
        src = sCorrected;
    }

    if (filter == PC_FILTER_NONE || scale < 2)
    {
        memcpy(dst, src, (size_t)srcW * srcH * sizeof(uint32_t));
        return;
    }

    if (filter == PC_FILTER_SMOOTH)
    {
        PcXbr(src, srcW, srcH, scale > XBR_MAX_SCALE ? XBR_MAX_SCALE : scale, dst);
        return;
    }

    for (y = 0; y < srcH; y++)
    {
        for (x = 0; x < srcW; x++)
        {
            uint32_t pixel = src[y * srcW + x];

            for (sy = 0; sy < scale; sy++)
            {
                uint32_t* out = &dst[(y * scale + sy) * srcW * scale + x * scale];
                /* Scanlines: the bottom third of every row is dimmed */
                int dimRow = filter == PC_FILTER_SCANLINES ? sy >= scale - (scale + 2) / 3 : sy == scale - 1;

                for (sx = 0; sx < scale; sx++)
                {
                    uint32_t level = 256;

                    if (filter == PC_FILTER_SCANLINES)
                    {
                        if (dimRow)
                            level = 150;
                    }
                    else
                    {
                        /* LCD: thin dark grid between pixels, like the GBA screen up close */
                        if (dimRow || sx == scale - 1)
                            level = 185;
                    }

                    out[sx] = level == 256 ? pixel : PcShade(pixel, level);
                }
            }
        }
    }
}
