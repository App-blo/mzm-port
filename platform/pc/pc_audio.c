/*
 * GBA sound hardware output: the two DirectSound FIFOs and the four PSG channels, mixed to
 * 48 kHz stereo and handed to the host once per frame.
 *
 * The game's sound engine (pc_sound_engine.c) mixes its DirectSound voices into a PCM ring
 * buffer, which PcSoundFetchFrame plays back like the FIFO DMAs did. The PSG channels are
 * emulated from their IO registers, which the engine writes like on hardware.
 */
#include <string.h>
#include "pc_platform.h"

#define OUTPUT_RATE 48000
#define GBA_FPS 59.7275
#define MAX_FIFO_SAMPLES 1024
#define MAX_OUTPUT_FRAMES 2048
/* Final gain from the GBA's ~10 bit output level to 16 bit */
#define OUTPUT_GAIN 24

#define IO_SOUND1CNT_L 0x60
#define IO_SOUND1CNT_H 0x62
#define IO_SOUND1CNT_X 0x64
#define IO_SOUND2CNT_L 0x68
#define IO_SOUND2CNT_H 0x6C
#define IO_SOUND3CNT_L 0x70
#define IO_SOUND3CNT_H 0x72
#define IO_SOUND3CNT_X 0x74
#define IO_SOUND4CNT_L 0x78
#define IO_SOUND4CNT_H 0x7C
#define IO_SOUNDCNT_L  0x80
#define IO_SOUNDCNT_H  0x82
#define IO_SOUNDCNT_X  0x84
#define IO_WAVE_RAM    0x90

int PcSoundFetchFrame(int8_t* fifoA, int8_t* fifoB, int maxSamples);

struct PcEnvelope {
    int volume;
    int step;      /* 0 = no envelope */
    int increase;
    double timer;
};

struct PcPsgChannel {
    int enabled;
    double phase;          /* 0..1 over one period of the waveform */
    double frequency;      /* Hz of the full waveform (or of the noise clock) */
    int useLength;
    double lengthLeft;     /* seconds */
    struct PcEnvelope envelope;
};

static struct PcPsgChannel sPsg[4];

/* Channel 1 sweep */
static int sSweepFreq;
static double sSweepTimer;
static int sSweepWritten;

/* Channel 4 noise */
static uint16_t sLfsr = 0x7FFF;

static int8_t sFifoA[MAX_FIFO_SAMPLES];
static int8_t sFifoB[MAX_FIFO_SAMPLES];
static int sPrevA, sPrevB;

static int16_t sOutput[MAX_OUTPUT_FRAMES * 2];
static double sOutputCarry;

static const uint8_t sDutyTable[4][8] = {
    { 0, 0, 0, 0, 0, 0, 0, 1 },
    { 1, 0, 0, 0, 0, 0, 0, 1 },
    { 1, 0, 0, 0, 0, 1, 1, 1 },
    { 0, 1, 1, 1, 1, 1, 1, 0 },
};

/*
 * The sound registers (and wave RAM) as the game left them at the end of the frame. The mix
 * reads only this copy, so on the 3DS it can run on the other core while the game goes on.
 */
#define SND_FIRST IO_SOUND1CNT_L
#define SND_SIZE  0x40
static uint8_t sSnd[SND_SIZE] __attribute__((aligned(4)));

static uint16_t SndRead8(uint32_t offset)
{
    return sSnd[offset - SND_FIRST];
}

static uint16_t SndRead16(uint32_t offset)
{
    return *(uint16_t*)(sSnd + offset - SND_FIRST);
}

static void SndWrite16(uint32_t offset, uint16_t value)
{
    *(uint16_t*)(sSnd + offset - SND_FIRST) = value;
}

static void PcEnvelopeStart(struct PcEnvelope* env, uint16_t reg)
{
    env->volume = reg >> 12;
    env->increase = (reg >> 11) & 1;
    env->step = (reg >> 8) & 7;
    env->timer = 0;
}

static void PcEnvelopeTick(struct PcEnvelope* env, double dt)
{
    if (env->step == 0)
        return;

    env->timer += dt;
    while (env->timer >= env->step / 64.0)
    {
        env->timer -= env->step / 64.0;
        if (env->increase && env->volume < 15)
            env->volume++;
        else if (!env->increase && env->volume > 0)
            env->volume--;
    }
}

static double PcSquareFrequency(uint16_t cntX)
{
    return 131072.0 / (2048 - (cntX & 0x7FF));
}

/* Restarts the channels the game triggered (bit 15 of their control register) */
static void PcPsgReadRegisters(void)
{
    uint16_t reg;

    /* Channel 1: square with sweep */
    reg = SndRead16(IO_SOUND1CNT_X);
    sPsg[0].frequency = PcSquareFrequency(reg);
    sPsg[0].useLength = (reg >> 14) & 1;
    if (reg & 0x8000)
    {
        uint16_t cntH = SndRead16(IO_SOUND1CNT_H);

        sPsg[0].enabled = 1;
        sPsg[0].lengthLeft = (64 - (cntH & 0x3F)) / 256.0;
        PcEnvelopeStart(&sPsg[0].envelope, cntH);
        sSweepFreq = reg & 0x7FF;
        sSweepTimer = 0;
        SndWrite16(IO_SOUND1CNT_X, reg & 0x7FFF);
    }

    /* Channel 2: square */
    reg = SndRead16(IO_SOUND2CNT_H);
    sPsg[1].frequency = PcSquareFrequency(reg);
    sPsg[1].useLength = (reg >> 14) & 1;
    if (reg & 0x8000)
    {
        uint16_t cntL = SndRead16(IO_SOUND2CNT_L);

        sPsg[1].enabled = 1;
        sPsg[1].lengthLeft = (64 - (cntL & 0x3F)) / 256.0;
        PcEnvelopeStart(&sPsg[1].envelope, cntL);
        SndWrite16(IO_SOUND2CNT_H, reg & 0x7FFF);
    }

    /* Channel 3: wave, 32 4-bit samples per period */
    reg = SndRead16(IO_SOUND3CNT_X);
    sPsg[2].frequency = 2097152.0 / (2048 - (reg & 0x7FF)) / 32.0;
    sPsg[2].useLength = (reg >> 14) & 1;
    if (reg & 0x8000)
    {
        sPsg[2].enabled = 1;
        sPsg[2].lengthLeft = (256 - (SndRead16(IO_SOUND3CNT_H) & 0xFF)) / 256.0;
        sPsg[2].phase = 0;
        SndWrite16(IO_SOUND3CNT_X, reg & 0x7FFF);
    }

    /* Channel 4: noise */
    reg = SndRead16(IO_SOUND4CNT_H);
    {
        double ratio = (reg & 7) ? (reg & 7) : 0.5;
        int shift = (reg >> 4) & 0xF;

        sPsg[3].frequency = 524288.0 / ratio / (double)(2 << shift);
    }
    sPsg[3].useLength = (reg >> 14) & 1;
    if (reg & 0x8000)
    {
        uint16_t cntL = SndRead16(IO_SOUND4CNT_L);

        sPsg[3].enabled = 1;
        sPsg[3].lengthLeft = (64 - (cntL & 0x3F)) / 256.0;
        PcEnvelopeStart(&sPsg[3].envelope, cntL);
        sLfsr = (reg & 8) ? 0x7F : 0x7FFF;
        SndWrite16(IO_SOUND4CNT_H, reg & 0x7FFF);
    }
}

static void PcPsgTimers(double dt)
{
    int i;
    uint16_t sweep = SndRead16(IO_SOUND1CNT_L);
    int sweepTime = (sweep >> 4) & 7;

    for (i = 0; i < 4; i++)
    {
        if (!sPsg[i].enabled)
            continue;

        if (sPsg[i].useLength)
        {
            sPsg[i].lengthLeft -= dt;
            if (sPsg[i].lengthLeft <= 0)
                sPsg[i].enabled = 0;
        }
        if (i != 2)
            PcEnvelopeTick(&sPsg[i].envelope, dt);
    }

    /* Channel 1 frequency sweep */
    if (sPsg[0].enabled && sweepTime != 0)
    {
        sSweepTimer += dt;
        while (sSweepTimer >= sweepTime / 128.0)
        {
            int delta = sSweepFreq >> (sweep & 7);

            sSweepTimer -= sweepTime / 128.0;
            if ((sweep & 7) == 0)
                break;
            if (sweep & 8)
                sSweepFreq -= delta;
            else
                sSweepFreq += delta;

            if (sSweepFreq > 0x7FF)
            {
                sPsg[0].enabled = 0;
                break;
            }
            if (sSweepFreq < 0)
                sSweepFreq = 0;
            SndWrite16(IO_SOUND1CNT_X, (SndRead16(IO_SOUND1CNT_X) & 0xF800) | sSweepFreq);
            sSweepWritten = 1;
            sPsg[0].frequency = PcSquareFrequency((uint16_t)sSweepFreq);
        }
    }
}

/* Current output of a PSG channel, -15..15 */
static int PcPsgSample(int index, double dt)
{
    struct PcPsgChannel* ch = &sPsg[index];
    int value = 0;

    if (!ch->enabled)
        return 0;

    if (index <= 1)
    {
        uint16_t duty = SndRead16(index == 0 ? IO_SOUND1CNT_H : IO_SOUND2CNT_L) >> 6 & 3;
        int high = sDutyTable[duty][(int)(ch->phase * 8) & 7];

        value = high ? ch->envelope.volume : -ch->envelope.volume;
        ch->phase += ch->frequency * dt;
        ch->phase -= (int)ch->phase;
    }
    else if (index == 2)
    {
        uint16_t cntL = SndRead16(IO_SOUND3CNT_L);
        uint16_t cntH = SndRead16(IO_SOUND3CNT_H);
        int position = (int)(ch->phase * 32) & 31;
        int sample;

        if (!(cntL & 0x80))
            return 0;

        sample = sSnd[IO_WAVE_RAM - SND_FIRST + position / 2];
        sample = (position & 1) ? (sample & 0xF) : (sample >> 4);
        sample = sample * 2 - 15;

        if (cntH & 0x8000)
            value = sample * 3 / 4;
        else
        {
            switch ((cntH >> 13) & 3)
            {
                case 0: value = 0; break;
                case 1: value = sample; break;
                case 2: value = sample / 2; break;
                case 3: value = sample / 4; break;
            }
        }

        ch->phase += ch->frequency * dt;
        ch->phase -= (int)ch->phase;
    }
    else
    {
        int narrow = (SndRead16(IO_SOUND4CNT_H) >> 3) & 1;

        /* Clock the LFSR as many times as the noise frequency asks for */
        ch->phase += ch->frequency * dt;
        while (ch->phase >= 1.0)
        {
            int bit = sLfsr & 1;

            ch->phase -= 1.0;
            sLfsr >>= 1;
            if (bit)
                sLfsr ^= narrow ? 0x60 : 0x6000;
        }
        value = (sLfsr & 1) ? -ch->envelope.volume : ch->envelope.volume;
    }

    return value;
}

static int sFifoCount;
static int sOutputFrames;
/* SOUND1CNT_X as the snapshot left it, to tell whether the game wrote it since */
static uint16_t sSnapCnt1X;

static const uint32_t sRestartRegs[4] = { IO_SOUND1CNT_X, IO_SOUND2CNT_H, IO_SOUND3CNT_X, IO_SOUND4CNT_H };

/* Game side of a frame: runs the game's FIFO code and copies the registers for the mix */
static void PcAudioCollect(void)
{
    int i;

    /* The sweep moved channel 1's frequency: the register shows it, unless the game wrote it */
    if (sSweepWritten)
    {
        sSweepWritten = 0;
        if (PcIoRead16(IO_SOUND1CNT_X) == sSnapCnt1X)
            PcIoWrite16(IO_SOUND1CNT_X, (sSnapCnt1X & 0xF800) | (SndRead16(IO_SOUND1CNT_X) & 0x7FF));
    }

    sFifoCount = PcSoundFetchFrame(sFifoA, sFifoB, MAX_FIFO_SAMPLES);
    memcpy(sSnd, gPcIo + SND_FIRST, SND_SIZE);
    /* The mix sees each restart once: the game's register drops the bit, like the hardware */
    for (i = 0; i < 4; i++)
        PcIoWrite16(sRestartRegs[i], PcIoRead16(sRestartRegs[i]) & 0x7FFF);
    sSnapCnt1X = PcIoRead16(IO_SOUND1CNT_X);
}

/* Sound hardware side: the PSG channels and the FIFOs mixed into sOutput */
static void PcAudioMix(void)
{
    uint16_t soundCntL = SndRead16(IO_SOUNDCNT_L);
    uint16_t soundCntH = SndRead16(IO_SOUNDCNT_H);
    int masterOn = SndRead8(IO_SOUNDCNT_X) & 0x80;
    int fifoCount = sFifoCount;
#ifdef PC_HOST_3DS
    /*
     * 3DS: the frame keeps the game's own sample rate, one output sample per FIFO sample. The
     * DSP resamples it (platform/3ds/pc_host_3ds.c), so nothing here runs at the output rate.
     */
    int frames = fifoCount;
    const double dt = fifoCount > 0 ? 1.0 / (fifoCount * GBA_FPS) : 0;
#else
    double framesExact = OUTPUT_RATE / GBA_FPS + sOutputCarry;
    int frames = (int)framesExact;
    const double dt = 1.0 / OUTPUT_RATE;
#endif
    int psgShift = 2 - (soundCntH & 3);
    int volA = (soundCntH & 4) ? 4 : 2;
    int volB = (soundCntH & 8) ? 4 : 2;
    int i;

#ifndef PC_HOST_3DS
    sOutputCarry = framesExact - frames;
#endif
    if (frames > MAX_OUTPUT_FRAMES)
        frames = MAX_OUTPUT_FRAMES;
    if (psgShift < 0)
        psgShift = 0;

    PcPsgReadRegisters();

    for (i = 0; i < frames; i++)
    {
        int left = 0;
        int right = 0;
        int psgLeft = 0;
        int psgRight = 0;
        int ch;

        if (fifoCount > 0)
        {
            /* Linear interpolation between the FIFO samples, continuing from the last frame */
            double t = (double)i * fifoCount / frames;
            int idx = (int)t;
            double frac = t - idx;
            int a0 = idx == 0 ? sPrevA : sFifoA[idx - 1];
            int b0 = idx == 0 ? sPrevB : sFifoB[idx - 1];
            int a = (int)(a0 + (sFifoA[idx] - a0) * frac) * volA;
            int b = (int)(b0 + (sFifoB[idx] - b0) * frac) * volB;

            if (soundCntH & 0x0100) right += a;
            if (soundCntH & 0x0200) left += a;
            if (soundCntH & 0x1000) right += b;
            if (soundCntH & 0x2000) left += b;
        }

        PcPsgTimers(dt);
        for (ch = 0; ch < 4; ch++)
        {
            int sample = PcPsgSample(ch, dt);

            if (soundCntL & (0x100 << ch)) psgRight += sample;
            if (soundCntL & (0x1000 << ch)) psgLeft += sample;
        }

        left += (psgLeft * (((soundCntL >> 4) & 7) + 1)) >> psgShift;
        right += (psgRight * ((soundCntL & 7) + 1)) >> psgShift;

        if (!masterOn)
            left = right = 0;

        left = left * OUTPUT_GAIN * gPcConfig.volume / 100;
        right = right * OUTPUT_GAIN * gPcConfig.volume / 100;
        if (left > 32767) left = 32767;
        if (left < -32768) left = -32768;
        if (right > 32767) right = 32767;
        if (right < -32768) right = -32768;

        sOutput[i * 2] = (int16_t)left;
        sOutput[i * 2 + 1] = (int16_t)right;
    }

    if (fifoCount > 0)
    {
        sPrevA = sFifoA[fifoCount - 1];
        sPrevB = sFifoB[fifoCount - 1];
    }

    sOutputFrames = frames;
}

void PcAudioFrame(void)
{
#ifdef PC_HOST_3DS
    /*
     * 3DS: the mix of this frame runs on core 1 during the next one; its samples go out at the
     * start of the next frame (one frame later than the game made them)
     */
    PcHostAudioWait();
    if (sOutputFrames > 0)
        PcHostQueueAudio(sOutput, sOutputFrames);
    sOutputFrames = 0;
    PcAudioCollect();
    PcHostAudioStart(PcAudioMix);
#else
    PcAudioCollect();
    PcAudioMix();
    PcHostQueueAudio(sOutput, sOutputFrames);
#endif
}
