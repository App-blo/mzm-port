/*
 * Stand-ins for the parts of the game that are written in assembly or that only make sense
 * on real hardware (link cable, multiboot, the embedded NES rom).
 *
 * Audio is silent for now: the sound engine (asm/audio_internal.s, asm/soundcode.s) and the
 * song data (the .s files in sound/) will be ported to C in a later step.
 */
#include "types.h"
#include "structs/audio.h"
#include "constants/audio.h"
#include "multiboot.h"

/* ---- Sound table: every entry points to an empty song header ---- */
static const u32 sPcEmptySoundHeader[4] = { 0, 0, 0, 0 };

#define EMPTY_ENTRY { (const u8*)sPcEmptySoundHeader, 0, 0 }

const struct SoundEntry sSoundDataEntries[SOUND_COUNT] = {
    [0 ... SOUND_COUNT - 1] = EMPTY_ENTRY
};

/* ---- asm/audio_internal.s ---- */
u8 InitTrack(struct TrackData* pTrack, const u32* pHeader) { (void)pTrack; (void)pHeader; return 0; }
void StopMusicOrSound(struct TrackData* pTrack) { (void)pTrack; }
void ResetTrack(struct TrackData* pTrack) { (void)pTrack; }
u32 unk_4cfc(struct TrackData* pTrack) { (void)pTrack; return 0; }
void unk_4d1c(struct TrackData* pTrack, struct TrackVariables* pVariables) { (void)pTrack; (void)pVariables; }
void UpdateAudio(void) {}
void unk_4e10(struct TrackVariables* pVariables) { (void)pVariables; }
void unk_4eb4(struct TrackVariables* pVariables) { (void)pVariables; }
void unk_4f10(struct TrackVariables* pVariables) { (void)pVariables; }
void unk_4f8c(struct SoundChannel* pChannel, struct TrackVariables* pVariables, s32 param_3) { (void)pChannel; (void)pVariables; (void)param_3; }
void AudioCommand_Goto(struct TrackVariables* pVariables) { (void)pVariables; }
void AudioCommand_PatternPlay(struct TrackVariables* pVariables) { (void)pVariables; }
void UploadSampleToWaveRam(const u32* pSample) { (void)pSample; }
void unk_5104(struct PsgSoundData* pSound) { (void)pSound; }

/* ---- asm/soundcode.s ---- */
void CallSoundCodeA(void) {}
void CallSoundCodeB(void) {}
void CallSoundCodeC(void) {}
u32 CallGetNoteFrequency(u32 a, u32 b) { (void)a; (void)b; return 0; }
u32 MidiKey2Freq(u32* wd, u8 mk, u8 fp) { (void)wd; (void)mk; (void)fp; return 0; }

/* ---- asm/crt0.s ---- */
void IntrMain(void) {}

/* ---- src/multiboot.c (link cable) ---- */
void MultiBootInit(struct MultiBootData* pMultiBoot) { (void)pMultiBoot; }
u32 MultiBootMain(struct MultiBootData* pMultiBoot) { (void)pMultiBoot; return 1; }
void MultiBootStartProbe(struct MultiBootData* pMultiBoot) { (void)pMultiBoot; }
void MultiBootStartParent(struct MultiBootData* pMultiBoot, const u8* src, s32 length, u8 palette_color, s8 palette_speed)
{
    (void)pMultiBoot; (void)src; (void)length; (void)palette_color; (void)palette_speed;
}
u32 MultiBootCheckComplete(struct MultiBootData* pMultiBoot) { (void)pMultiBoot; return 0; }

/* ---- Embedded rom data that is not built for PC ---- */
const u8 sTransferRom_After[1];
const u8 sNesMetroid[1];
