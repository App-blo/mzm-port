/*
 * Headless host: no window, used for automated testing.
 *
 * Environment variables:
 *   MZM_FRAMES=N           quit after N frames (default 600)
 *   MZM_SHOTS=a,b,c        save build/shots/frame_XXXXX.bmp at those frames
 *   MZM_INPUT=f:keys,...   from frame f hold keys (letters A B S=start E=select U D L R l r), e.g. 300:S,310:
 *   MZM_WAV=path           record the audio output to a 48 kHz stereo WAV file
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

static void PcWriteBmp(const char* path, const uint32_t* frame)
{
    FILE* f = fopen(path, "wb");
    uint8_t header[54] = { 0 };
    uint32_t rowSize = (gPcScreenW * 3 + 3) & ~3u;
    uint32_t dataSize = rowSize * GBA_SCREEN_H;
    uint32_t fileSize = 54 + dataSize;
    int x, y;

    if (f == NULL)
        return;

    header[0] = 'B'; header[1] = 'M';
    memcpy(&header[2], &fileSize, 4);
    header[10] = 54;
    header[14] = 40;
    *(int32_t*)&header[18] = gPcScreenW;
    *(int32_t*)&header[22] = GBA_SCREEN_H;
    header[26] = 1;
    header[28] = 24;
    memcpy(&header[34], &dataSize, 4);
    fwrite(header, 1, 54, f);

    for (y = GBA_SCREEN_H - 1; y >= 0; y--)
    {
        static const uint8_t pad[3];

        for (x = 0; x < gPcScreenW; x++)
        {
            uint32_t c = frame[y * gPcScreenW + x];
            uint8_t bgr[3] = { (c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF };
            fwrite(bgr, 1, 3, f);
        }
        fwrite(pad, 1, rowSize - gPcScreenW * 3, f);
    }
    fclose(f);
}

const char* PcHostBaseDir(void)
{
    return "";
}

int PcHostInit(void)
{
    const char* frames = getenv("MZM_FRAMES");

    if (frames)
        sMaxFrames = (uint32_t)strtoul(frames, NULL, 10);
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
        PcWriteBmp(path, frame);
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
