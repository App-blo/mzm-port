/*
 * 3DS port: log on the SD card (sdmc:/3ds/mzm/log.txt) and timing of the frame's phases.
 */
#ifndef LOG_3DS_H
#define LOG_3DS_H

#define MZM_3DS_DIR "sdmc:/3ds/mzm/"
#define MZM_3DS_LOG_PATH MZM_3DS_DIR "log.txt"

/* Thread priorities (from the RE4 port): 0x31 belongs to APT / HOME, no thread of ours uses it */
#define MZM_PRIO_MAIN 0x30
#define MZM_PRIO_LOG  0x32

/* Opens (and empties) the log. Without an SD card the messages are dropped. */
void LogInit(void);
void LogExit(void);
/* printf to the log, with the time since start. Any thread. */
void LogPrintf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
#define LOG(...) LogPrintf(__VA_ARGS__)

/*
 * Frame profile: each mark adds the time since the previous mark to the named phase (the name is
 * compared by pointer: use string literals). PcProfFrame starts a frame and logs the averages
 * every few seconds.
 */
void PcProfMark(const char* name);
void PcProfFrame(void);

#endif /* LOG_3DS_H */
