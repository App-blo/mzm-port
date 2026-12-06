/*
 * C versions of the sound engine routines that the game has in assembly
 * (asm/audio_internal.s and asm/soundcode.s), for the PC build.
 *
 * They follow the original instruction by instruction: several fields are read or written
 * together as one 32-bit word, and the mixer relies on unsigned wrap-around arithmetic, so
 * the helpers below access the structs by byte offset exactly like the assembly does.
 */
#include <stddef.h>
#include <math.h>
#include <string.h>
#include "types.h"
#include "gba.h"
#include "audio.h"
#include "audio/track_internal.h"
#include "dma.h"
#include "syscalls.h"
#include "data/audio.h"

/* From audio_wrappers.h, which declares the sound code routines with other signatures */
void DoSoundAction(u32 action);
s32 CallGetNoteFrequency(s32 frequency, u32 pitch);
#include "structs/audio.h"

#define U8(p, field)  (*(u8*)((u8*)(p) + (field)))
#define S8(p, field)  (*(s8*)((u8*)(p) + (field)))
#define U16(p, field) (*(u16*)((u8*)(p) + (field)))
#define U32(p, field) (*(u32*)((u8*)(p) + (field)))

#define TD(field) offsetof(struct TrackData, field)
#define TV(field) offsetof(struct TrackVariables, field)
#define SC(field) offsetof(struct SoundChannel, field)
#define PSG(field) offsetof(struct PsgSoundData, field)

/* Address of gNumMusicPlayers is the player count (linker symbol) */
#define NUM_MUSIC_PLAYERS 9

static u32 Read32Unaligned(const u8* p)
{
    return p[0] | (p[1] << 8) | (p[2] << 16) | ((u32)p[3] << 24);
}

/* Shared by StopMusicOrSound and ResetTrack: releases every channel of the track */
static void ReleaseTrackChannels(struct TrackData* pTrack)
{
    struct TrackVariables* pVariables;
    s32 count;

    U8(pTrack, TD(flags)) = 1;
    pTrack->currentTrack = 0;
    count = pTrack->amountOfTracks;
    pVariables = pTrack->pVariables;

    do {
        struct PsgSoundData* pPsg = pVariables->pSoundPsg;
        struct SoundChannel* pChannel;

        if (pPsg != NULL)
        {
            ClearRegistersForPsg(pPsg, (pVariables->channel & 7) - 1);
            pPsg->unk_0 = 0;
            pPsg->pVariables = NULL;
        }

        pChannel = pVariables->pChannel;
        while (pChannel != NULL)
        {
            struct SoundChannel* pNext = pChannel->pChannel2;

            pChannel->unk_0 = 0;
            pChannel->pVariables = NULL;
            pChannel->pChannel2 = NULL;
            pChannel->pChannel1 = NULL;
            pChannel = pNext;
        }

        pVariables->pSoundPsg = NULL;
        pVariables->pChannel = NULL;
        pVariables++;
    } while (--count > 0);
}

u8 InitTrack(struct TrackData* pTrack, const u32* pHeader)
{
    u32 header;
    u32 trackWord;
    u32 count;
    struct TrackVariables* pVariables;
    const u32* pTrackPointers;

    if (pTrack->occupied)
        return FALSE;

    pTrack->occupied = TRUE;

    if (pTrack->unk_1E & 1)
        goto end;

    header = pHeader[0];
    if ((header & 0xFF) == 0)
    {
        ResetTrack(pTrack);
        pTrack->flags = 0;
        goto end;
    }

    trackWord = U32(pTrack, TD(flags));
    if (trackWord & 2)
    {
        if (pTrack->unk_1D != 0 && (s32)(trackWord >> 24) > (s32)((header >> 16) & 0xFF))
        {
            /* A higher priority sound is already playing */
            pTrack->occupied = FALSE;
            return TRUE;
        }

        ResetTrack(pTrack);
    }

    /* flags = 2, amountOfTracks/undefined_2/unk_3 = first 3 bytes of the header */
    U32(pTrack, TD(flags)) = (header << 8) | 2;
    pTrack->pVoice = (struct Voice*)pHeader[1];
    pTrack->pHeader = (const u8*)pHeader;
    pTrack->unk_C = 0x100;

    if (header >> 31)
        DoSoundAction(header >> 24);

    count = header & 0xFF;
    pVariables = pTrack->pVariables;
    BitFill(3, 0, pVariables, sizeof(struct TrackVariables) * count, 16);

    pTrackPointers = pHeader + 2;
    do {
        pVariables->unk_0 = 1;
        U16(pVariables, TV(bendRange)) = 0xC02;
        U32(pVariables, TV(volume)) = 0x404000;
        pVariables->pRawData = (const u8*)*pTrackPointers;

        pVariables++;
        pTrackPointers++;
    } while (--count != 0);

end:
    pTrack->occupied = FALSE;
    return FALSE;
}

void StopMusicOrSound(struct TrackData* pTrack)
{
    if (pTrack->occupied)
        return;

    pTrack->occupied = TRUE;

    if (!(pTrack->unk_1E & 1) && (pTrack->flags & 2))
        ReleaseTrackChannels(pTrack);

    pTrack->occupied = FALSE;
}

void ResetTrack(struct TrackData* pTrack)
{
    if (!(pTrack->unk_1E & 1) && (pTrack->flags & 2))
        ReleaseTrackChannels(pTrack);
}

u32 unk_4cfc(struct TrackData* pTrack)
{
    u32 word = U32(pTrack, TD(unk_C));
    u32 value = (word + (word << 16)) >> 16;
    u32 result;

    if (value & 0xFF00)
    {
        result = value >> 8;
        value &= 0xFF;
    }
    else
    {
        result = 0;
    }

    pTrack->unk_E = (u16)value;
    return result;
}

void unk_4d1c(struct TrackData* pTrack, struct TrackVariables* pVariables)
{
    u32 tempo = pVariables->pRawData[1] * 2;
    u32 value;

    pVariables->pRawData += 2;
    pTrack->unk_A = (u16)tempo;

    if (tempo == 150)
        value = 0x100;
    else
        value = (0x1B4E * (tempo << 8)) >> 20;

    pTrack->unk_C = (u16)value;
    pTrack->unk_E = 0;
}

void UpdateAudio(void)
{
    const struct TrackGroupROMData* pRom = sMusicTrackDataRom;
    struct SoundQueue* pQueue = gSoundQueue;
    s32 count;
    u8 priority;

    for (count = NUM_MUSIC_PLAYERS; count != 0; count--, pRom++, pQueue++)
    {
        if (!pQueue->exists)
            continue;

        InitTrack(pRom->pTrack, (const u32*)pQueue->pHeader);
        U32(pQueue, 0) = 0;
        pQueue->pHeader = NULL;
    }

    pRom = sMusicTrackDataRom;
    priority = gMusicInfo.priority;

    if (priority & 0x80)
    {
        if ((priority & 0x7F) == 4)
            goto update;

        pRom++;
        count = NUM_MUSIC_PLAYERS - 1;
    }
    else if (priority == 4)
    {
        struct TrackData* pTrack;

        if (gMusicInfo.unk_20 != 0)
            pRom++;

        pTrack = pRom->pTrack;
        if (pTrack->flags & 2)
            UpdateTrack(pTrack);
        goto update;
    }
    else
    {
        count = NUM_MUSIC_PLAYERS;
    }

    for (; count != 0; count--, pRom++)
    {
        struct TrackData* pTrack = pRom->pTrack;

        if (pTrack != NULL && (pTrack->flags & 2))
            UpdateTrack(pTrack);
    }

update:
    if (!gMusicInfo.occupied)
    {
        gMusicInfo.occupied = TRUE;
        UpdatePsgSounds();
        UpdateMusic();
    }
    gMusicInfo.occupied = FALSE;
}

void unk_4e10(struct TrackVariables* pVariables)
{
    u8* pVoice = (u8*)pVariables->pSample2;
    u32 index = pVariables->unk_1;
    u32 word;
    u32 type;

    if ((pVariables->unk_0 & 0xF0) == 0x80)
    {
        u8 pan;

        pVoice += index * 12;
        pVariables->unk_35 = pVoice[1];
        pan = pVoice[3];
        if (pan == 0)
            pVariables->unk_6 = 0x40;
        else if ((s32)pan - 0x80 >= 0)
            pVariables->unk_6 = pan - 0x80;
    }
    else
    {
        /* envelope2 holds a pointer to the key split table here */
        u8* pKeySplit = (u8*)U32(pVariables, TV(envelope2));
        pVoice += pKeySplit[index] * 12;
    }

    word = U32(pVoice, 0);
    pVariables->channel = word & 0xFF;
    pVariables->unk_36 = (word >> 16) & 0xFF;
    type = word & 7;

    if (type == 0)
    {
        pVariables->pSample1 = (u32*)U32(pVoice, 4);
    }
    else if (type <= 2)
    {
        u32 duty = word >> 24;
        u32 shift = 6;

        if ((duty & 0x80) || !(duty & 0x70))
            duty = 8;
        pVariables->unk_37 = (u8)duty;
        U8(pVariables, TV(pSample1)) = (u8)(U32(pVoice, 4) << shift);
    }
    else if (type == 3)
    {
        UploadSampleToWaveRam((const u32*)U32(pVoice, 4));
    }
    else if (type == 4)
    {
        U8(pVariables, TV(pSample1)) = (u8)(U32(pVoice, 4) << 3);
    }

    U32(pVariables, TV(envelope1)) = U32(pVoice, 8);
}

void unk_4eb4(struct TrackVariables* pVariables)
{
    s32 value = pVariables->pitchBend;
    u32 word;
    u32 lfo;

    if (value > 0)
        value++;

    word = U32(pVariables, TV(keyShift));
    value = value * pVariables->bendRange * 4;
    value += ((s32)(word << 24) >> 24) << 8;
    value += ((s32)(word << 16) >> 24) << 8;
    value += ((s32)(word << 8) >> 22) << 2;
    value += word >> 24;

    lfo = U32(pVariables, TV(lfoSpeed));
    if ((lfo & 0xFF) && (lfo & 0xFF00) && ((lfo << 8) >> 24) == 0)
        value += ((s32)lfo >> 24) * 4 * 12;

    pVariables->unk_17 = (s8)(value >> 8);
    pVariables->unk_18 = (u8)value;
}

void unk_4f10(struct TrackVariables* pVariables)
{
    u32 word = U32(pVariables, TV(volume));
    u32 modulation = U16(pVariables, TV(modulationType));
    s32 volume = (s32)(((word & 0xFF) * ((word >> 8) & 0xFF)) >> 5);
    s32 pan;

    if ((modulation & 0xFF) == 1)
    {
        volume = (volume * ((s32)(modulation << 16) >> 24) + volume * 0x41) >> 6;
        if (volume >= 0xFF)
            volume = 0xFF;
    }

    pan = ((s32)word >> 24) + (s32)((word >> 16) & 0xFF) - 0x40;
    if (pan >= 0x3F)
        pan = 0x3F;
    else if (pan < -0x40)
        pan = 0x40; /* sic: the original stores +0x40 here */

    if ((modulation & 0xFF) == 2)
    {
        pan += (s32)(modulation << 16) >> 24;
        if (pan >= 0x3F)
            pan = 0x3F;
        else if (pan + 0x40 < 0)
            pan = -0x40;
    }

    pVariables->unk_8 = (u8)((u32)((pan + 0x40) * volume) >> 7);
    pVariables->unk_9 = (u8)((u32)((0x40 - pan) * volume) >> 7);
}

void unk_4f8c(struct SoundChannel* pChannel, struct TrackVariables* pVariables, s32 param_3)
{
    struct SoundChannel* pFirst;
    u8* pSample;
    u32 key;
    u32 freq;
    u8 baseKey;

    pChannel->unk_13 |= 2;
    unk_20a4(pChannel);

    pFirst = pVariables->pChannel;
    if (pFirst != NULL)
        pFirst->pChannel1 = pChannel;
    pChannel->pChannel2 = pFirst;
    pChannel->pChannel1 = NULL;
    pChannel->pVariables = pVariables;
    pVariables->pChannel = pChannel;

    U32(pChannel, SC(unk_0)) = (pVariables->channel << 8) | ((u32)pVariables->unk_6 << 24) | 1 | ((u32)param_3 << 16);
    U32(pChannel, SC(envelope)) = U32(pVariables, TV(envelope1));
    U32(pChannel, SC(unk_C)) = U32(pVariables, TV(unk_C));

    pSample = (u8*)pVariables->pSample1;
    pChannel->pSample = (u32*)pSample;
    pChannel->pData = pSample + 0x10;
    pChannel->pSize = (u32*)(pSample + 0xC);

    baseKey = pVariables->unk_1;
    pChannel->unk_6 = baseKey;
    if ((pVariables->unk_0 & 0xF0) == 0x80)
        baseKey = pVariables->unk_35;
    pChannel->unk_7 = baseKey;

    key = pVariables->unk_17 + baseKey;
    if ((s32)key < 0)
        key = 0;
    else if ((s32)key > 0x7F)
        key = 0x7F;

    freq = MidiKey2Freq((u32*)pSample, (u8)key, pVariables->unk_18);
    if (freq == gMusicInfo.sampleRate)
        pChannel->unk_1C = 0x4000;
    else
        pChannel->unk_1C = CallGetNoteFrequency(freq, gMusicInfo.pitch);
}

void AudioCommand_Goto(struct TrackVariables* pVariables)
{
    pVariables->pRawData = (const u8*)Read32Unaligned(pVariables->pRawData + 1);
}

void AudioCommand_PatternPlay(struct TrackVariables* pVariables)
{
    const u8* pReturn = pVariables->pRawData + 5;
    const u8** pSlots = pVariables->patternStartPointers;

    pVariables->pRawData = (const u8*)Read32Unaligned(pVariables->pRawData + 1);

    if (pSlots[0] == NULL)
        pSlots[0] = pReturn;
    else if (pSlots[1] == NULL)
        pSlots[1] = pReturn;
    else if (pSlots[2] == NULL)
        pSlots[2] = pReturn;
}

void UploadSampleToWaveRam(const u32* pSample)
{
    WRITE_8(REG_SOUND3CNT_L, 0x40);
    WRITE_32(REG_WAVE_RAM0_L, pSample[0]);
    WRITE_32(REG_WAVE_RAM0_L + 4, pSample[1]);
    WRITE_32(REG_WAVE_RAM0_L + 8, pSample[2]);
    WRITE_32(REG_WAVE_RAM0_L + 12, pSample[3]);
    WRITE_8(REG_SOUND3CNT_L, 0);
}

void unk_5104(struct PsgSoundData* pSound)
{
    u32 word = U32(pSound, PSG(unk_10));
    u32 control = pSound->unk_14;
    u32 channel = pSound->pVariables->channel;
    u32 middle;

    if ((s32)(s8)channel > 8)
    {
        u32 bias = (READ_8(REG_BASE + 0x89) >> 6) << 6;

        if (bias < 0x40)
        {
            control += 2;
            control &= 0xC7FE;
        }
        else if (bias < 0x80)
        {
            control += 1;
            control &= 0xC7FE;
        }
    }

    middle = (word << 8) >> 16;

    switch (channel & 7)
    {
        case 1:
            WRITE_8(REG_BASE + 0x60, (u8)word);
            WRITE_16(REG_BASE + 0x62, (u16)middle);
            WRITE_16(REG_BASE + 0x64, (u16)control);
            break;

        case 2:
            WRITE_16(REG_BASE + 0x68, (u16)middle);
            WRITE_16(REG_BASE + 0x6C, (u16)control);
            break;

        case 3:
            WRITE_8(REG_BASE + 0x70, (u8)word);
            WRITE_16(REG_BASE + 0x72, (u16)middle);
            WRITE_16(REG_BASE + 0x74, (u16)control);
            break;

        case 4:
            WRITE_16(REG_BASE + 0x78, (u16)middle);
            WRITE_16(REG_BASE + 0x7C, (u16)control);
            break;
    }

    pSound->unk_14 = (u16)(control & 0x7FFF);
}

/* ---------------------------------------------------------------- asm/soundcode.s */

/* Reverb: seeds the mixing buffer with the previous output, scaled by the reverb amount */
u8* CallSoundCodeB(u32* pIn1, u32* pIn2, u32* pOut, u8 count)
{
    const s8* in1 = (const s8*)pIn1;
    const s8* in2 = (const s8*)pIn2;
    s32 reverb = gMusicInfo.reverb;
    u32 remaining = count;

    do {
        s32 a = in1[0x600] + in1[0] + in2[0] + in2[0x600];
        s32 b = in1[0x601] + in1[1] + in2[1] + in2[0x601];

        in1 += 2;
        in2 += 2;

        a *= reverb;
        b *= reverb;
        a >>= 9;
        if (a < 0)
            a++;
        b >>= 9;
        if (b < 0)
            b++;

        pOut[0] = (u32)a << 7;
        pOut[1] = (u32)a << 7;
        pOut[2] = (u32)b << 7;
        pOut[3] = (u32)b << 7;
        pOut += 4;
    } while (--remaining != 0);

    return (u8*)pOut;
}

/* Converts the mixing buffer to 8-bit samples for both FIFOs, through the clipping table */
u8* CallSoundCodeC(u32* pOut, u32* pIn, u8 count)
{
    u8* outLeft = (u8*)pOut;
    u8* outRight = (u8*)pOut + 0x600;
    u32 remaining = count;
    int i;

    do {
        for (i = 0; i < 4; i++)
        {
            outLeft[i] = sArray_808cce2[(pIn[i * 2] >> 7) & 0x1FF];
            outRight[i] = sArray_808cce2[(pIn[i * 2 + 1] >> 7) & 0x1FF];
        }
        outLeft += 4;
        outRight += 4;
        pIn += 8;
    } while (--remaining != 0);

    return (u8*)pIn;
}

#define MIX_SAMPLE(sample)                  \
    {                                       \
        pMix[0] += (u32)(sample) * volLeft; \
        pMix[1] += (u32)(sample) * volRight;\
        pMix += 2;                          \
    }

/* Interpolated sample at fixed point position (14 fractional bits), with the original's
 * logical shift of a possibly negative delta (the high bits cancel out in the final mask) */
#define INTERPOLATED(pos)                                                           \
    ({                                                                              \
        const s8* p_ = (const s8*)(pData + ((pos) >> 14));                          \
        u32 s_ = (u32)(s32)p_[0];                                                   \
        u32 d_ = (u32)((s32)p_[1] - (s32)p_[0]) * ((pos) & 0x3FFF);                 \
        s_ + (d_ >> 14);                                                            \
    })

/* Mixes one DirectSound channel into the buffer, 4 samples per count */
void CallSoundCodeA(struct SoundChannel* pChannel, u32* pMix, u8 count)
{
    u32 pos = pChannel->unk_18;
    u32 volLeft = pChannel->unk_11;
    u32 volRight = pChannel->unk_12;
    const u8* pData = pChannel->pData;
    const u8* pSample = (const u8*)pChannel->pSample;
    u32 size = U32(pSample, 0xC);
    u32 looping = U16(pSample, 2);
    u32 loopStart = U32(pSample, 8);
    u32 remaining = count;
    int i;

    if (pChannel->unk_1 == 0x20)
    {
        /* Reversed playback */
        u32 step = ~pChannel->unk_1C + 1;

        do {
            if ((s32)(pos + step * 4) >> 14 > 0)
            {
                for (i = 0; i < 4; i++)
                {
                    MIX_SAMPLE(INTERPOLATED(pos));
                    pos += step;
                }
            }
            else
            {
                for (i = 0; i < 4; i++)
                {
                    MIX_SAMPLE(INTERPOLATED(pos));
                    if (i == 3)
                        goto stop;
                    pos += step;
                    if ((pos >> 14) == 0)
                        goto stop;
                }
            }
        } while (--remaining != 0);
    }
    else if (pChannel->unk_1 == 8)
    {
        /* No resampling: one source sample per output sample */
        do {
            if ((s32)(pos + 4) < (s32)size)
            {
                for (i = 0; i < 4; i++)
                {
                    MIX_SAMPLE((s32)(s8)pData[pos]);
                    pos++;
                }
            }
            else
            {
                for (i = 0; i < 4; i++)
                {
                    MIX_SAMPLE((s32)(s8)pData[pos]);
                    pos++;
                    if (pos == size)
                    {
                        if (!looping)
                            goto stop;
                        pos = loopStart;
                    }
                }
            }
        } while (--remaining != 0);
    }
    else
    {
        u32 step = pChannel->unk_1C;
        u32 loopOffset = loopStart - size;

        do {
            if ((s32)(size - ((pos + step * 4) >> 14)) > 0)
            {
                for (i = 0; i < 4; i++)
                {
                    MIX_SAMPLE(INTERPOLATED(pos));
                    pos += step;
                }
            }
            else if (!looping)
            {
                for (i = 0; i < 4; i++)
                {
                    MIX_SAMPLE(INTERPOLATED(pos));
                    if (i == 3)
                        goto stop;
                    pos += step;
                    if ((pos >> 14) >= size)
                        goto stop;
                }
            }
            else
            {
                for (i = 0; i < 4; i++)
                {
                    MIX_SAMPLE(INTERPOLATED(pos));
                    pos += step;
                    if (i == 3 || (pos >> 14) >= size)
                    {
                        /* Jump back into the loop, keep the fractional part */
                        pos = (pos & 0x3FFF) + (((pos >> 14) + loopOffset) << 14);
                        for (i++; i < 4; i++)
                        {
                            MIX_SAMPLE(INTERPOLATED(pos));
                            pos += step;
                        }
                        break;
                    }
                }
            }
        } while (--remaining != 0);
    }

    pChannel->unk_18 = pos;
    return;

stop:
    pChannel->unk_0 = 0;
}

s32 CallGetNoteFrequency(s32 frequency, u32 pitch)
{
    return (s32)(((u64)(u32)frequency * pitch) >> 18);
}

/* BIOS MidiKey2Freq: sample rate of the voice scaled to the midi key (+ fine adjust / 256) */
u32 MidiKey2Freq(u32* wd, u8 mk, u8 fp)
{
    double exponent = (180.0 - mk - fp / 256.0) / 12.0;

    return (u32)(wd[1] / pow(2.0, exponent));
}

/* ---------------------------------------------------------------- FIFO playback (pc_audio.c) */

void DMA2IntrCode(void);

/*
 * Plays one frame worth of the PCM ring buffer, as the FIFO DMAs would: blocks of 16 samples,
 * DMA2IntrCode after each block. FIFO A is the first half of soundRawData, FIFO B the second.
 * Returns the number of samples written (0 while the sound engine is not set up).
 */
int PcSoundFetchFrame(s8* fifoA, s8* fifoB, int maxSamples)
{
    int blocks = gMusicInfo.unk_C;
    int total = 0;
    int i;

    if (gMusicInfo.unk_E == 0 || blocks == 0 || blocks * 16 > maxSamples)
        return 0;

    for (i = 0; i < blocks; i++)
    {
        u32 block = gMusicInfo.unk_10 + 1;

        if (block >= gMusicInfo.unk_E)
            block = 0;

        memcpy(fifoA + total, &gMusicInfo.soundRawData[block * 16], 16);
        memcpy(fifoB + total, &gMusicInfo.soundRawData[PCM_DMA_BUF_SIZE + block * 16], 16);
        total += 16;

        DMA2IntrCode();
    }

    return total;
}

#ifdef PC_HOST_3DS
/*
 * 3DS: the song data keeps each pointer as an offset from its own address (sound_asm.py
 * --pcrel), since the 3DSX loader can not relocate the unaligned ones. Each sound object lists
 * where its pointers are; this turns them back into addresses, once, before the game starts.
 */
#define SOUND_REL_TABLE(name) extern u8* const gPcSoundRel_##name[]; extern u8* const gPcSoundRelEnd_##name[];
SOUND_REL_TABLE(voice_groups)
SOUND_REL_TABLE(programmable_wave_data)
SOUND_REL_TABLE(sound_entries)
SOUND_REL_TABLE(track_0)
SOUND_REL_TABLE(direct_sound_data)
SOUND_REL_TABLE(track_data)

static u32 FixSoundTable(u8* const* start, u8* const* end)
{
    u32 count = 0;

    for (; start < end; start++, count++)
    {
        u8* p = *start;
        u32 offset = Read32Unaligned(p);
        u32 value = (u32)p + offset;

        p[0] = value;
        p[1] = value >> 8;
        p[2] = value >> 16;
        p[3] = value >> 24;
    }
    return count;
}

u32 PcSoundFixPointers(void)
{
    u32 count = 0;

    count += FixSoundTable(gPcSoundRel_voice_groups, gPcSoundRelEnd_voice_groups);
    count += FixSoundTable(gPcSoundRel_programmable_wave_data, gPcSoundRelEnd_programmable_wave_data);
    count += FixSoundTable(gPcSoundRel_sound_entries, gPcSoundRelEnd_sound_entries);
    count += FixSoundTable(gPcSoundRel_track_0, gPcSoundRelEnd_track_0);
    count += FixSoundTable(gPcSoundRel_direct_sound_data, gPcSoundRelEnd_direct_sound_data);
    count += FixSoundTable(gPcSoundRel_track_data, gPcSoundRelEnd_track_data);
    return count;
}
#endif /* PC_HOST_3DS */
