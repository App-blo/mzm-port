/*
 * Settings, kept in mzm.ini next to the game as "key = value" lines.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "pc_platform.h"

struct PcConfig gPcConfig = {
#ifdef PC_HOST_3DS
    /* 264x160 enlarged 1.5x: the whole top screen */
    .wideMargin = PC_3DS_SCALED_MARGIN,
    .scale = 1,
    /* smoothed: at 1.5x, nearest makes GBA pixels alternately 2 and 1 screen pixels wide */
    .filter = PC_FILTER_SMOOTH,
#else
    .wideMargin = 22,
    .filter = PC_FILTER_NONE,
#endif
    .colorCorrection = 0,
    .fullscreen = 0,
    .resolutionW = 0,
    .resolutionH = 0,
    .volume = 100,
    .language = 0,
    .mapZoom = 1,
#ifdef PC_HOST_3DS
    /* The game always starts at its title, and continues from its own saves */
    .suspend = 0,
#else
    .suspend = 1,
#endif
    .keyBind = { 27, 29, 42, 40, 79, 80, 82, 81, 22, 4 },
    .padBind = { 0, 1, 4, 6, 14, 13, 11, 12, 10, 9 },
};

/*
 * Default controls, by GBA key bit: A, B, Select, Start, Right, Left, Up, Down, R, L.
 * Keyboard (SDL scancodes): X, Z, Backspace, Enter, arrows, S, A.
 * Gamepad (SDL buttons): south, east, Back, Start, d-pad, shoulders.
 */
static const int sDefaultKeyBind[PC_KEY_COUNT] = { 27, 29, 42, 40, 79, 80, 82, 81, 22, 4 };
static const int sDefaultPadBind[PC_KEY_COUNT] = { 0, 1, 4, 6, 14, 13, 11, 12, 10, 9 };

void PcConfigResetControls(void)
{
    memcpy(gPcConfig.keyBind, sDefaultKeyBind, sizeof(sDefaultKeyBind));
    memcpy(gPcConfig.padBind, sDefaultPadBind, sizeof(sDefaultPadBind));
}

static char sConfigPath[1024];

struct PcConfigKey {
    const char* name;
    int* value;
    int min;
    int max;
};

static const struct PcConfigKey sKeys[] = {
    { "widescreen", &gPcConfig.wideMargin, 0, (PC_MAX_SCREEN_W - GBA_SCREEN_W) / 2 },
    { "scale", &gPcConfig.scale, 0, 1 },
    { "filter", &gPcConfig.filter, 0, PC_FILTER_COUNT - 1 },
    { "color_correction", &gPcConfig.colorCorrection, 0, 1 },
    { "fullscreen", &gPcConfig.fullscreen, 0, 1 },
    { "resolution_width", &gPcConfig.resolutionW, 0, 16384 },
    { "resolution_height", &gPcConfig.resolutionH, 0, 16384 },
    { "volume", &gPcConfig.volume, 0, 100 },
    { "language", &gPcConfig.language, 0, 5 },
    { "map_zoom", &gPcConfig.mapZoom, 1, 2 },
#ifdef PC_HOST_3DS
    /* Not "suspend": older versions wrote it as 1 */
    { "resume_on_start", &gPcConfig.suspend, 0, 1 },
#else
    { "suspend", &gPcConfig.suspend, 0, 1 },
#endif
    { "rando_seed", &gPcConfig.randoSeed, 0, 999999999 },
    { "rando_pool", &gPcConfig.randoPool, 0, 3 },
    { "rando_hints", &gPcConfig.randoHints, 0, 1 },
    { "key_a", &gPcConfig.keyBind[0], 0, 511 },
    { "key_b", &gPcConfig.keyBind[1], 0, 511 },
    { "key_select", &gPcConfig.keyBind[2], 0, 511 },
    { "key_start", &gPcConfig.keyBind[3], 0, 511 },
    { "key_right", &gPcConfig.keyBind[4], 0, 511 },
    { "key_left", &gPcConfig.keyBind[5], 0, 511 },
    { "key_up", &gPcConfig.keyBind[6], 0, 511 },
    { "key_down", &gPcConfig.keyBind[7], 0, 511 },
    { "key_r", &gPcConfig.keyBind[8], 0, 511 },
    { "key_l", &gPcConfig.keyBind[9], 0, 511 },
    { "pad_a", &gPcConfig.padBind[0], 0, 127 },
    { "pad_b", &gPcConfig.padBind[1], 0, 127 },
    { "pad_select", &gPcConfig.padBind[2], 0, 127 },
    { "pad_start", &gPcConfig.padBind[3], 0, 127 },
    { "pad_right", &gPcConfig.padBind[4], 0, 127 },
    { "pad_left", &gPcConfig.padBind[5], 0, 127 },
    { "pad_up", &gPcConfig.padBind[6], 0, 127 },
    { "pad_down", &gPcConfig.padBind[7], 0, 127 },
    { "pad_r", &gPcConfig.padBind[8], 0, 127 },
    { "pad_l", &gPcConfig.padBind[9], 0, 127 },
};

#define KEY_COUNT (int)(sizeof(sKeys) / sizeof(sKeys[0]))

/* The values as last given to PcConfigWrite, and whether the file has them */
static int sSaved[KEY_COUNT];
static volatile int sSavedValid;

void PcConfigLoad(const char* dir)
{
    char line[256];
    FILE* f;
    int found = 0, i;

    PcConfigResetControls();
    snprintf(sConfigPath, sizeof(sConfigPath), "%smzm.ini", dir ? dir : "");
    f = fopen(sConfigPath, "r");
    if (f == NULL)
        return;

    while (fgets(line, sizeof(line), f))
    {
        char* eq = strchr(line, '=');
        char* name = line;
        char* end;

        if (eq == NULL || line[0] == '#' || line[0] == ';')
            continue;

        /* Trim the key */
        *eq = '\0';
        while (*name == ' ' || *name == '\t')
            name++;
        end = name + strlen(name);
        while (end > name && (end[-1] == ' ' || end[-1] == '\t'))
            *--end = '\0';

        for (i = 0; i < KEY_COUNT; i++)
        {
            if (strcmp(name, sKeys[i].name) == 0)
            {
                int value = atoi(eq + 1);

                if (value < sKeys[i].min)
                    value = sKeys[i].min;
                if (value > sKeys[i].max)
                    value = sKeys[i].max;
                *sKeys[i].value = value;
                found++;
            }
        }
    }
    fclose(f);

    /* A file with every setting needs no writing until one changes */
    for (i = 0; i < KEY_COUNT; i++)
        sSaved[i] = *sKeys[i].value;
    sSavedValid = found == KEY_COUNT;
}

/* Writes sSaved to the file (on the 3DS, on a thread of its own) */
static void PcConfigWrite(void)
{
    FILE* f;
    int i, ok;
    char tempPath[sizeof(sConfigPath) + 4];

    /* Written apart then renamed, so a failed write never leaves half a file */
    snprintf(tempPath, sizeof(tempPath), "%s.tmp", sConfigPath);
    f = fopen(tempPath, "w");
    if (f == NULL)
    {
        fprintf(stderr, "config: could not write %s\n", tempPath);
        sSavedValid = 0;
        return;
    }

    fprintf(f, "# Metroid Zero Mission PC settings (also editable from the in-game menu, Esc)\n");
    fprintf(f, "# widescreen: extra pixels on each side of the screen (0 = GBA, 22 = 16:9)\n");
    fprintf(f, "# filter: 0 = none, 1 = smooth (xBR style), 2 = scanlines, 3 = LCD grid\n");
    fprintf(f, "# resolution: 0 x 0 = automatic\n");
    fprintf(f, "# language: 0 = the system's, 1 = English, 2 = German, 3 = French, 4 = Italian, 5 = Spanish\n");
    fprintf(f, "# key_*: keyboard scancodes, pad_*: gamepad buttons (100 / 101: left / right trigger)\n");
    for (i = 0; i < KEY_COUNT; i++)
    {
        char name[32] = "";

        /* The name of the key / button, as a reminder (only the number is read) */
        if (strncmp(sKeys[i].name, "key_", 4) == 0)
            PcHostInputName(PC_INPUT_KEYBOARD, sSaved[i], name, sizeof(name));
        else if (strncmp(sKeys[i].name, "pad_", 4) == 0)
            PcHostInputName(PC_INPUT_GAMEPAD, sSaved[i], name, sizeof(name));

        if (name[0] != '\0')
            fprintf(f, "%s = %d  # %s\n", sKeys[i].name, sSaved[i], name);
        else
            fprintf(f, "%s = %d\n", sKeys[i].name, sSaved[i]);
    }
    ok = !ferror(f);
    ok = fclose(f) == 0 && ok;
    if (ok)
    {
        remove(sConfigPath);
        ok = rename(tempPath, sConfigPath) == 0;
    }
    if (!ok)
    {
        fprintf(stderr, "config: could not write %s\n", sConfigPath);
        remove(tempPath);
        sSavedValid = 0;
    }
}

/* Saves the settings, if any changed since the last time */
void PcConfigSave(void)
{
    int i, same = sSavedValid;

    if (sConfigPath[0] == '\0')
        return;
    for (i = 0; i < KEY_COUNT; i++)
        same = same && sSaved[i] == *sKeys[i].value;
    if (same)
        return;

#ifdef PC_HOST_3DS
    /* The job reads sSaved */
    PcHostBackgroundWait();
#endif
    for (i = 0; i < KEY_COUNT; i++)
        sSaved[i] = *sKeys[i].value;
    sSavedValid = 1;
#ifdef PC_HOST_3DS
    /* The SD takes ~130 ms */
    PcHostBackgroundStart(PcConfigWrite);
#else
    PcConfigWrite();
#endif
}

uint32_t PcRandoFreshSeed(void);

/* Randomizer: seed of a new random game (MZM_RANDO_SEED for the tests) */
uint32_t PcRandoChooseSeed(void)
{
    const char* env = getenv("MZM_RANDO_SEED");

    if (env != NULL)
        return (uint32_t)strtoul(env, NULL, 10);
    if (gPcConfig.randoSeed != 0)
        return (uint32_t)gPcConfig.randoSeed;

    return PcRandoFreshSeed();
}

/* A new seed, never 0 (that means "a new one each time" in the settings) */
uint32_t PcRandoFreshSeed(void)
{
    static uint32_t sCounter;

    return ((uint32_t)time(NULL) * 2654435761u ^ (uint32_t)clock() ^ ++sCounter * 40503u) % 999999999u + 1;
}

/* Randomizer: what a new random game shuffles */
int32_t PcRandoChoosePool(void)
{
    return gPcConfig.randoPool;
}

/* Randomizer: whether a new random game keeps the hint statues standing */
int32_t PcRandoChooseHints(void)
{
    return gPcConfig.randoHints;
}
