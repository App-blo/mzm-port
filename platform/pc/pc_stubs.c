/*
 * Stand-ins for the parts of the game that are written in assembly or that only make sense
 * on real hardware (link cable, multiboot, the embedded NES rom).
 *
 * The sound engine lives in pc_sound_engine.c and its output in pc_audio.c.
 */
#include "types.h"
#include "multiboot.h"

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
