/*
 * Headless host: no window, used for automated testing.
 *
 * Environment variables:
 *   MZM_FRAMES=N           quit after N frames (default 600)
 *   MZM_SHOTS=a,b,c        save build/shots/frame_XXXXX.bmp at those frames
 *   MZM_INPUT=f:keys,...   from frame f hold keys (letters A B S=start E=select U D L R l r), e.g. 300:S,310:
 *   MZM_WAV=path           record the audio output to a 48 kHz stereo WAV file
 *   MZM_OUTPUT=WxH         simulate a window or screen of that size (automatic widescreen)
 */
#ifdef PC_NO_SDL
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pc_platform.h"

static uint32_t sFrame;
static uint32_t sMaxFrames = 600;
static uint16_t sKeys;
static FILE* sWav;
static uint32_t sWavBytes;

static void PcWriteWavHeader(void)
{
    uint8_t h[44] = { 'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ',
                      16, 0, 0, 0, 1, 0, 2, 0 };
    uint32_t value;

    value = 36 + sWavBytes;  memcpy(&h[4], &value, 4);
    value = 48000;           memcpy(&h[24], &value, 4);
    value = 48000 * 4;       memcpy(&h[28], &value, 4);
    h[32] = 4;
    h[34] = 16;
    memcpy(&h[36], "data", 4);
    memcpy(&h[40], &sWavBytes, 4);

    fseek(sWav, 0, SEEK_SET);
    fwrite(h, 1, sizeof(h), sWav);
    fseek(sWav, 0, SEEK_END);
}

void PcHostQueueAudio(const int16_t* samples, int frames)
{
    if (sWav == NULL)
        return;
    fwrite(samples, 4, frames, sWav);
    sWavBytes += frames * 4;
}

static int PcFrameInList(const char* list, uint32_t frame)
{
    const char* p = list;

    while (p != NULL && *p)
    {
        if ((uint32_t)strtoul(p, NULL, 10) == frame)
            return 1;
        p = strchr(p, ',');
        if (p)
            p++;
    }
    return 0;
}

static uint16_t PcParseKeys(const char* s)
{
    uint16_t keys = 0;

    for (; *s && *s != ','; s++)
    {
        switch (*s)
        {
            case 'A': keys |= PC_KEY_A; break;
            case 'B': keys |= PC_KEY_B; break;
            case 'S': keys |= PC_KEY_START; break;
            case 'E': keys |= PC_KEY_SELECT; break;
            case 'U': keys |= PC_KEY_UP; break;
            case 'D': keys |= PC_KEY_DOWN; break;
            case 'L': keys |= PC_KEY_LEFT; break;
            case 'R': keys |= PC_KEY_RIGHT; break;
            case 'l': keys |= PC_KEY_L; break;
            case 'r': keys |= PC_KEY_R; break;
        }
    }
    return keys;
}

static void PcUpdateScriptedInput(void)
{
    const char* p = getenv("MZM_INPUT");

    while (p != NULL && *p)
    {
        uint32_t frame = (uint32_t)strtoul(p, NULL, 10);
        const char* colon = strchr(p, ':');

        if (colon == NULL)
            break;
        if (frame == sFrame)
            sKeys = PcParseKeys(colon + 1);

        p = strchr(colon, ',');
        if (p)
            p++;
    }
}

static void PcWriteBmp(const char* path, const uint32_t* frame, int w, int h)
{
    FILE* f = fopen(path, "wb");
    uint8_t header[54] = { 0 };
    uint32_t rowSize = (w * 3 + 3) & ~3u;
    uint32_t dataSize = rowSize * h;
    uint32_t fileSize = 54 + dataSize;
    int x, y;

    if (f == NULL)
        return;

    header[0] = 'B'; header[1] = 'M';
    memcpy(&header[2], &fileSize, 4);
    header[10] = 54;
    header[14] = 40;
    *(int32_t*)&header[18] = w;
    *(int32_t*)&header[22] = h;
    header[26] = 1;
    header[28] = 24;
    memcpy(&header[34], &dataSize, 4);
    fwrite(header, 1, 54, f);

    for (y = h - 1; y >= 0; y--)
    {
        static const uint8_t pad[3];

        for (x = 0; x < w; x++)
        {
            uint32_t c = frame[y * w + x];
            uint8_t bgr[3] = { (c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF };
            fwrite(bgr, 1, 3, f);
        }
        fwrite(pad, 1, rowSize - w * 3, f);
    }
    fclose(f);
}

const char* PcHostBaseDir(void)
{
    return "";
}

void PcHostApplyConfig(void)
{
}

void PcHostRequestQuit(void)
{
    sMaxFrames = 0;
}

void PcHostInputName(int device, int code, char* name, size_t size)
{
    /* No SDL here: the defaults by number, enough for the test screenshots */
    static const struct { int code; const char* name; } keys[] = {
        { 4, "A" }, { 22, "S" }, { 27, "X" }, { 29, "Z" }, { 40, "RETURN" }, { 42, "BACKSPACE" },
        { 79, "RIGHT" }, { 80, "LEFT" }, { 81, "DOWN" }, { 82, "UP" },
    };
    static const char* const buttons[] = {
        "A", "B", "X", "Y", "BACK", "GUIDE", "START", "LS", "RS", "LB", "RB", "D-ARR", "D-ABA", "D-IZQ", "D-DER",
    };
    size_t i;

    snprintf(name, size, "%d", code);
    if (device == PC_INPUT_KEYBOARD)
    {
        for (i = 0; i < sizeof(keys) / sizeof(keys[0]); i++)
            if (keys[i].code == code)
                snprintf(name, size, "%s", keys[i].name);
    }
    else if (code >= 0 && code < (int)(sizeof(buttons) / sizeof(buttons[0])))
    {
        snprintf(name, size, "%s", buttons[code]);
    }
}

int PcHostSystemLanguage(void)
{
    /* Tests always start in English */
    return 1;
}

int PcHostResolutionCount(void)
{
    return 3;
}

void PcHostGetResolution(int index, int* w, int* h)
{
    static const int sizes[3][2] = { { 1280, 720 }, { 1920, 1080 }, { 2560, 1440 } };

    *w = sizes[index][0];
    *h = sizes[index][1];
}

/*
 * Test outputs for the display options, on the frames listed in MZM_SHOTS:
 *   MZM_SHOT_FILTER=n  also writes the frame through filter n (scaled 4x),
 *                      with MZM_SHOT_COLOR=1 for the GBA color correction
 *   MZM_SHOT_MENU=keys also writes the options menu over the frame, after the given menu keys
 *                      (U, D, L, R, A = accept, B = back)
 */
static void PcWriteTestShots(const uint32_t* frame)
{
    static uint32_t sBuffer[PC_MAX_SCREEN_W * 4 * GBA_SCREEN_H * 4];
    char path[96];

    if (getenv("MZM_SHOT_FILTER"))
    {
        int filter = atoi(getenv("MZM_SHOT_FILTER"));
        int scale = filter == PC_FILTER_NONE ? 1 : 4;
        int color = getenv("MZM_SHOT_COLOR") != NULL && atoi(getenv("MZM_SHOT_COLOR"));

        PcFilterApply(frame, gPcScreenW, GBA_SCREEN_H, scale, filter, color, sBuffer);
        sprintf(path, "build/shots/frame_%05u_filter.bmp", sFrame);
        PcWriteBmp(path, sBuffer, gPcScreenW * scale, GBA_SCREEN_H * scale);
    }

    if (getenv("MZM_SHOT_MENU"))
    {
        const char* keys = getenv("MZM_SHOT_MENU");
        int baseW = gPcScreenW;
        int x, y;

        PcMenuOpen();
        for (; *keys; keys++)
        {
            switch (*keys)
            {
                case 'U': PcMenuInput(PC_MENU_UP); break;
                case 'D': PcMenuInput(PC_MENU_DOWN); break;
                case 'L': PcMenuInput(PC_MENU_LEFT); break;
                case 'R': PcMenuInput(PC_MENU_RIGHT); break;
                case 'A': PcMenuInput(PC_MENU_ACCEPT); break;
                case 'B': PcMenuInput(PC_MENU_BACK); break;
            }
        }

        /* The width may have changed: center the old frame like the SDL host does */
        for (y = 0; y < GBA_SCREEN_H; y++)
        {
            for (x = 0; x < gPcScreenW; x++)
            {
                int srcX = x - (gPcScreenW - baseW) / 2;

                sBuffer[y * gPcScreenW + x] = srcX >= 0 && srcX < baseW ? frame[y * baseW + srcX] : 0xFF000000;
            }
        }
        PcMenuDraw(sBuffer);
        sprintf(path, "build/shots/frame_%05u_menu.bmp", sFrame);
        PcWriteBmp(path, sBuffer, gPcScreenW, GBA_SCREEN_H);
        if (PcMenuIsOpen())
            PcMenuInput(PC_MENU_BACK);
    }
}

int PcHostInit(void)
{
    const char* frames = getenv("MZM_FRAMES");
    const char* output = getenv("MZM_OUTPUT");

    if (frames)
        sMaxFrames = (uint32_t)strtoul(frames, NULL, 10);
    if (output)
    {
        int w = 0, h = 0;

        if (sscanf(output, "%dx%d", &w, &h) == 2)
            PcWideSetOutputSize(w, h);
        else
            fprintf(stderr, "headless: MZM_OUTPUT must be WxH, got %s\n", output);
    }
    if (getenv("MZM_WAV"))
    {
        sWav = fopen(getenv("MZM_WAV"), "wb");
        if (sWav)
            PcWriteWavHeader();
    }
    if (system("mkdir -p build/shots") != 0)
        fprintf(stderr, "headless: could not create build/shots\n");
    return 1;
}

uint16_t PcHostPresent(const uint32_t* frame)
{
    const char* shots = getenv("MZM_SHOTS");

    if (shots && PcFrameInList(shots, sFrame))
    {
        char path[64];
        sprintf(path, "build/shots/frame_%05u.bmp", sFrame);
        PcWriteBmp(path, frame, gPcScreenW, GBA_SCREEN_H);
        PcWriteTestShots(frame);
    }

    if (getenv("MZM_DUMP") && PcFrameInList(getenv("MZM_DUMP"), sFrame))
    {
        int i;
        fprintf(stderr, "frame %u DISPCNT=%04x BLDCNT=%04x WININ=%04x WINOUT=%04x MOSAIC=%04x BLDALPHA=%04x\n", sFrame,
            PcIoRead16(IO_DISPCNT), PcIoRead16(IO_BLDCNT), PcIoRead16(IO_WININ), PcIoRead16(IO_WINOUT), PcIoRead16(IO_MOSAIC), PcIoRead16(IO_BLDALPHA));
        for (i = 0; i < 4; i++)
        {
            uint16_t cnt = PcIoRead16(IO_BG0CNT + i * 2);
            fprintf(stderr, "  BG%d CNT=%04x prio=%d char=%x screen=%x 8bpp=%d size=%d ofs=(%d,%d)\n", i, cnt,
                cnt & 3, ((cnt >> 2) & 3) * 0x4000, ((cnt >> 8) & 0x1F) * 0x800, (cnt >> 7) & 1, cnt >> 14,
                PcIoRead16(IO_BG0HOFS + i * 4), PcIoRead16(IO_BG0VOFS + i * 4));
        }
        if (getenv("MZM_DUMP_VRAM"))
        {
            FILE* f = fopen("build/vram.bin", "wb");
            if (f)
            {
                fwrite(gPcVram, 1, PC_VRAM_SIZE, f);
                fclose(f);
            }
            f = fopen("build/oam.bin", "wb");
            if (f)
            {
                fwrite(gPcOam, 1, PC_OAM_SIZE, f);
                fclose(f);
            }
        }
    }

    /*
     * A menu opened by the game (options screen): apply the menu keys of MZM_GAMEMENU_KEYS
     * (U, D, L, R), record it, then close it
     */
    if (PcMenuIsOpen())
    {
        static uint32_t sMenuShot[PC_MAX_SCREEN_W * GBA_SCREEN_H];
        const char* keys = getenv("MZM_GAMEMENU_KEYS");
        char path[64];

        for (; keys != NULL && *keys; keys++)
        {
            if (*keys == 'A') PcMenuInput(PC_MENU_ACCEPT);
            if (*keys == 'U') PcMenuInput(PC_MENU_UP);
            if (*keys == 'D') PcMenuInput(PC_MENU_DOWN);
            if (*keys == 'L') PcMenuInput(PC_MENU_LEFT);
            if (*keys == 'R') PcMenuInput(PC_MENU_RIGHT);
        }

        memcpy(sMenuShot, frame, (size_t)gPcScreenW * GBA_SCREEN_H * sizeof(uint32_t));
        PcMenuDraw(sMenuShot);
        sprintf(path, "build/shots/frame_%05u_gamemenu.bmp", sFrame);
        PcWriteBmp(path, sMenuShot, gPcScreenW, GBA_SCREEN_H);
        PcMenuInput(PC_MENU_BACK);
    }

    sFrame++;
    PcUpdateScriptedInput();
    return sKeys;
}

int PcHostShouldQuit(void)
{
    return sFrame >= sMaxFrames;
}

void PcHostShutdown(void)
{
    printf("headless: ran %u frames\n", sFrame);
    if (sWav)
    {
        PcWriteWavHeader();
        fclose(sWav);
    }
}
#endif /* PC_NO_SDL */
