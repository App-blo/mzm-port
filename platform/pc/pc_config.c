/*
 * Settings, kept in mzm.ini next to the game as "key = value" lines.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pc_platform.h"

struct PcConfig gPcConfig = {
    .wideMargin = 22,
    .filter = PC_FILTER_NONE,
    .colorCorrection = 0,
    .fullscreen = 0,
    .resolutionW = 0,
    .resolutionH = 0,
    .volume = 100,
    .language = 0,
};

static char sConfigPath[1024];

struct PcConfigKey {
    const char* name;
    int* value;
    int min;
    int max;
};

static const struct PcConfigKey sKeys[] = {
    { "widescreen", &gPcConfig.wideMargin, 0, (PC_MAX_SCREEN_W - GBA_SCREEN_W) / 2 },
    { "filter", &gPcConfig.filter, 0, PC_FILTER_COUNT - 1 },
    { "color_correction", &gPcConfig.colorCorrection, 0, 1 },
    { "fullscreen", &gPcConfig.fullscreen, 0, 1 },
    { "resolution_width", &gPcConfig.resolutionW, 0, 16384 },
    { "resolution_height", &gPcConfig.resolutionH, 0, 16384 },
    { "volume", &gPcConfig.volume, 0, 100 },
    { "language", &gPcConfig.language, 0, 5 },
};

#define KEY_COUNT (int)(sizeof(sKeys) / sizeof(sKeys[0]))

void PcConfigLoad(const char* dir)
{
    char line[256];
    FILE* f;

    snprintf(sConfigPath, sizeof(sConfigPath), "%smzm.ini", dir ? dir : "");
    f = fopen(sConfigPath, "r");
    if (f == NULL)
        return;

    while (fgets(line, sizeof(line), f))
    {
        char* eq = strchr(line, '=');
        char* name = line;
        char* end;
        int i;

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
            }
        }
    }
    fclose(f);
}

void PcConfigSave(void)
{
    FILE* f;
    int i;

    if (sConfigPath[0] == '\0')
        return;

    f = fopen(sConfigPath, "w");
    if (f == NULL)
    {
        fprintf(stderr, "config: could not write %s\n", sConfigPath);
        return;
    }

    fprintf(f, "# Metroid Zero Mission PC settings (also editable from the in-game menu, Esc)\n");
    fprintf(f, "# widescreen: extra pixels on each side of the screen (0 = GBA, 22 = 16:9)\n");
    fprintf(f, "# filter: 0 = none, 1 = smooth (xBR style), 2 = scanlines, 3 = LCD grid\n");
    fprintf(f, "# resolution: 0 x 0 = automatic\n");
    fprintf(f, "# language: 0 = the system's, 1 = English, 2 = German, 3 = French, 4 = Italian, 5 = Spanish\n");
    for (i = 0; i < KEY_COUNT; i++)
        fprintf(f, "%s = %d\n", sKeys[i].name, *sKeys[i].value);
    fclose(f);
}
