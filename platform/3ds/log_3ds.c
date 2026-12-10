/*
 * 3DS port: log on the SD card, and the frame profile. Taken from the RE4 3DS port.
 *
 * Writing to the SD from the calling thread costs ~90 ms per line on the 2DS (measured in
 * RTS3DS), so LogPrintf only copies the line to a memory buffer and a thread of its own writes it
 * in batches. That thread runs on core 1 (the system core, requested with APT_SetAppCpuTimeLimit
 * before LogInit) so it takes no time from the main core; failing that it stays on core 0 with a
 * low priority, and says so in the log.
 */
#include <3ds.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "log_3ds.h"

#define LOG_BUF_SIZE (32 * 1024)
#define LOG_LINE_MAX 1024
#define LOG_STACK (16 * 1024)

/* Whether the log could be created. The file is open only while a batch is written. */
static bool sLog;
static LightLock sLock;
static LightEvent sEvent;
static Thread sThread;
static volatile bool sQuit;
static u64 sStart;

static char sBuf[2][LOG_BUF_SIZE];
static int sCur;      /* buffer receiving lines */
static u32 sLen;      /* bytes used in sBuf[sCur] */
static u32 sDropped;  /* lines lost because the buffer was full */

/* Takes what was gathered and writes it. Only the log thread calls it (or LogExit once stopped). */
static void Drain(void)
{
    int full;
    u32 len, dropped;

    LightLock_Lock(&sLock);
    full = sCur;
    len = sLen;
    dropped = sDropped;
    sCur ^= 1;
    sLen = 0;
    sDropped = 0;
    LightLock_Unlock(&sLock);

    if (len || dropped)
    {
        /*
         * Opened and closed around each batch: between batches the card's FAT and directory are
         * up to date, so powering off or pulling the card out never leaves a file half-recorded
         */
        FILE* f = fopen(MZM_3DS_LOG_PATH, "a");

        if (f == NULL)
            return;
        if (len)
            fwrite(sBuf[full], 1, len, f);
        if (dropped)
            fprintf(f, "[log] %lu líneas perdidas: búfer lleno\n", (unsigned long)dropped);
        fclose(f);
    }
}

static void LogThread(void* arg)
{
    LogPrintf("[log] hilo del log en el núcleo %ld%s", (long)svcGetProcessorID(),
        arg ? "" : " (no se pudo crear en el núcleo 1)");
    while (!sQuit)
    {
        /* Wakes with every line, but writes at most every 100 ms to gather batches */
        LightEvent_Wait(&sEvent);
        svcSleepThread(100 * 1000 * 1000LL);
        Drain();
    }
}

void LogInit(void)
{
    LightLock_Init(&sLock);
    LightEvent_Init(&sEvent, RESET_ONESHOT);
    sStart = osGetTime();

    mkdir("sdmc:/3ds", 0777);
    mkdir("sdmc:/3ds/mzm", 0777);
    {
        FILE* f = fopen(MZM_3DS_LOG_PATH, "w");

        if (f == NULL)
            return;
        fclose(f);
        sLog = true;
    }

    sQuit = false;
    sThread = threadCreate(LogThread, (void*)1, LOG_STACK, MZM_PRIO_LOG, 1, false);
    if (!sThread)
        sThread = threadCreate(LogThread, (void*)0, LOG_STACK, MZM_PRIO_LOG, 0, false);
    if (!sThread)
        LogPrintf("[log] no se pudo crear el hilo del log; se escribe en línea");
}

void LogExit(void)
{
    if (!sLog)
        return;
    if (sThread)
    {
        sQuit = true;
        LightEvent_Signal(&sEvent);
        threadJoin(sThread, U64_MAX);
        threadFree(sThread);
        sThread = NULL;
    }
    Drain();
    sLog = false;
}

void LogPrintf(const char* fmt, ...)
{
    char line[LOG_LINE_MAX];
    u64 ms;
    int n, m;
    va_list ap;

    if (!sLog)
        return;

    ms = osGetTime() - sStart;
    n = snprintf(line, sizeof line, "[%6llu.%03llu] ", ms / 1000, ms % 1000);
    va_start(ap, fmt);
    m = vsnprintf(line + n, sizeof line - n - 1, fmt, ap);
    va_end(ap);
    if (m < 0)
        m = 0;
    n += m;
    if (n > (int)sizeof line - 2)
        n = sizeof line - 2;
    line[n++] = '\n';

    LightLock_Lock(&sLock);
    if (sLen + n <= LOG_BUF_SIZE)
    {
        memcpy(sBuf[sCur] + sLen, line, n);
        sLen += n;
    }
    else
    {
        sDropped++;
    }
    LightLock_Unlock(&sLock);

    if (sThread)
        LightEvent_Signal(&sEvent);
    else
        Drain();
}

/* ---------------------------------------------------------------- Frame profile */

#define PROF_SLOTS 24
/* Frames per log line: every 5 seconds */
#define PROF_PERIOD 300
#define TICKS_PER_MS (SYSCLOCK_ARM11 / 1000.0)

struct ProfSlot {
    const char* name;
    u64 ticks;
    u64 worst;   /* longest single frame of the phase */
    u64 current; /* this frame so far */
};

static struct ProfSlot sSlots[PROF_SLOTS];
static int sSlotCount;
static u64 sLastTick;
static u64 sFrameStart;
static u64 sWorstFrame;
static u32 sFrames;
static u32 sSlowFrames;

void PcProfMark(const char* name)
{
    u64 t = svcGetSystemTick();
    int i;

    if (sLastTick != 0 && name != NULL)
    {
        for (i = 0; i < sSlotCount; i++)
            if (sSlots[i].name == name)
                break;
        if (i == sSlotCount && sSlotCount < PROF_SLOTS)
            sSlots[sSlotCount++].name = name;
        if (i < PROF_SLOTS)
            sSlots[i].current += t - sLastTick;
    }
    sLastTick = t;
}

void PcProfFrame(void)
{
    u64 t = svcGetSystemTick();
    u64 total = 0;
    int i, len;
    char line[900];

    if (sFrameStart != 0)
    {
        u64 frame = t - sFrameStart;

        if (frame > sWorstFrame)
            sWorstFrame = frame;
        /* Slower than one 3DS refresh (16.7 ms) plus a margin */
        if (frame > (u64)(17.5 * TICKS_PER_MS))
            sSlowFrames++;
    }
    sFrameStart = t;

    for (i = 0; i < sSlotCount; i++)
    {
        sSlots[i].ticks += sSlots[i].current;
        if (sSlots[i].current > sSlots[i].worst)
            sSlots[i].worst = sSlots[i].current;
        sSlots[i].current = 0;
    }

    if (++sFrames % PROF_PERIOD != 0 || sSlotCount == 0)
        return;

    for (i = 0; i < sSlotCount; i++)
        total += sSlots[i].ticks;

    LOG("perfil (cuadros %lu-%lu): %.2f ms por cuadro de media, peor %.1f ms, %lu cuadros lentos",
        (unsigned long)(sFrames - PROF_PERIOD), (unsigned long)sFrames, total / TICKS_PER_MS / PROF_PERIOD,
        sWorstFrame / TICKS_PER_MS, (unsigned long)sSlowFrames);
    len = 0;
    line[0] = '\0';
    for (i = 0; i < sSlotCount; i++)
    {
        int n = snprintf(line + len, sizeof line - len, "%s%s %.2f (peor %.1f)", len ? ", " : "  ",
            sSlots[i].name, sSlots[i].ticks / TICKS_PER_MS / PROF_PERIOD, sSlots[i].worst / TICKS_PER_MS);

        if (n > 0 && len + n < (int)sizeof line)
            len += n;
        sSlots[i].ticks = 0;
        sSlots[i].worst = 0;
    }
    LOG("%s", line);
    sWorstFrame = 0;
    sSlowFrames = 0;
}
