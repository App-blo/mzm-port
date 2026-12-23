/*
 * 3DS layer compositor. The PPU (pc_ppu.c) draws each BG into its own texture and the sprites
 * into another, and keeps the state of every line (gPcLineState). Here the GPU stacks them like
 * the GBA does, into a 512x256 texture at the GBA's resolution, which is then drawn enlarged on
 * the top screen:
 *  - lines with the same state form a band; inside a band, the windows split the columns into
 *    spans, each with the layers (and the color effect) its window allows;
 *  - in each span: the backdrop, then from priority 3 to 0 the BGs of that priority (higher
 *    index first) and the sprites of that priority on top; transparent texels are discarded by
 *    the alpha test, the sprite pass picks its priority by the texel's alpha;
 *  - alpha blending is the GPU's blending with constant factors (EVA for the layer, EVB for what
 *    is below), brightness up / down a texture combiner.
 * Differences with the GBA: a blended layer mixes with whatever is below, not only with a second
 * target layer; the sprite window (OBJ window) is not applied.
 */
#include <3ds.h>
#include <citro3d.h>
#include <stddef.h>
#include <string.h>

#include "pc_platform.h"
#include "log_3ds.h"
#include "gpu_3ds.h"

extern const unsigned char compose_shbin[];
extern const unsigned int compose_shbin_size;

#define TEX_W PC_FRAME_PITCH
#define TEX_H 256
#define TOP_W 400
#define TOP_H 240
#define BOTTOM_W 320
#define BOTTOM_H 240
#define MAX_VERTICES 8192

#define LAYER_OBJ 4

typedef struct {
    float x, y;
    float u, v;
} Vertex;

/* Offsets of the tiled layout (menu and debug reads) */
static uint32_t gPcTexCol[PC_FRAME_PITCH];
static uint32_t gPcTexRow[GBA_SCREEN_H];
/*
 * What the PPU writes: each layer in linear rows (PC_FRAME_PITCH pixels, 160 rows), in the
 * texture's format. The GPU's transfer engine tiles them into the textures each frame: writing
 * the tiled layout from the CPU scattered every line over the cache.
 */
static uint16_t* sBgLinear[2][4];
static uint32_t* sObjLinear[2];
/*
 * Two sets: the PPU writes one while the GPU still tiles the other (the last frame), so the CPU
 * never waits for the GPU at the start of a frame
 */
int gPcLayerBuffer;

static C3D_Tex sBgTex[4];
/* Whole-map textures of the text BGs (pc_ppu.c keeps them up to date) */
static C3D_Tex sBgMapTex[4];
static int sBgMapW[4], sBgMapH[4];
static C3D_Tex sObjTex;
/* The GPU draws the sprites into sObjTex (frames with gPcObjGpu) */
static C3D_RenderTarget* sObjTarget;
/* Sprite images (pc_ppu.c fills them) */
static C3D_Tex sObjImg[PC_OBJ_IMAGES];
static uint8_t sObjImgW[PC_OBJ_IMAGES], sObjImgH[PC_OBJ_IMAGES];
static C3D_Tex sMenuTex;
/* The composed frame (GBA resolution), drawn on the screen afterwards */
static C3D_Tex sFrameTex;
static C3D_RenderTarget* sBottom;
/* The bottom screen: its interface (all but the map) and the map's 32 x 32 cells */
static C3D_Tex sBottomUiTex;
static C3D_Tex sBottomMapTex;
/* The pause screen's map, and a cell of the grid around it (repeated) */
static C3D_Tex sPauseMapTex, sPauseGridTex;
static C3D_RenderTarget* sFrameTarget;
/* The last gameplay frame, halved twice (a soft blur once enlarged again) */
#define BLUR_STEPS 2
static C3D_Tex sBlurTex[BLUR_STEPS];
static C3D_RenderTarget* sBlurTarget[BLUR_STEPS];
static int sBlurW;
/* Where the game draws this frame: 0 the top screen, 1 the bottom one (the top shows the blur) */
static int sGameOnBottom;
/* Whether this frame is a gameplay one to blur (kept for the top while the game is on the bottom) */
static int sBlurCapture;
static C3D_RenderTarget* sTop;
static DVLB_s* sDvlb;
static shaderProgram_s sProgram;
static int sProjLoc;
static Vertex* sVertices;
static int sVertexCount;
static int sInFrame;
static int sLastW = GBA_SCREEN_W;
static int sDrawCalls;

uint16_t* PcHostBgLayer(int bg)
{
    return sBgLinear[gPcLayerBuffer][bg];
}

uint32_t* PcHostObjLayer(void)
{
    return sObjLinear[gPcLayerBuffer];
}

/* Offsets of the tiled layout: 8x8 tiles in rows, Z order inside a tile, the first row on top */
static void PcGpuTablesInit(void)
{
    int x, y;

    for (x = 0; x < TEX_W; x++)
        gPcTexCol[x] = (uint32_t)((x >> 3) * 64 + ((x & 1) | ((x & 2) << 1) | ((x & 4) << 2)));
    for (y = 0; y < GBA_SCREEN_H; y++)
        gPcTexRow[y] = (uint32_t)((y >> 3) * (TEX_W / 8) * 64 + (((y & 1) << 1) | ((y & 2) << 2) | ((y & 4) << 3)));
}

static int PcTexInitClear(C3D_Tex* tex, GPU_TEXCOLOR format, int bytes)
{
    if (!C3D_TexInit(tex, TEX_W, TEX_H, format))
        return 0;
    memset(tex->data, 0, (size_t)TEX_W * TEX_H * (size_t)bytes);
    C3D_TexFlush(tex);
    C3D_TexSetFilter(tex, GPU_NEAREST, GPU_NEAREST);
    C3D_TexSetWrap(tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
    return 1;
}

int PcGpuInit(void)
{
    int i, b;
    C3D_AttrInfo* attr;
    C3D_BufInfo* buf;

    PcGpuTablesInit();
    C3D_Init(C3D_DEFAULT_CMDBUF_SIZE * 2);

    /* The screen is RGB565: the target's output must say so (with RGBA8 the image doubles) */
    sTop = C3D_RenderTargetCreate(TOP_H, TOP_W, GPU_RB_RGBA8, -1);
    if (sTop == NULL)
        return 0;
    C3D_RenderTargetSetOutput(sTop, GFX_TOP, GFX_LEFT,
        GX_TRANSFER_FLIP_VERT(0) | GX_TRANSFER_OUT_TILED(0) | GX_TRANSFER_RAW_COPY(0) |
        GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) | GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB565) |
        GX_TRANSFER_SCALING(GX_TRANSFER_SCALE_NO));

    /* The bottom screen: drawn only in the frames it changes (PcGpuSetBottom) */
    sBottom = C3D_RenderTargetCreate(BOTTOM_H, BOTTOM_W, GPU_RB_RGBA8, -1);
    if (sBottom == NULL)
        return 0;
    C3D_RenderTargetSetOutput(sBottom, GFX_BOTTOM, GFX_LEFT,
        GX_TRANSFER_FLIP_VERT(0) | GX_TRANSFER_OUT_TILED(0) | GX_TRANSFER_RAW_COPY(0) |
        GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) | GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB565) |
        GX_TRANSFER_SCALING(GX_TRANSFER_SCALE_NO));
    if (!C3D_TexInit(&sBottomUiTex, BOTTOM_UI_TEX_W, BOTTOM_UI_TEX_H, GPU_RGBA5551) ||
        !C3D_TexInit(&sBottomMapTex, BOTTOM_MAP_TEX_W, BOTTOM_MAP_TEX_H, GPU_RGB565))
        return 0;
    memset(sBottomUiTex.data, 0, BOTTOM_UI_TEX_W * BOTTOM_UI_TEX_H * 2);
    memset(sBottomMapTex.data, 0, BOTTOM_MAP_TEX_W * BOTTOM_MAP_TEX_H * 2);
    C3D_TexFlush(&sBottomUiTex);
    C3D_TexFlush(&sBottomMapTex);
    C3D_TexSetFilter(&sBottomUiTex, GPU_NEAREST, GPU_NEAREST);
    C3D_TexSetFilter(&sBottomMapTex, GPU_NEAREST, GPU_NEAREST);
    if (!C3D_TexInit(&sPauseMapTex, PAUSE_MAP_TEX_W, PAUSE_MAP_TEX_W, GPU_RGBA5551) ||
        !C3D_TexInit(&sPauseGridTex, 8, 8, GPU_RGBA5551))
        return 0;
    C3D_TexSetFilter(&sPauseMapTex, GPU_NEAREST, GPU_NEAREST);
    C3D_TexSetFilter(&sPauseGridTex, GPU_NEAREST, GPU_NEAREST);
    C3D_TexSetWrap(&sPauseGridTex, GPU_REPEAT, GPU_REPEAT);

    for (i = 0; i < 4; i++)
    {
        if (!PcTexInitClear(&sBgTex[i], GPU_RGBA5551, 2))
            return 0;
        for (b = 0; b < 2; b++)
        {
            sBgLinear[b][i] = (uint16_t*)linearAlloc(TEX_W * GBA_SCREEN_H * 2);
            if (sBgLinear[b][i] == NULL)
                return 0;
            memset(sBgLinear[b][i], 0, TEX_W * GBA_SCREEN_H * 2);
        }
    }
    if (!PcTexInitClear(&sMenuTex, GPU_RGBA8, 4))
        return 0;
    /* In VRAM: the GPU draws the sprites into it, or tiles the PPU's texels into it */
    if (!C3D_TexInitVRAM(&sObjTex, TEX_W, TEX_H, GPU_RGBA8))
        return 0;
    C3D_TexSetFilter(&sObjTex, GPU_NEAREST, GPU_NEAREST);
    C3D_TexSetWrap(&sObjTex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
    sObjTarget = C3D_RenderTargetCreateFromTex(&sObjTex, GPU_TEXFACE_2D, 0, -1);
    if (sObjTarget == NULL)
        return 0;
    for (b = 0; b < 2; b++)
    {
        sObjLinear[b] = (uint32_t*)linearAlloc(TEX_W * GBA_SCREEN_H * 4);
        if (sObjLinear[b] == NULL)
            return 0;
        memset(sObjLinear[b], 0, TEX_W * GBA_SCREEN_H * 4);
    }

    if (!C3D_TexInitVRAM(&sFrameTex, TEX_W, TEX_H, GPU_RGBA8))
        return 0;
    sFrameTarget = C3D_RenderTargetCreateFromTex(&sFrameTex, GPU_TEXFACE_2D, 0, -1);
    if (sFrameTarget == NULL)
        return 0;
    C3D_TexSetWrap(&sFrameTex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
    {
        int i;

        for (i = 0; i < BLUR_STEPS; i++)
        {
            if (!C3D_TexInitVRAM(&sBlurTex[i], TEX_W >> (i + 1), TEX_H >> (i + 1), GPU_RGBA8))
                return 0;
            sBlurTarget[i] = C3D_RenderTargetCreateFromTex(&sBlurTex[i], GPU_TEXFACE_2D, 0, -1);
            if (sBlurTarget[i] == NULL)
                return 0;
            C3D_TexSetWrap(&sBlurTex[i], GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
            C3D_TexSetFilter(&sBlurTex[i], GPU_LINEAR, GPU_LINEAR);
        }
    }

    sVertices = (Vertex*)linearAlloc(MAX_VERTICES * sizeof(Vertex));
    if (sVertices == NULL)
        return 0;

    sDvlb = DVLB_ParseFile((u32*)compose_shbin, compose_shbin_size);
    shaderProgramInit(&sProgram);
    shaderProgramSetVsh(&sProgram, &sDvlb->DVLE[0]);
    C3D_BindProgram(&sProgram);
    sProjLoc = shaderInstanceGetUniformLocation(sProgram.vertexShader, "projection");

    attr = C3D_GetAttrInfo();
    AttrInfo_Init(attr);
    AttrInfo_AddLoader(attr, 0, GPU_FLOAT, 2);
    AttrInfo_AddLoader(attr, 1, GPU_FLOAT, 2);
    buf = C3D_GetBufInfo();
    BufInfo_Init(buf);
    BufInfo_Add(buf, sVertices, sizeof(Vertex), 2, 0x10);

    C3D_CullFace(GPU_CULL_NONE);
    C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
    return 1;
}

void PcGpuExit(void)
{
    int i;

    for (i = 0; i < 4; i++)
        if (sBgMapW[i] != 0)
            C3D_TexDelete(&sBgMapTex[i]);
    C3D_RenderTargetDelete(sFrameTarget);
    C3D_RenderTargetDelete(sTop);
    {
        int i;

        for (i = 0; i < BLUR_STEPS; i++)
        {
            C3D_RenderTargetDelete(sBlurTarget[i]);
            C3D_TexDelete(&sBlurTex[i]);
        }
    }
    C3D_RenderTargetDelete(sBottom);
    C3D_TexDelete(&sBottomUiTex);
    C3D_TexDelete(&sBottomMapTex);
    C3D_TexDelete(&sPauseMapTex);
    C3D_TexDelete(&sPauseGridTex);
    C3D_TexDelete(&sFrameTex);
    for (i = 0; i < 4; i++)
    {
        C3D_TexDelete(&sBgTex[i]);
        linearFree(sBgLinear[0][i]);
        linearFree(sBgLinear[1][i]);
    }
    linearFree(sObjLinear[0]);
    linearFree(sObjLinear[1]);
    for (i = 0; i < PC_OBJ_IMAGES; i++)
        if (sObjImgW[i] != 0)
            C3D_TexDelete(&sObjImg[i]);
    C3D_RenderTargetDelete(sObjTarget);
    C3D_TexDelete(&sObjTex);
    C3D_TexDelete(&sMenuTex);
    shaderProgramFree(&sProgram);
    DVLB_Free(sDvlb);
    linearFree(sVertices);
    C3D_Fini();
}

/* ---------------------------------------------------------------- Draw helpers */

/* screen: 0 a texture (texW x texH), 1 the top screen, 2 the bottom one */
static void PcSetProjectionTex(int screen, int texW, int texH)
{
    C3D_Mtx m;

    if (screen == 2)
        Mtx_OrthoTilt(&m, 0.0f, BOTTOM_W, BOTTOM_H, 0.0f, 0.0f, 1.0f, true);
    else if (screen)
        Mtx_OrthoTilt(&m, 0.0f, TOP_W, TOP_H, 0.0f, 0.0f, 1.0f, true);
    else
        Mtx_Ortho(&m, 0.0f, (float)texW, (float)texH, 0.0f, 0.0f, 1.0f, true);
    /* Depth: always -0.5, inside the clip volume (as in RE4's blit) */
    m.r[2].c[3] = m.r[2].c[2] = m.r[2].c[1] = 0.0f;
    m.r[2].c[0] = -0.5f;
    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, sProjLoc, &m);
}

static void PcSetProjection(int screen)
{
    PcSetProjectionTex(screen, TEX_W, TEX_H);
}

/* Next texture combiner stage PcEnvStage sets (the ones after it pass the color on) */
static int sEnvStage;

static void PcEnvReset(void)
{
    int i;

    sEnvStage = 0;
    for (i = 0; i < 6; i++)
    {
        C3D_TexEnv* env = C3D_GetTexEnv(i);

        C3D_TexEnvInit(env);
        C3D_TexEnvSrc(env, C3D_Both, i == 0 ? GPU_TEXTURE0 : GPU_PREVIOUS, 0, 0);
        C3D_TexEnvFunc(env, C3D_Both, GPU_REPLACE);
    }
}

/* The texture as it is */
static void PcEnvTexture(void)
{
    PcEnvReset();
}

/* One color everywhere (0xAABBGGRR) */
static void PcEnvSolid(u32 color)
{
    C3D_TexEnv* env;

    PcEnvReset();
    env = C3D_GetTexEnv(0);
    C3D_TexEnvSrc(env, C3D_Both, GPU_CONSTANT, 0, 0);
    C3D_TexEnvFunc(env, C3D_Both, GPU_REPLACE);
    C3D_TexEnvColor(env, color);
}

static u32 PcGray(int level)
{
    u32 v = (u32)(level < 0 ? 0 : (level > 255 ? 255 : level));
    return 0xFF000000 | (v << 16) | (v << 8) | v;
}

/* A stage more on the color: (texture or the stages before) `func` constant `color` */
static void PcEnvStage(GPU_COMBINEFUNC func, u32 color)
{
    C3D_TexEnv* env = C3D_GetTexEnv(sEnvStage);

    C3D_TexEnvSrc(env, C3D_RGB, sEnvStage == 0 ? GPU_TEXTURE0 : GPU_PREVIOUS, GPU_CONSTANT, 0);
    C3D_TexEnvFunc(env, C3D_RGB, func);
    C3D_TexEnvColor(env, color);
    sEnvStage++;
}

/* Brightness down: color * (16 - evy) / 16 (GBA effect 3) */
static void PcEnvDarken(int evy)
{
    PcEnvStage(GPU_MODULATE, PcGray((16 - evy) * 255 / 16));
}

/* Brightness up: color + (1 - color) * evy / 16 = color * (16 - evy) / 16 + evy / 16 (effect 2) */
static void PcEnvBrighten(int evy)
{
    PcEnvStage(GPU_MODULATE, PcGray((16 - evy) * 255 / 16));
    PcEnvStage(GPU_ADD, PcGray(evy * 255 / 16));
}

/*
 * The game's palette fade, on a map texture that holds the colors before it (PcLineState.mapFade):
 * color * level / 32, toward black or toward white
 */
static void PcEnvFade(int fade)
{
    int level = fade & PC_FADE_LEVEL;

    PcEnvStage(GPU_MODULATE, PcGray(level * 255 / 32));
    if (fade & PC_FADE_WHITE)
        PcEnvStage(GPU_ADD, PcGray((32 - level) * 255 / 32));
}

static void PcBlendNone(void)
{
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
}

/* layer * eva / 16 + below * evb / 16 (GBA effect 1, semi-transparent sprites) */
static void PcBlendAlpha(int eva, int evb)
{
    u32 a = (u32)(eva * 255 / 16);
    u32 b = (u32)(evb * 255 / 16);

    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_CONSTANT_ALPHA, GPU_CONSTANT_COLOR, GPU_ONE, GPU_ZERO);
    C3D_BlendingColor((a << 24) | (b << 16) | (b << 8) | b);
}

uint16_t* PcHostBgMapTexture(int bg, int w, int h)
{
    C3D_Tex* tex = &sBgMapTex[bg];

    if (sBgMapW[bg] == w && sBgMapH[bg] == h)
        return (uint16_t*)tex->data;
    if (sBgMapW[bg] != 0)
        C3D_TexDelete(tex);
    sBgMapW[bg] = sBgMapH[bg] = 0;
    if (!C3D_TexInit(tex, (u16)w, (u16)h, GPU_RGBA5551))
    {
        LOG("sin memoria para el mapa del fondo %d (%dx%d)", bg, w, h);
        return NULL;
    }
    C3D_TexSetFilter(tex, GPU_NEAREST, GPU_NEAREST);
    C3D_TexSetWrap(tex, GPU_REPEAT, GPU_REPEAT);
    sBgMapW[bg] = w;
    sBgMapH[bg] = h;
    return (uint16_t*)tex->data;
}

void PcHostBgMapBegin(void)
{
    PcGpuFrameStart();
}

uint32_t* PcHostObjImage(int slot, int w, int h)
{
    C3D_Tex* tex = &sObjImg[slot];

    if (sObjImgW[slot] == w && sObjImgH[slot] == h)
        return (uint32_t*)tex->data;
    if (sObjImgW[slot] != 0)
        C3D_TexDelete(tex);
    sObjImgW[slot] = sObjImgH[slot] = 0;
    if (!C3D_TexInit(tex, (u16)w, (u16)h, GPU_RGBA8))
    {
        LOG("sin memoria para la imagen de un sprite (%dx%d)", w, h);
        return NULL;
    }
    C3D_TexSetFilter(tex, GPU_NEAREST, GPU_NEAREST);
    /* Affine sprites look past the image: transparent there */
    tex->border = 0;
    C3D_TexSetWrap(tex, GPU_CLAMP_TO_BORDER, GPU_CLAMP_TO_BORDER);
    sObjImgW[slot] = (uint8_t)w;
    sObjImgH[slot] = (uint8_t)h;
    return (uint32_t*)tex->data;
}

/* Rectangle (x0, y0)-(x1, y1) in pixels, texture (u0, v0)-(u1, v1) */
static void PcQuad(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1)
{
    Vertex* v;

    if (sVertexCount + 4 > MAX_VERTICES)
        return;
    v = &sVertices[sVertexCount];
    v[0] = (Vertex){ x0, y0, u0, v0 };
    v[1] = (Vertex){ x1, y0, u1, v0 };
    v[2] = (Vertex){ x0, y1, u0, v1 };
    v[3] = (Vertex){ x1, y1, u1, v1 };
    C3D_DrawArrays(GPU_TRIANGLE_STRIP, sVertexCount, 4);
    sVertexCount += 4;
    sDrawCalls++;
}

/* The sprites' quads into the OBJ layer texture (frames the GPU draws the sprites of) */
static void PcDrawSprites(void)
{
    int n;

    C3D_RenderTargetClear(sObjTarget, C3D_CLEAR_COLOR, 0, 0);
    C3D_FrameDrawOn(sObjTarget);
    PcSetProjection(0);
    PcEnvTexture();
    PcBlendNone();
    /* Transparent texels leave what is below: the earlier (lower precedence) sprites */
    C3D_AlphaTest(true, GPU_GREATER, 0);
    for (n = 0; n < gPcObjDrawCount; n++)
    {
        const struct PcObjDraw* d = &gPcObjDraw[n];
        Vertex* v;

        if (sObjImgW[d->tex] == 0 || sVertexCount + 4 > MAX_VERTICES)
            continue;
        C3D_TexBind(0, &sObjImg[d->tex]);
        v = &sVertices[sVertexCount];
        v[0] = (Vertex){ d->x0, d->y0, d->u[0], d->v[0] };
        v[1] = (Vertex){ d->x1, d->y0, d->u[1], d->v[1] };
        v[2] = (Vertex){ d->x0, d->y1, d->u[2], d->v[2] };
        v[3] = (Vertex){ d->x1, d->y1, d->u[3], d->v[3] };
        C3D_DrawArrays(GPU_TRIANGLE_STRIP, sVertexCount, 4);
        sVertexCount += 4;
        sDrawCalls++;
    }
}

/* A rectangle of a layer texture, at the same place in the frame texture */
static void PcLayerQuad(int x0, int y0, int x1, int y1)
{
    PcQuad((float)x0, (float)y0, (float)x1, (float)y1, (float)x0 / TEX_W, 1.0f - (float)y0 / TEX_H,
        (float)x1 / TEX_W, 1.0f - (float)y1 / TEX_H);
}

/*
 * Lines y0-y1 of BG bg's map texture, columns x0-x1: frame column fx of line y shows map pixel
 * fx - x0 - margin + hofs of line y + vofs, with each line's own scroll, wrapping like the GBA
 * (the texture repeats). One rectangle per run of lines with the same scroll, all in one draw:
 * an h-blank effect that scrolls every line costs 160 rectangles, not 160 bands. The room's
 * clipped margins stay empty.
 */
static void PcMapQuads(int bg, int x0, int y0, int x1, int y1)
{
    const struct PcLineState* st = &gPcLineState[y0];
    int w = sBgMapW[bg], h = sBgMapH[bg];
    int start = sVertexCount, ys, ye;

    if (x0 < st->bdX0)
        x0 = st->bdX0;
    if (x1 > st->bdX1)
        x1 = st->bdX1;
    if (x0 >= x1 || w == 0)
        return;
    for (ys = y0; ys < y1; ys = ye)
    {
        const struct PcLineState* ls = &gPcLineState[ys];
        int mx, my;
        float u0, v0, u1, v1;
        Vertex* v;

        for (ye = ys + 1; ye < y1 && gPcLineState[ye].mapHofs[bg] == ls->mapHofs[bg] &&
            gPcLineState[ye].mapVofs[bg] == ls->mapVofs[bg]; ye++)
            ;
        if (sVertexCount + 6 > MAX_VERTICES)
            break;
        mx = (x0 - st->x0 - st->margin + ls->mapHofs[bg]) & (w - 1);
        my = (ys + ls->mapVofs[bg]) & (h - 1);
        u0 = (float)mx / w;
        v0 = 1.0f - (float)my / h;
        u1 = u0 + (float)(x1 - x0) / w;
        v1 = v0 - (float)(ye - ys) / h;
        v = &sVertices[sVertexCount];
        v[0] = (Vertex){ (float)x0, (float)ys, u0, v0 };
        v[1] = (Vertex){ (float)x1, (float)ys, u1, v0 };
        v[2] = (Vertex){ (float)x0, (float)ye, u0, v1 };
        v[3] = v[2];
        v[4] = v[1];
        v[5] = (Vertex){ (float)x1, (float)ye, u1, v1 };
        sVertexCount += 6;
    }
    if (sVertexCount == start)
        return;
    C3D_TexBind(0, &sBgMapTex[bg]);
    C3D_DrawArrays(GPU_TRIANGLES, start, sVertexCount - start);
    sDrawCalls++;
}

/* GBA color -> 0xAABBGGRR */
static u32 PcGbaToAbgr(uint16_t c)
{
    u32 r = c & 0x1F, g = (c >> 5) & 0x1F, b = (c >> 10) & 0x1F;

    r = (r << 3) | (r >> 2);
    g = (g << 3) | (g >> 2);
    b = (b << 3) | (b >> 2);
    return 0xFF000000 | (b << 16) | (g << 8) | r;
}

/* ---------------------------------------------------------------- Composition */

static int PcInRange(int value, int start, int end, int limit)
{
    /* As on the GBA: a right edge past the screen or before the left one means the screen edge */
    if (end > limit || start > end)
        end = limit;
    return value >= start && value < end;
}

/* Layers and effect allowed at a frame column of the band (bits 0-4 layers, bit 5 effects) */
static int PcWindowMask(const struct PcLineState* st, int fx)
{
    int wx = fx - st->x0 - st->margin;

    if (!(st->windows & 7))
        return 0x3F;
    /* The margins take the window state of the nearest screen edge */
    if (wx < 0)
        wx = 0;
    else if (wx >= GBA_SCREEN_W)
        wx = GBA_SCREEN_W - 1;
    if ((st->windows & 1) && st->win0In && PcInRange(wx, st->win0h >> 8, st->win0h & 0xFF, GBA_SCREEN_W))
        return st->winin & 0x3F;
    if ((st->windows & 2) && st->win1In && PcInRange(wx, st->win1h >> 8, st->win1h & 0xFF, GBA_SCREEN_W))
        return (st->winin >> 8) & 0x3F;
    return st->winout & 0x3F;
}

/* Sets how layer `layer` is drawn: the palette fade on its map, then its color effect, if the window lets it have one */
static void PcLayerEffect(const struct PcLineState* st, int layer, int mask, int fade)
{
    int effect = (st->bldcnt >> 6) & 3;

    PcBlendNone();
    PcEnvReset();
    if (fade & PC_FADE_ON)
        PcEnvFade(fade);
    if (!(mask & 0x20) || !((st->bldcnt >> layer) & 1))
        return;
    if (effect == 1 && (st->bldcnt >> 8) != 0)
        PcBlendAlpha(st->eva, st->evb);
    else if (effect == 2)
        PcEnvBrighten(st->evy);
    else if (effect == 3)
        PcEnvDarken(st->evy);
}

static uint16_t PcBackdropColor(const struct PcLineState* st, int mask)
{
    uint16_t c = st->backdrop;
    int effect = (st->bldcnt >> 6) & 3;
    int r = c & 0x1F, g = (c >> 5) & 0x1F, b = (c >> 10) & 0x1F;

    if (!(mask & 0x20) || !((st->bldcnt >> 5) & 1))
        return c;
    if (effect == 2)
    {
        r += ((31 - r) * st->evy) >> 4;
        g += ((31 - g) * st->evy) >> 4;
        b += ((31 - b) * st->evy) >> 4;
    }
    else if (effect == 3)
    {
        r -= (r * st->evy) >> 4;
        g -= (g * st->evy) >> 4;
        b -= (b * st->evy) >> 4;
    }
    return (uint16_t)(r | (g << 5) | (b << 10));
}

static void PcComposeSpan(const struct PcLineState* st, int objMask, int y0, int y1, int x0, int x1, int mask)
{
    int p, i;
    int bx0 = x0 > st->bdX0 ? x0 : st->bdX0;
    int bx1 = x1 < st->bdX1 ? x1 : st->bdX1;

    /* Backdrop */
    if (bx0 < bx1)
    {
        C3D_AlphaTest(false, GPU_ALWAYS, 0);
        PcBlendNone();
        PcEnvSolid(PcGbaToAbgr(PcBackdropColor(st, mask)));
        PcLayerQuad(bx0, y0, bx1, y1);
    }

    for (p = 3; p >= 0; p--)
    {
        for (i = 3; i >= 0; i--)
        {
            if (!((st->bgOn >> i) & 1) || st->bgPriority[i] != p || !((mask >> i) & 1))
                continue;
            C3D_AlphaTest(true, GPU_GREATER, 0);
            PcLayerEffect(st, i, mask, ((st->bgMap >> i) & 1) ? st->mapFade[i] : 0);
            if ((st->bgMap >> i) & 1)
                PcMapQuads(i, x0, y0, x1, y1);
            else
            {
                C3D_TexBind(0, &sBgTex[i]);
                PcLayerQuad(x0, y0, x1, y1);
            }
        }

        if (!st->objOn || !(mask & (1 << LAYER_OBJ)))
            continue;
        C3D_TexBind(0, &sObjTex);
        if ((objMask >> p) & 1)
        {
            C3D_AlphaTest(true, GPU_EQUAL, PC_OBJ_ALPHA(p, 0));
            PcLayerEffect(st, LAYER_OBJ, mask, 0);
            PcLayerQuad(x0, y0, x1, y1);
        }
        if ((objMask >> (4 + p)) & 1)
        {
            C3D_AlphaTest(true, GPU_EQUAL, PC_OBJ_ALPHA(p, 1));
            PcEnvTexture();
            if ((mask & 0x20) && (st->bldcnt >> 8) != 0)
                PcBlendAlpha(st->eva, st->evb);
            else
                PcBlendNone();
            PcLayerQuad(x0, y0, x1, y1);
        }
    }
}

/*
 * Lines a and b look the same to the compositor, the sprites present and the map scroll aside
 * (PcMapQuads follows each line's scroll)
 */
static int PcSameBand(const struct PcLineState* a, const struct PcLineState* b)
{
    const uint32_t* pa = (const uint32_t*)a;
    const uint32_t* pb = (const uint32_t*)b;
    const unsigned scroll0 = offsetof(struct PcLineState, mapHofs) / 4;
    const unsigned scroll1 = offsetof(struct PcLineState, bgMap) / 4;
    unsigned i;

    _Static_assert(offsetof(struct PcLineState, mapHofs) % 4 == 0 &&
        offsetof(struct PcLineState, bgMap) % 4 == 0, "PcSameBand skips whole words");
    /* objPrioMask is the 4th byte of the first word (little endian) */
    if ((pa[0] ^ pb[0]) & 0x00FFFFFF)
        return 0;
    for (i = 1; i < sizeof(*a) / 4; i++)
    {
        if (i == scroll0)
            i = scroll1;
        if (pa[i] != pb[i])
            return 0;
    }
    return 1;
}

static void PcComposeBand(int y0, int y1)
{
    const struct PcLineState* st = &gPcLineState[y0];
    int objMask = 0;
    int y, x, start, mask;

    if (st->forcedBlank)
    {
        C3D_AlphaTest(false, GPU_ALWAYS, 0);
        PcBlendNone();
        PcEnvSolid(0xFFFFFFFF);
        PcLayerQuad(st->x0, y0, st->x1, y1);
        return;
    }

    for (y = y0; y < y1; y++)
        objMask |= gPcLineState[y].objPrioMask;

    /* Spans of columns with the same window state */
    start = st->x0;
    mask = PcWindowMask(st, start);
    for (x = st->x0 + 1; x <= st->x1; x++)
    {
        int m = x < st->x1 ? PcWindowMask(st, x) : -1;

        if (m == mask)
            continue;
        PcComposeSpan(st, objMask, y0, y1, start, x, mask);
        start = x;
        mask = m;
    }
}

/* BGs some line of the frame showed: only those are tiled */
static int sBgUsed;

static void PcFlushLayers(void)
{
    int i;

    const u32 dim = GX_BUFFER_DIM(TEX_W, GBA_SCREEN_H);
    const u32 flags16 = GX_TRANSFER_FLIP_VERT(0) | GX_TRANSFER_OUT_TILED(1) | GX_TRANSFER_RAW_COPY(0) |
        GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGB5A1) | GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB5A1) |
        GX_TRANSFER_SCALING(GX_TRANSFER_SCALE_NO);
    const u32 flags32 = GX_TRANSFER_FLIP_VERT(0) | GX_TRANSFER_OUT_TILED(1) | GX_TRANSFER_RAW_COPY(0) |
        GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) | GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGBA8) |
        GX_TRANSFER_SCALING(GX_TRANSFER_SCALE_NO);

    /*
     * Queued before the frame's drawing: the transfers run first, in order. No flush here: the
     * queue only runs at C3D_FrameEnd, which flushes the whole linear heap first (the layers,
     * the vertices, the menu texture)
     */
    for (i = 0; i < 4; i++)
    {
        if (!(sBgUsed >> i & 1))
            continue;
        GX_DisplayTransfer((u32*)sBgLinear[gPcLayerBuffer][i], dim, (u32*)sBgTex[i].data, dim, flags16);
    }
    if (!gPcObjGpu)
        GX_DisplayTransfer(sObjLinear[gPcLayerBuffer], dim, (u32*)sObjTex.data, dim, flags32);
}

void PcGpuFrameStart(void)
{
    if (sInFrame)
        return;
    /* Waits for the GPU to finish the last frame: the CPU is about to write the layers */
    C3D_FrameBegin(0);
    sInFrame = 1;
    sVertexCount = 0;
    sDrawCalls = 0;
}

/* Draws the frame texture (w columns) on the top screen, enlarged by `scale` */
static void PcDrawFrameOnScreen(C3D_Tex* tex, int w, float scale, int filter, u32 modulate)
{
    float dw = w * scale, dh = GBA_SCREEN_H * scale;
    float left = (TOP_W - dw) / 2.0f, top = (TOP_H - dh) / 2.0f;

    C3D_TexSetFilter(tex, filter ? GPU_LINEAR : GPU_NEAREST, filter ? GPU_LINEAR : GPU_NEAREST);
    C3D_TexBind(0, tex);
    C3D_AlphaTest(tex == &sMenuTex, GPU_GREATER, 0);
    PcBlendNone();
    if (modulate != 0xFFFFFFFF)
    {
        C3D_TexEnv* env;

        PcEnvReset();
        env = C3D_GetTexEnv(0);
        C3D_TexEnvSrc(env, C3D_RGB, GPU_TEXTURE0, GPU_CONSTANT, 0);
        C3D_TexEnvFunc(env, C3D_RGB, GPU_MODULATE);
        C3D_TexEnvColor(env, modulate);
    }
    else
        PcEnvTexture();
    PcQuad(left, top, left + dw, top + dh, 0.0f, 1.0f, (float)w / TEX_W, 1.0f - (float)GBA_SCREEN_H / TEX_H);
}

/* Halves the frame (w columns) BLUR_STEPS times: each texel the average of 2 x 2 of the step before */
static void PcBlurFrame(int w)
{
    C3D_Tex* src = &sFrameTex;
    int i, sw = w, sh = GBA_SCREEN_H;

    C3D_AlphaTest(false, GPU_ALWAYS, 0);
    PcBlendNone();
    PcEnvTexture();
    for (i = 0; i < BLUR_STEPS; i++)
    {
        C3D_Tex* dst = &sBlurTex[i];

        C3D_TexSetFilter(src, GPU_LINEAR, GPU_LINEAR);
        C3D_TexBind(0, src);
        C3D_RenderTargetClear(sBlurTarget[i], C3D_CLEAR_ALL, 0x000000FF, 0);
        C3D_FrameDrawOn(sBlurTarget[i]);
        PcSetProjectionTex(0, dst->width, dst->height);
        PcQuad(0.0f, 0.0f, (float)((sw + 1) / 2), (float)(sh / 2), 0.0f, 1.0f, (float)sw / src->width,
            1.0f - (float)sh / src->height);
        sw = (sw + 1) / 2;
        sh /= 2;
        src = dst;
    }
    sBlurW = w;
}

/* The blurred frame, darkened, where the frame goes on the top screen */
static void PcDrawBlurOnTop(float scale)
{
    C3D_Tex* tex = &sBlurTex[BLUR_STEPS - 1];
    int w = sBlurW, bw = w, bh = GBA_SCREEN_H, i;
    float dw = w * scale, dh = GBA_SCREEN_H * scale;
    float left = (TOP_W - dw) / 2.0f, top = (TOP_H - dh) / 2.0f;
    C3D_TexEnv* env;

    if (w == 0)
        return;
    for (i = 0; i < BLUR_STEPS; i++)
    {
        bw = (bw + 1) / 2;
        bh /= 2;
    }
    C3D_TexBind(0, tex);
    C3D_AlphaTest(false, GPU_ALWAYS, 0);
    PcBlendNone();
    PcEnvReset();
    env = C3D_GetTexEnv(0);
    C3D_TexEnvSrc(env, C3D_RGB, GPU_TEXTURE0, GPU_CONSTANT, 0);
    C3D_TexEnvFunc(env, C3D_RGB, GPU_MODULATE);
    C3D_TexEnvColor(env, 0xFF888888);
    /* Half a texel in from the edges: the enlarged picture never reaches past them */
    PcQuad(left, top, left + dw, top + dh, 0.5f / tex->width, 1.0f - 0.5f / tex->height,
        (bw - 0.5f) / tex->width, 1.0f - (bh - 0.5f) / tex->height);
}

/* A solid rectangle on the current target */
static void PcSolidRect(float x0, float y0, float x1, float y1, u32 color)
{
    PcEnvSolid(color);
    PcQuad(x0, y0, x1, y1, 0.0f, 0.0f, 0.0f, 0.0f);
}

/* The frame texture's middle GBA_SCREEN_W columns (of w) on the bottom screen: enlarged to its
   width (`fit`, with the picture filter), or 1:1 in a frame */
static void PcDrawFrameOnBottom(int w, int fit, int filter)
{
    int sx = w > GBA_SCREEN_W ? (w - GBA_SCREEN_W) / 2 : 0, sw = w > GBA_SCREEN_W ? GBA_SCREEN_W : w;
    float dw = fit ? (float)BOTTOM_W : (float)sw, dh = GBA_SCREEN_H * dw / sw;
    float left = (BOTTOM_W - dw) / 2.0f, top = (BOTTOM_H - dh) / 2.0f;

    if (!fit)
    {
        /* The interface's colors: a dark background, a gold frame around the picture */
        C3D_AlphaTest(false, GPU_ALWAYS, 0);
        PcBlendNone();
        PcSolidRect(0.0f, 0.0f, BOTTOM_W, BOTTOM_H, 0xFF301408);
        PcSolidRect(left - 4, top - 4, left + dw + 4, top + dh + 4, 0xFFD0A050);
        PcSolidRect(left - 2, top - 2, left + dw + 2, top + dh + 2, 0xFF200C04);
        filter = 0;
    }
    C3D_TexSetFilter(&sFrameTex, filter ? GPU_LINEAR : GPU_NEAREST, filter ? GPU_LINEAR : GPU_NEAREST);
    C3D_TexBind(0, &sFrameTex);
    C3D_AlphaTest(false, GPU_ALWAYS, 0);
    PcBlendNone();
    PcEnvTexture();
    PcQuad(left, top, left + dw, top + dh, (float)sx / TEX_W, 1.0f, (float)(sx + sw) / TEX_W,
        1.0f - (float)GBA_SCREEN_H / TEX_H);
}

void PcGpuSetGameScreen(int where, int blurCapture)
{
    sGameOnBottom = where;
    sBlurCapture = blurCapture;
}

/* What the next frame draws on the bottom screen */
static int sBottomPending;
static struct PcBottomView sBottomView;

uint16_t* PcGpuBottomUi(void)
{
    /* The GPU must be done with the texture */
    PcGpuFrameStart();
    return (uint16_t*)sBottomUiTex.data;
}

uint16_t* PcGpuBottomMap(void)
{
    PcGpuFrameStart();
    return (uint16_t*)sBottomMapTex.data;
}

void PcGpuBottomFlush(int ui, int map)
{
    if (ui)
        C3D_TexFlush(&sBottomUiTex);
    if (map)
        C3D_TexFlush(&sBottomMapTex);
}

uint16_t* PcGpuPauseMap(void)
{
    PcGpuFrameStart();
    return (uint16_t*)sPauseMapTex.data;
}

uint16_t* PcGpuPauseGrid(void)
{
    PcGpuFrameStart();
    return (uint16_t*)sPauseGridTex.data;
}

uint32_t* PcGpuPauseUi(void)
{
    PcGpuFrameStart();
    return (uint32_t*)sMenuTex.data;
}

void PcGpuPauseFlush(int map, int grid, int ui)
{
    if (map)
        C3D_TexFlush(&sPauseMapTex);
    if (grid)
        C3D_TexFlush(&sPauseGridTex);
    if (ui)
        C3D_TexFlush(&sMenuTex);
}

void PcGpuSetBottom(const struct PcBottomView* view)
{
    sBottomView = *view;
    sBottomPending = 1;
}

/* A part of a bottom screen texture (from texel (tx, ty), `zoom` times bigger) at a place on the screen */
static void PcBottomQuad(C3D_Tex* tex, float x0, float y0, float x1, float y1, float tx, float ty, int zoom)
{
    PcQuad(x0, y0, x1, y1, tx / tex->width, 1.0f - ty / tex->height, (tx + (x1 - x0) / zoom) / tex->width,
        1.0f - (ty + (y1 - y0) / zoom) / tex->height);
}

/* The pause screen: the grid everywhere, the map on it, the frame over both */
static void PcDrawPause(const struct PcBottomView* v)
{
    float z = v->pauseZoom, x = -v->pauseX * z, y = -v->pauseY * z;
    /* From a cell far to the left and up, so the texture's coordinates stay positive */
    float u = (v->pauseX + 1024.0f) / 8.0f, t = -(v->pauseY + 1024.0f) / 8.0f;

    C3D_TexBind(0, &sPauseGridTex);
    PcQuad(0.0f, 0.0f, BOTTOM_W, BOTTOM_H, u, 1.0f + t, u + BOTTOM_W / z / 8.0f, 1.0f + t - BOTTOM_H / z / 8.0f);
    C3D_AlphaTest(true, GPU_GREATER, 0);
    C3D_TexBind(0, &sPauseMapTex);
    PcQuad(x, y, x + PAUSE_MAP_TEX_W * z, y + PAUSE_MAP_TEX_W * z, 0.0f, 1.0f, 1.0f, 0.0f);
    C3D_AlphaTest(false, GPU_ALWAYS, 0);

    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_ONE, GPU_ZERO);
    C3D_TexSetFilter(&sMenuTex, GPU_NEAREST, GPU_NEAREST);
    C3D_TexBind(0, &sMenuTex);
    PcBottomQuad(&sMenuTex, 0, 0, BOTTOM_W, BOTTOM_H, 0, 0, 1);
    if (v->pauseFade != 0)
    {
        int evy = v->pauseFade < 0 ? -v->pauseFade : v->pauseFade;

        PcBlendAlpha(evy, 16 - evy);
        PcEnvSolid(v->pauseFade < 0 ? 0xFF000000 : 0xFFFFFFFF);
        PcQuad(0.0f, 0.0f, BOTTOM_W, BOTTOM_H, 0.0f, 0.0f, 0.0f, 0.0f);
        PcEnvTexture();
    }
    PcBlendNone();
}

static void PcDrawBottom(void)
{
    const struct PcBottomView* v = &sBottomView;

    if (!sBottomPending)
        return;
    sBottomPending = 0;

    C3D_RenderTargetClear(sBottom, C3D_CLEAR_ALL, 0x000000FF, 0);
    C3D_FrameDrawOn(sBottom);
    if (!v->show)
        return;
    PcSetProjection(2);
    C3D_AlphaTest(false, GPU_ALWAYS, 0);
    PcBlendNone();
    PcEnvTexture();

    if (v->pause)
    {
        PcDrawPause(v);
        return;
    }

    C3D_TexBind(0, &sBottomMapTex);
    PcBottomQuad(&sBottomMapTex, v->viewX, v->viewY, v->viewX + v->viewW, v->viewY + v->viewH, v->mapX, v->mapY,
        v->zoom);

    /* Samus, then the interface, with a window for the map */
    C3D_AlphaTest(true, GPU_GREATER, 0);
    C3D_TexBind(0, &sBottomUiTex);
    if (v->iconW > 0)
        PcBottomQuad(&sBottomUiTex, v->iconX, v->iconY, v->iconX + v->iconW * v->zoom, v->iconY + v->iconH * v->zoom,
            v->iconTexX, v->iconTexY, v->zoom);
    PcBottomQuad(&sBottomUiTex, 0, 0, BOTTOM_W, BOTTOM_H, 0, 0, 1);
    C3D_AlphaTest(false, GPU_ALWAYS, 0);
}

/* Composes the frame the PPU left in the layers and shows it */
void PcGpuCompose(int w, float scale, int filter)
{
    int y0, y;

    PcGpuFrameStart();
    sBgUsed = 0;
    for (y = 0; y < GBA_SCREEN_H; y++)
        sBgUsed |= gPcLineState[y].bgOn & ~gPcLineState[y].bgMap;
    PcFlushLayers();
    if (gPcObjGpu)
        PcDrawSprites();

    C3D_RenderTargetClear(sFrameTarget, C3D_CLEAR_ALL, 0x000000FF, 0);
    C3D_FrameDrawOn(sFrameTarget);
    PcSetProjection(0);
    for (y0 = 0; y0 < GBA_SCREEN_H; y0 = y)
    {
        for (y = y0 + 1; y < GBA_SCREEN_H && PcSameBand(&gPcLineState[y0], &gPcLineState[y]); y++)
            ;
        PcComposeBand(y0, y);
    }
    sLastW = w;

    if (sGameOnBottom == PC_GAME_BOTTOM_VIEW)
    {
        C3D_RenderTargetClear(sTop, C3D_CLEAR_ALL, 0x000000FF, 0);
        C3D_FrameDrawOn(sTop);
        PcSetProjection(1);
        PcDrawBlurOnTop(scale);
        PcDrawBottom();
    }
    else if (sGameOnBottom)
    {
        /* The top keeps the last gameplay frame, blurred and darkened; the game is below, 1:1 */
        C3D_RenderTargetClear(sTop, C3D_CLEAR_ALL, 0x000000FF, 0);
        C3D_FrameDrawOn(sTop);
        PcSetProjection(1);
        PcDrawBlurOnTop(scale);
        C3D_RenderTargetClear(sBottom, C3D_CLEAR_ALL, 0x000000FF, 0);
        C3D_FrameDrawOn(sBottom);
        PcSetProjection(2);
        PcDrawFrameOnBottom(w, sGameOnBottom == PC_GAME_BOTTOM_FIT, filter);
        /* The interface comes back once the game leaves */
        sBottomPending = 1;
    }
    else
    {
        if (sBlurCapture)
            PcBlurFrame(w);
        C3D_RenderTargetClear(sTop, C3D_CLEAR_ALL, 0x000000FF, 0);
        C3D_FrameDrawOn(sTop);
        PcSetProjection(1);
        PcDrawFrameOnScreen(&sFrameTex, w, scale, filter, 0xFFFFFFFF);
        PcDrawBottom();
    }

    C3D_FrameEnd(0);
    sInFrame = 0;
    /* The next frame goes into the other set */
    gPcLayerBuffer ^= 1;
}

/*
 * Options menu: the last frame blurred on the top screen, the menu on the bottom one. `menu` is
 * ABGR8888, 320 x 240, alpha 0 where the menu draws nothing; its rows y0 to y1 - 1 changed since
 * the last call.
 */
void PcGpuShowMenu(const uint32_t* menu, int y0, int y1, float scale, int filter)
{
    uint32_t* tex = (uint32_t*)sMenuTex.data;
    int x, y;

    /* The GPU must be done with the texture */
    PcGpuFrameStart();
    /* Into the menu texture, in the GPU's tiled layout (8x8 blocks of 64 texels, Z-ordered) */
    for (y = y0; y < y1; y++)
    {
        for (x = 0; x < BOTTOM_W; x++)
        {
            uint32_t c = menu[y * BOTTOM_W + x];
            uint32_t index = (uint32_t)((y >> 3) * (TEX_W / 8) * 64 + (x >> 3) * 64 +
                ((x & 1) | ((x & 2) << 1) | ((x & 4) << 2)) + (((y & 1) << 1) | ((y & 2) << 2) | ((y & 4) << 3)));

            /* 0xAABBGGRR -> 0xRRGGBBAA */
            tex[index] = ((c & 0xFF) << 24) | (((c >> 8) & 0xFF) << 16) | (((c >> 16) & 0xFF) << 8) | (c >> 24);
        }
    }

    if (y1 > y0)
        C3D_TexFlush(&sMenuTex);

    /* The top: the frame the menu opened over, blurred and darkened; the menu on the bottom, over
       that frame darkened */
    if (!sGameOnBottom)
        PcBlurFrame(sLastW);
    C3D_RenderTargetClear(sTop, C3D_CLEAR_ALL, 0x000000FF, 0);
    C3D_FrameDrawOn(sTop);
    PcSetProjection(1);
    PcDrawBlurOnTop(scale);
    C3D_RenderTargetClear(sBottom, C3D_CLEAR_ALL, 0x000000FF, 0);
    C3D_FrameDrawOn(sBottom);
    PcSetProjection(2);
    PcDrawFrameOnBottom(sLastW, sGameOnBottom != PC_GAME_BOTTOM_1X && sGameOnBottom != PC_GAME_BOTTOM_VIEW, filter);
    C3D_AlphaTest(false, GPU_ALWAYS, 0);
    PcBlendAlpha(8, 8);
    PcSolidRect(0.0f, 0.0f, BOTTOM_W, BOTTOM_H, 0xFF000000);
    /* The menu, 1:1 */
    C3D_TexSetFilter(&sMenuTex, GPU_NEAREST, GPU_NEAREST);
    C3D_TexBind(0, &sMenuTex);
    C3D_AlphaTest(true, GPU_GREATER, 0);
    PcBlendNone();
    PcEnvTexture();
    PcQuad(0.0f, 0.0f, BOTTOM_W, BOTTOM_H, 0.0f, 1.0f, (float)BOTTOM_W / TEX_W, 1.0f - (float)BOTTOM_H / TEX_H);
    sBottomPending = 1;
    C3D_FrameEnd(0);
    sInFrame = 0;
}

int PcGpuDrawCalls(void)
{
    return sDrawCalls;
}

/*
 * Cache flushes go straight to the kernel. GSPGPU_FlushDataCache asks the GSP service, on the
 * system core, to make the same kernel call: a round trip to the other core each time (about
 * 0.6 ms for the whole linear heap on an Old 3DS, measured in emerald-3ds), and citro3d makes one
 * every frame. Linked with --wrap (Makefile); if the kernel refuses, the service is used.
 */
Result __real_GSPGPU_FlushDataCache(const void* adr, u32 size);
static int sFlushRefused;

Result __wrap_GSPGPU_FlushDataCache(const void* adr, u32 size)
{
    Result rc;

    if (!sFlushRefused)
    {
        rc = svcFlushProcessDataCache(CUR_PROCESS_HANDLE, (u32)adr, size);
        if (R_SUCCEEDED(rc))
            return rc;
        sFlushRefused = 1;
        LOG("svcFlushProcessDataCache rechazado (0x%08lx): se usa el servicio GSP", (unsigned long)rc);
    }
    return __real_GSPGPU_FlushDataCache(adr, size);
}

void PcGpuReadFrame(uint32_t* out, int w)
{
    /* The CPU reads VRAM directly; texels are 0xRRGGBBAA */
    const volatile uint32_t* tex = (const volatile uint32_t*)sFrameTex.data;
    int x, y;

    for (y = 0; y < GBA_SCREEN_H; y++)
    {
        for (x = 0; x < w; x++)
        {
            uint32_t c = tex[gPcTexRow[y] + gPcTexCol[x]];

            out[y * w + x] = 0xFF000000 | ((c >> 8) & 0xFF) << 16 | ((c >> 16) & 0xFF) << 8 | (c >> 24);
        }
    }
}
