/*
 * Options menu of the PC port: an overlay drawn over the paused game (Esc / F1, or the
 * gamepad's Guide button). Changes apply right away and are saved to mzm.ini.
 */
#include <stdio.h>
#include <string.h>
#include "pc_platform.h"
#include "pc_menu_view.h"

/* ---------------------------------------------------------------- Font */

#define GLYPH_W 5
#define GLYPH_H 7
#define CHAR_ADVANCE 6

struct PcGlyph {
    char c;
    const char* rows[GLYPH_H];
};

static const struct PcGlyph sGlyphs[] = {
    { 'A', { "01110", "10001", "10001", "11111", "10001", "10001", "10001" } },
    { 'B', { "11110", "10001", "10001", "11110", "10001", "10001", "11110" } },
    { 'C', { "01110", "10001", "10000", "10000", "10000", "10001", "01110" } },
    { 'D', { "11110", "10001", "10001", "10001", "10001", "10001", "11110" } },
    { 'E', { "11111", "10000", "10000", "11110", "10000", "10000", "11111" } },
    { 'F', { "11111", "10000", "10000", "11110", "10000", "10000", "10000" } },
    { 'G', { "01110", "10001", "10000", "10111", "10001", "10001", "01111" } },
    { 'H', { "10001", "10001", "10001", "11111", "10001", "10001", "10001" } },
    { 'I', { "01110", "00100", "00100", "00100", "00100", "00100", "01110" } },
    { 'J', { "00111", "00010", "00010", "00010", "00010", "10010", "01100" } },
    { 'K', { "10001", "10010", "10100", "11000", "10100", "10010", "10001" } },
    { 'L', { "10000", "10000", "10000", "10000", "10000", "10000", "11111" } },
    { 'M', { "10001", "11011", "10101", "10101", "10001", "10001", "10001" } },
    { 'N', { "10001", "10001", "11001", "10101", "10011", "10001", "10001" } },
    { 'O', { "01110", "10001", "10001", "10001", "10001", "10001", "01110" } },
    { 'P', { "11110", "10001", "10001", "11110", "10000", "10000", "10000" } },
    { 'Q', { "01110", "10001", "10001", "10001", "10101", "10010", "01101" } },
    { 'R', { "11110", "10001", "10001", "11110", "10100", "10010", "10001" } },
    { 'S', { "01111", "10000", "10000", "01110", "00001", "00001", "11110" } },
    { 'T', { "11111", "00100", "00100", "00100", "00100", "00100", "00100" } },
    { 'U', { "10001", "10001", "10001", "10001", "10001", "10001", "01110" } },
    { 'V', { "10001", "10001", "10001", "10001", "10001", "01010", "00100" } },
    { 'W', { "10001", "10001", "10001", "10101", "10101", "10101", "01010" } },
    { 'X', { "10001", "10001", "01010", "00100", "01010", "10001", "10001" } },
    { 'Y', { "10001", "10001", "01010", "00100", "00100", "00100", "00100" } },
    { 'Z', { "11111", "00001", "00010", "00100", "01000", "10000", "11111" } },
    { '0', { "01110", "10001", "10011", "10101", "11001", "10001", "01110" } },
    { '1', { "00100", "01100", "00100", "00100", "00100", "00100", "01110" } },
    { '2', { "01110", "10001", "00001", "00010", "00100", "01000", "11111" } },
    { '3', { "11111", "00010", "00100", "00010", "00001", "10001", "01110" } },
    { '4', { "00010", "00110", "01010", "10010", "11111", "00010", "00010" } },
    { '5', { "11111", "10000", "11110", "00001", "00001", "10001", "01110" } },
    { '6', { "00110", "01000", "10000", "11110", "10001", "10001", "01110" } },
    { '7', { "11111", "00001", "00010", "00100", "01000", "01000", "01000" } },
    { '8', { "01110", "10001", "10001", "01110", "10001", "10001", "01110" } },
    { '9', { "01110", "10001", "10001", "01111", "00001", "00010", "01100" } },
    { ':', { "00000", "01100", "01100", "00000", "01100", "01100", "00000" } },
    { '%', { "11000", "11001", "00010", "00100", "01000", "10011", "00011" } },
    { '.', { "00000", "00000", "00000", "00000", "00000", "01100", "01100" } },
    { '-', { "00000", "00000", "00000", "11111", "00000", "00000", "00000" } },
    { '<', { "00010", "00100", "01000", "10000", "01000", "00100", "00010" } },
    { '>', { "01000", "00100", "00010", "00001", "00010", "00100", "01000" } },
    { '/', { "00001", "00001", "00010", "00100", "01000", "10000", "10000" } },
    { '!', { "00100", "00100", "00100", "00100", "00100", "00000", "00100" } },
    { '?', { "01110", "10001", "00001", "00010", "00100", "00000", "00100" } },
    { '(', { "00010", "00100", "01000", "01000", "01000", "00100", "00010" } },
    { ')', { "01000", "00100", "00010", "00010", "00010", "00100", "01000" } },
};

static const struct PcGlyph* PcFindGlyph(char c)
{
    size_t i;

    if (c >= 'a' && c <= 'z')
        c = (char)(c - 'a' + 'A');

    for (i = 0; i < sizeof(sGlyphs) / sizeof(sGlyphs[0]); i++)
        if (sGlyphs[i].c == c)
            return &sGlyphs[i];
    return NULL;
}

void PcDrawTextScaled(uint32_t* dst, int pitch, int w, int h, int x, int y, const char* text, uint32_t color, int scale)
{
    for (; *text; text++, x += CHAR_ADVANCE * scale)
    {
        const struct PcGlyph* glyph = PcFindGlyph(*text);
        int gx, gy;

        if (glyph == NULL)
            continue;

        for (gy = 0; gy < GLYPH_H * scale; gy++)
        {
            for (gx = 0; gx < GLYPH_W * scale; gx++)
            {
                int px = x + gx, py = y + gy;

                if (glyph->rows[gy / scale][gx / scale] != '1')
                    continue;
                if (px < 0 || py < 0 || px >= w || py >= h)
                    continue;
                dst[py * pitch + px] = color;
                /* Drop shadow */
                if (px + 1 < w && py + 1 < h && dst[(py + 1) * pitch + px + 1] != color)
                    dst[(py + 1) * pitch + px + 1] = 0xFF000000;
            }
        }
    }
}

int PcTextWidthScaled(const char* text, int scale)
{
    return ((int)strlen(text) * CHAR_ADVANCE - 1) * scale;
}

/* The canvas PcMenuDraw draws into, and how many times bigger it draws */
static int sDrawW = GBA_SCREEN_W, sDrawH = GBA_SCREEN_H, sDrawScale = 1;

static void PcDrawText(uint32_t* dst, int x, int y, const char* text, uint32_t color)
{
    PcDrawTextScaled(dst, sDrawW, sDrawW, sDrawH, x, y, text, color, sDrawScale);
}

static int PcTextWidth(const char* text)
{
    return PcTextWidthScaled(text, sDrawScale);
}

/* ---------------------------------------------------------------- Menu */

#define COLOR_TEXT     0xFFE8E8E8
#define COLOR_DIM      0xFF909090
#define COLOR_SELECTED 0xFF40D0FF  /* ABGR: amber */
#define COLOR_TITLE    0xFF60E060
#define COLOR_PANEL    0xFF301808
#define COLOR_BORDER   0xFFA06030

enum PcMenuItem {
    ITEM_RESUME,
    ITEM_SCREEN,
    ITEM_FILTER,
    ITEM_COLOR,
    ITEM_MODE,
    ITEM_RESOLUTION,
    ITEM_VOLUME,
    ITEM_LANGUAGE,
    ITEM_QUIT,
    ITEM_TITLE,
    ITEM_BACK,
    ITEM_RESET_CONTROLS,
    ITEM_CONTROLS,
    ITEM_RANDOMIZER,
    ITEM_RANDO_SEED,
    ITEM_RANDO_POOL,
    ITEM_RANDO_HINTS,
    ITEM_RANDO_CURRENT,
    ITEM_RANDO_START,
    ITEM_COUNT,
    /* ITEM_BIND + PC_KEY bit: the control of one GBA key */
    ITEM_BIND = 100
};

/* Items of each section: the full menu (Esc), and the ones opened from the game's options */
static const int sItemsAll[] = {
    ITEM_RESUME, ITEM_SCREEN, ITEM_FILTER, ITEM_COLOR, ITEM_MODE, ITEM_RESOLUTION, ITEM_VOLUME, ITEM_LANGUAGE,
    ITEM_CONTROLS, ITEM_RANDOMIZER, ITEM_TITLE, ITEM_QUIT,
};
static const int sItemsVideo[] = {
    ITEM_SCREEN, ITEM_FILTER, ITEM_COLOR, ITEM_MODE, ITEM_RESOLUTION, ITEM_BACK,
};
static const int sItemsAudio[] = {
    ITEM_VOLUME, ITEM_BACK,
};
static const int sItemsLanguage[] = {
    ITEM_LANGUAGE, ITEM_BACK,
};
static const int sItemsControls[] = {
    ITEM_BIND + 6, ITEM_BIND + 7, ITEM_BIND + 5, ITEM_BIND + 4, ITEM_BIND + 0, ITEM_BIND + 1,
    ITEM_BIND + 9, ITEM_BIND + 8, ITEM_BIND + 3, ITEM_BIND + 2, ITEM_RESET_CONTROLS, ITEM_BACK,
};

static const int sItemsRandomizer[] = {
    ITEM_RANDO_SEED, ITEM_RANDO_POOL, ITEM_RANDO_HINTS, ITEM_RANDO_CURRENT, ITEM_BACK,
};
static const int sItemsRandomizerStart[] = {
    ITEM_RANDO_SEED, ITEM_RANDO_POOL, ITEM_RANDO_HINTS, ITEM_RANDO_START, ITEM_BACK,
};

/* Names of the GBA keys, by bit */
static const char* const sGbaKeyNames[PC_KEY_COUNT] = {
    "A", "B", "SELECT", "START", "DERECHA", "IZQUIERDA", "ARRIBA", "ABAJO", "R", "L",
};

struct PcMenuSectionInfo {
    const char* title;
    const int* items;
    int count;
};

static const struct PcMenuSectionInfo sSections[] = {
    [PC_MENU_SECTION_ALL] = { "OPCIONES", sItemsAll, (int)(sizeof(sItemsAll) / sizeof(sItemsAll[0])) },
    [PC_MENU_SECTION_VIDEO] = { "VIDEO", sItemsVideo, (int)(sizeof(sItemsVideo) / sizeof(sItemsVideo[0])) },
    [PC_MENU_SECTION_AUDIO] = { "AUDIO", sItemsAudio, (int)(sizeof(sItemsAudio) / sizeof(sItemsAudio[0])) },
    [PC_MENU_SECTION_LANGUAGE] = { "IDIOMA", sItemsLanguage, (int)(sizeof(sItemsLanguage) / sizeof(sItemsLanguage[0])) },
    [PC_MENU_SECTION_CONTROLS] = { "CONTROLES", sItemsControls, (int)(sizeof(sItemsControls) / sizeof(sItemsControls[0])) },
    [PC_MENU_SECTION_RANDOMIZER] = { "RANDOMIZER", sItemsRandomizer,
        (int)(sizeof(sItemsRandomizer) / sizeof(sItemsRandomizer[0])) },
    [PC_MENU_SECTION_RANDOMIZER_START] = { "PARTIDA ALEATORIA", sItemsRandomizerStart,
        (int)(sizeof(sItemsRandomizerStart) / sizeof(sItemsRandomizerStart[0])) },
};

/* What the randomizer shuffles (enum PcRandoPool) */
static const char* const sRandoPoolNames[] = {
    "TODO MEZCLADO", "SEPARADO", "SOLO HABILIDADES", "SOLO TANQUES",
};
#define RANDO_POOL_COUNT (int)(sizeof(sRandoPoolNames) / sizeof(sRandoPoolNames[0]))
#define RANDO_SEED_DIGITS 9

struct PcWideChoice {
    int margin;
    int scale;  /* 3DS: enlarged 1.5x */
    const char* name;
};

static const struct PcWideChoice sWideChoices[] = {
#ifdef PC_HOST_3DS
    { PC_3DS_SCALED_MARGIN, 1, "COMPLETA" },
    { 0, 1, "GBA X1.5" },
    { 80, 0, "ANCHA X1" },
    { 0, 0, "GBA X1" },
#else
    { 0, 0, "GBA 3:2" },
    { 8, 0, "16:10" },
    { 22, 0, "16:9" },
    { 66, 0, "21:9" },
#endif
};

#define WIDE_CHOICE_COUNT (int)(sizeof(sWideChoices) / sizeof(sWideChoices[0]))

static const char* const sFilterNames[PC_FILTER_COUNT] = {
    "NINGUNO", "SUAVE (XBR)", "SCANLINES", "LCD",
};

static int sOpen;
/* Index in the section's items */
static int sSelected;
/* First item shown, when the section has more than fit */
static int sScroll;
/* The item waiting for a confirmation (ITEM_QUIT, ITEM_TITLE), or 0 */
static int sConfirm;
/* Frames left pressing the game's soft reset keys (back to the title) */
static int sSoftResetFrames;
static const struct PcMenuSectionInfo* sSection = &sSections[PC_MENU_SECTION_ALL];
/* Items shown: the section's, without the ones this version of the game has no use for */
static int sItems[16];
static int sItemCount;
/* GBA key bit waiting for a key / button, or -1 */
static int sWaitingBind = -1;
/* Section to go back to from the controls (they open from the full menu too) */
static int sReturnSection = -1;
static int sReturnSelected;
/* Digit of the seed being edited (0 = leftmost), or -1 */
static int sSeedDigit = -1;
/* The randomizer section closed with START */
static int sRandoStart;

static const char* const sLanguageNames[] = {
    "SISTEMA", "ENGLISH", "DEUTSCH", "FRANCAIS", "ITALIANO", "ESPANOL",
};

void PcMenuOpenSection(int section)
{
    int i;

    if (section < 0 || section >= (int)(sizeof(sSections) / sizeof(sSections[0])))
        section = PC_MENU_SECTION_ALL;

    sSection = &sSections[section];
    sItemCount = 0;
    for (i = 0; i < sSection->count; i++)
    {
        uint32_t seed;

        if (sSection->items[i] == ITEM_LANGUAGE && PcGameLanguageCount() <= 1)
            continue;
#ifdef PC_HOST_3DS
        /* Windows and resolutions: the PC's */
        if (sSection->items[i] == ITEM_MODE || sSection->items[i] == ITEM_RESOLUTION)
            continue;
#endif
        if (sSection->items[i] == ITEM_RANDO_CURRENT && !PcGameRandoSeed(&seed))
            continue;
        sItems[sItemCount++] = sSection->items[i];
    }
    sOpen = 1;
    sSelected = 0;
    sScroll = 0;
    sConfirm = 0;
    sWaitingBind = -1;
    sReturnSection = -1;
    sSeedDigit = -1;
    sRandoStart = 0;
}

int PcMenuTakeRandoStart(void)
{
    int start = sRandoStart;

    sRandoStart = 0;
    return start;
}

/* Changes one digit of the seed (a seed of 0 means a new one each time) */
static void PcMenuChangeSeedDigit(int delta)
{
    int power = 1;
    int digit;
    int i;

    for (i = 0; i < RANDO_SEED_DIGITS - 1 - sSeedDigit; i++)
        power *= 10;
    digit = gPcConfig.randoSeed / power % 10;
    gPcConfig.randoSeed += ((digit + delta + 10) % 10 - digit) * power;
}

int PcMenuIsWaitingBind(void)
{
    return sOpen && sWaitingBind >= 0;
}

/* Assigns a key / button to the GBA key waiting for one; the GBA key that had it gets the old one */
void PcMenuBind(int device, int code)
{
    int* binds = device == PC_INPUT_GAMEPAD ? gPcConfig.padBind : gPcConfig.keyBind;
    int i;

    if (sWaitingBind < 0)
        return;

    if (code >= 0)
    {
        for (i = 0; i < PC_KEY_COUNT; i++)
            if (i != sWaitingBind && binds[i] == code)
                binds[i] = binds[sWaitingBind];
        binds[sWaitingBind] = code;
        PcConfigSave();
    }
    sWaitingBind = -1;
}

void PcMenuOpen(void)
{
    PcMenuOpenSection(PC_MENU_SECTION_ALL);
}

/* The game's buttons (GBA bits), with the soft reset keys while going back to the title */
uint16_t PcMenuGameKeys(uint16_t keys)
{
    if (sSoftResetFrames == 0)
        return keys;
    sSoftResetFrames--;
    return keys | 0x000F; /* A, B, SELECT, START */
}

int PcMenuIsOpen(void)
{
    return sOpen;
}

static void PcMenuClose(void)
{
    /* The controls opened from the full menu go back to it */
    if (sReturnSection >= 0)
    {
        int selected = sReturnSelected;

        PcMenuOpenSection(sReturnSection);
        sSelected = selected;
        PcConfigSave();
        return;
    }

    sOpen = 0;
    PcConfigSave();
}

static int PcWideChoiceIndex(void)
{
    int i;

    for (i = 0; i < WIDE_CHOICE_COUNT; i++)
        if (sWideChoices[i].margin == gPcConfig.wideMargin && sWideChoices[i].scale == gPcConfig.scale)
            return i;
    return -1;
}

/* Changes the selected setting by +1 / -1 */
static void PcMenuChange(int delta)
{
    int index;

    switch (sItems[sSelected])
    {
        case ITEM_SCREEN:
            index = PcWideChoiceIndex();
            if (index < 0)
                index = 2;
            else
                index = (index + delta + WIDE_CHOICE_COUNT) % WIDE_CHOICE_COUNT;
            gPcConfig.wideMargin = sWideChoices[index].margin;
#ifdef PC_HOST_3DS
            gPcConfig.scale = sWideChoices[index].scale;
#endif
            PcSetWideMargin(gPcConfig.wideMargin);
            break;

        case ITEM_FILTER:
            gPcConfig.filter = (gPcConfig.filter + delta + PC_FILTER_COUNT) % PC_FILTER_COUNT;
            break;

        case ITEM_COLOR:
            gPcConfig.colorCorrection = !gPcConfig.colorCorrection;
            break;

        case ITEM_MODE:
            gPcConfig.fullscreen = !gPcConfig.fullscreen;
            break;

        case ITEM_RESOLUTION:
        {
            /* Automatic first, then the screen's resolutions */
            int count = PcHostResolutionCount();
            int current = 0;
            int i;

            for (i = 0; i < count; i++)
            {
                int w, h;

                PcHostGetResolution(i, &w, &h);
                if (w == gPcConfig.resolutionW && h == gPcConfig.resolutionH)
                    current = i + 1;
            }
            current = (current + delta + count + 1) % (count + 1);
            if (current == 0)
            {
                gPcConfig.resolutionW = 0;
                gPcConfig.resolutionH = 0;
            }
            else
            {
                PcHostGetResolution(current - 1, &gPcConfig.resolutionW, &gPcConfig.resolutionH);
            }
            break;
        }

        case ITEM_LANGUAGE:
            gPcConfig.language = (gPcConfig.language + delta + PcGameLanguageCount() + 1) % (PcGameLanguageCount() + 1);
            break;

        case ITEM_RANDO_SEED:
        {
            /* A new one each time, or a fixed one: the current game's, or a new one */
            uint32_t seed;

            if (gPcConfig.randoSeed != 0)
                gPcConfig.randoSeed = 0;
            else if (PcGameRandoSeed(&seed) && seed != 0)
                gPcConfig.randoSeed = (int)seed;
            else
                gPcConfig.randoSeed = (int)PcRandoFreshSeed();
            return;
        }

        case ITEM_RANDO_POOL:
            gPcConfig.randoPool = (gPcConfig.randoPool + delta + RANDO_POOL_COUNT) % RANDO_POOL_COUNT;
            return;

        case ITEM_RANDO_HINTS:
            gPcConfig.randoHints = !gPcConfig.randoHints;
            return;

        case ITEM_VOLUME:
            gPcConfig.volume += delta * 10;
            if (gPcConfig.volume < 0)
                gPcConfig.volume = 0;
            if (gPcConfig.volume > 100)
                gPcConfig.volume = 100;
            break;

        default:
            return;
    }

    PcHostApplyConfig();
}

void PcMenuInput(int input)
{
    if (!sOpen)
        return;

    /* The host gives the next key / button to PcMenuBind */
    if (sWaitingBind >= 0)
        return;

    /* Editing the seed: up / down change the digit, left / right move to another */
    if (sSeedDigit >= 0)
    {
        if (input == PC_MENU_UP)
            PcMenuChangeSeedDigit(1);
        else if (input == PC_MENU_DOWN)
            PcMenuChangeSeedDigit(-1);
        else if (input == PC_MENU_LEFT && sSeedDigit > 0)
            sSeedDigit--;
        else if (input == PC_MENU_RIGHT && sSeedDigit < RANDO_SEED_DIGITS - 1)
            sSeedDigit++;
        else if (input == PC_MENU_ACCEPT || input == PC_MENU_BACK)
            sSeedDigit = -1;
        return;
    }

    if (sConfirm)
    {
        if (input == PC_MENU_ACCEPT && sConfirm == ITEM_QUIT)
        {
            PcConfigSave();
            PcHostRequestQuit();
            sOpen = 0;
        }
        else if (input == PC_MENU_ACCEPT)
        {
            /* Back to the title: the game's own soft reset (A + B + START + SELECT) */
            sSoftResetFrames = 4;
            sConfirm = 0;
            PcMenuClose();
        }
        else if (input == PC_MENU_BACK)
        {
            sConfirm = 0;
        }
        return;
    }

    switch (input)
    {
        case PC_MENU_UP:
            sSelected = (sSelected + sItemCount - 1) % sItemCount;
            break;

        case PC_MENU_DOWN:
            sSelected = (sSelected + 1) % sItemCount;
            break;

        case PC_MENU_LEFT:
            PcMenuChange(-1);
            break;

        case PC_MENU_RIGHT:
            PcMenuChange(1);
            break;

        case PC_MENU_ACCEPT:
            if (sItems[sSelected] == ITEM_RESUME || sItems[sSelected] == ITEM_BACK)
                PcMenuClose();
            else if (sItems[sSelected] == ITEM_QUIT || sItems[sSelected] == ITEM_TITLE)
                sConfirm = sItems[sSelected];
            else if (sItems[sSelected] >= ITEM_BIND)
                sWaitingBind = sItems[sSelected] - ITEM_BIND;
            else if (sItems[sSelected] == ITEM_RESET_CONTROLS)
            {
                PcConfigResetControls();
                PcConfigSave();
            }
            else if (sItems[sSelected] == ITEM_CONTROLS || sItems[sSelected] == ITEM_RANDOMIZER)
            {
                int selected = sSelected;

                PcMenuOpenSection(sItems[sSelected] == ITEM_CONTROLS ? PC_MENU_SECTION_CONTROLS :
                    PC_MENU_SECTION_RANDOMIZER);
                sReturnSection = PC_MENU_SECTION_ALL;
                sReturnSelected = selected;
            }
            else if (sItems[sSelected] == ITEM_RANDO_SEED)
            {
                /* A fixed seed: edit it digit by digit */
                if (gPcConfig.randoSeed == 0)
                    PcMenuChange(1);
                sSeedDigit = RANDO_SEED_DIGITS - 1;
            }
            else if (sItems[sSelected] == ITEM_RANDO_START)
            {
                PcMenuClose();
                sRandoStart = 1;
            }
            else if (sItems[sSelected] == ITEM_RANDO_CURRENT)
                ;
            else
                PcMenuChange(1);
            break;

        case PC_MENU_BACK:
            PcMenuClose();
            break;
    }
}

static void PcMenuItemText(int item, char* label, char* value, size_t size)
{
    int index;

    value[0] = '\0';
    switch (item)
    {
        case ITEM_RESUME:
            snprintf(label, size, "CONTINUAR");
            break;

        case ITEM_SCREEN:
            snprintf(label, size, "PANTALLA");
            index = PcWideChoiceIndex();
            if (index >= 0)
                snprintf(value, size, "%s", sWideChoices[index].name);
            else
                snprintf(value, size, "%d PX", gPcConfig.wideMargin);
            break;

        case ITEM_FILTER:
            snprintf(label, size, "FILTRO");
            snprintf(value, size, "%s", sFilterNames[gPcConfig.filter]);
            break;

        case ITEM_COLOR:
            snprintf(label, size, "COLOR GBA");
            snprintf(value, size, "%s", gPcConfig.colorCorrection ? "SI" : "NO");
            break;

        case ITEM_MODE:
            snprintf(label, size, "MODO");
            snprintf(value, size, "%s", gPcConfig.fullscreen ? "PANTALLA COMPLETA" : "VENTANA");
            break;

        case ITEM_RESOLUTION:
            snprintf(label, size, "RESOLUCION");
            if (gPcConfig.resolutionW == 0)
                snprintf(value, size, "AUTO");
            else
                snprintf(value, size, "%dX%d", gPcConfig.resolutionW, gPcConfig.resolutionH);
            break;

        case ITEM_VOLUME:
            snprintf(label, size, "VOLUMEN");
            snprintf(value, size, "%d%%", gPcConfig.volume);
            break;

        case ITEM_LANGUAGE:
            snprintf(label, size, "IDIOMA");
            snprintf(value, size, "%s", sLanguageNames[gPcConfig.language]);
            break;

        case ITEM_QUIT:
            snprintf(label, size, "SALIR DEL JUEGO");
            break;

        case ITEM_TITLE:
            snprintf(label, size, "VOLVER AL TITULO");
            break;

        case ITEM_BACK:
            snprintf(label, size, "VOLVER");
            break;

        case ITEM_RESET_CONTROLS:
            snprintf(label, size, "RESTABLECER");
            break;

        case ITEM_CONTROLS:
            snprintf(label, size, "CONTROLES");
            break;

        case ITEM_RANDOMIZER:
            snprintf(label, size, "RANDOMIZER");
            break;

        case ITEM_RANDO_SEED:
            snprintf(label, size, "SEMILLA");
            if (gPcConfig.randoSeed == 0)
                snprintf(value, size, "NUEVA CADA VEZ");
            else
                snprintf(value, size, "%09d", gPcConfig.randoSeed);
            break;

        case ITEM_RANDO_POOL:
            snprintf(label, size, "MEZCLA");
            snprintf(value, size, "%s", sRandoPoolNames[gPcConfig.randoPool % RANDO_POOL_COUNT]);
            break;

        case ITEM_RANDO_HINTS:
            snprintf(label, size, "ESTATUAS DE PISTAS");
            snprintf(value, size, "%s", gPcConfig.randoHints ? "DE PIE" : "SENTADAS");
            break;

        case ITEM_RANDO_CURRENT:
        {
            uint32_t seed = 0;

            PcGameRandoSeed(&seed);
            snprintf(label, size, "PARTIDA ACTUAL");
            snprintf(value, size, "%09u", (unsigned)seed);
            break;
        }

        case ITEM_RANDO_START:
            snprintf(label, size, "COMENZAR");
            break;

        default:
            if (item >= ITEM_BIND && item < ITEM_BIND + PC_KEY_COUNT)
            {
                int bit = item - ITEM_BIND;
                char key[24], pad[24];

                snprintf(label, size, "%s", sGbaKeyNames[bit]);
                if (sWaitingBind == bit)
                {
                    snprintf(value, size, "...");
                }
                else
                {
                    PcHostInputName(PC_INPUT_KEYBOARD, gPcConfig.keyBind[bit], key, sizeof(key));
                    PcHostInputName(PC_INPUT_GAMEPAD, gPcConfig.padBind[bit], pad, sizeof(pad));
                    snprintf(value, size, "%.12s / %.10s", key, pad);
                }
            }
            break;
    }
}

static void PcFillRect(uint32_t* dst, int x, int y, int w, int h, uint32_t color)
{
    int i, j;

    for (j = y; j < y + h; j++)
        for (i = x; i < x + w; i++)
            if (i >= 0 && j >= 0 && i < sDrawW && j < sDrawH)
                dst[j * sDrawW + i] = color;
}

/* What the menu shows now, for a host that draws it its own way: at most `rows` items, scrolled to
   the selected one */
void PcMenuGetView(struct PcMenuView* view, int rows)
{
    int i;

    memset(view, 0, sizeof(*view));
    view->title = sSection->title;
    if (sConfirm)
    {
        int quit = sConfirm == ITEM_QUIT;

        view->question = quit ? "¿Salir del juego?" : "¿Volver al título?";
        view->note = "Lo no guardado se pierde";
        view->hint = quit ? "A: SALIR   B: VOLVER" : "A: ACEPTAR   B: VOLVER";
        return;
    }
    if (rows > PC_MENU_VIEW_ROWS)
        rows = PC_MENU_VIEW_ROWS;
    if (sSelected < sScroll)
        sScroll = sSelected;
    if (sSelected >= sScroll + rows)
        sScroll = sSelected - rows + 1;
    view->rows = sItemCount - sScroll < rows ? sItemCount - sScroll : rows;
    view->moreAbove = sScroll > 0;
    view->moreBelow = sScroll + view->rows < sItemCount;
    for (i = 0; i < view->rows; i++)
    {
        struct PcMenuViewRow* row = &view->row[i];
        int item = sScroll + i;

        PcMenuItemText(sItems[item], row->label, row->value, sizeof(row->label));
        row->selected = item == sSelected;
        row->arrows = row->selected && row->value[0] != '\0' && sItems[item] < ITEM_BIND && sSeedDigit < 0 &&
            sItems[item] != ITEM_RANDO_CURRENT;
        row->digit = row->selected ? sSeedDigit : -1;
    }
    view->hint = "<> CAMBIAR   B: VOLVER";
    if (sSeedDigit >= 0)
        view->hint = "ARRIBA/ABAJO   <> MOVER";
    else if (sSection == &sSections[PC_MENU_SECTION_CONTROLS])
        view->hint = "B: VOLVER";
}

void PcMenuDraw(uint32_t* dst)
{
    PcMenuDrawSized(dst, gPcScreenW, GBA_SCREEN_H);
}

/* The menu on a w x h canvas: twice as big on one of 320 x 240 or more (the 3DS bottom screen) */
void PcMenuDrawSized(uint32_t* dst, int w, int h)
{
    const int S = (w >= 320 && h >= 240) ? 2 : 1;
    /* Twice as big: a panel as wide as the screen, the items that fit, scrolled to the selected one.
       Else long lists (controls) get tighter lines and a wider panel */
    const int spacing = S == 2 ? 20 : (sItemCount > 9 ? 9 : 12);
    const int itemsTop = S == 2 ? 30 : 22;
    const int bottomH = S == 2 ? 26 : 14;
    const int fit = S == 2 ? (h - 4 - itemsTop - bottomH) / spacing : sItemCount;
    const int shown = sItemCount < fit ? sItemCount : fit;
    const int panelW = S == 2 ? w - 4 :
        (sSection == &sSections[PC_MENU_SECTION_CONTROLS] ? (w - 8 < 236 ? w - 8 : 236) : 200);
    const int panelH = itemsTop + bottomH + spacing * shown;
    const int panelX = (w - panelW) / 2;
    const int panelY = (h - panelH) / 2;
    int i, y;

    sDrawW = w;
    sDrawH = h;
    sDrawScale = S;
    if (sSelected < sScroll)
        sScroll = sSelected;
    if (sSelected >= sScroll + shown)
        sScroll = sSelected - shown + 1;

    /* Darken the paused game (on the 3DS the GPU does it, under a transparent menu frame) */
#ifndef PC_HOST_3DS
    for (i = 0; i < w * h; i++)
    {
        uint32_t p = dst[i];
        dst[i] = 0xFF000000 | ((p >> 2) & 0x3F3F3F);
    }
#else
    (void)i;
#endif

    PcFillRect(dst, panelX - 1, panelY - 1, panelW + 2, panelH + 2, COLOR_BORDER);
    PcFillRect(dst, panelX, panelY, panelW, panelH, COLOR_PANEL);

    PcDrawText(dst, panelX + (panelW - PcTextWidth(sSection->title)) / 2, panelY + 6 * S, sSection->title, COLOR_TITLE);

    if (sConfirm)
    {
        int quit = sConfirm == ITEM_QUIT;
        const char* question = quit ? "SALIR DEL JUEGO?" : "VOLVER AL TITULO?";
#ifdef PC_HOST_3DS
        const char* hint = quit ? "A: SALIR   B: VOLVER" : "A: ACEPTAR   B: VOLVER";
#else
        const char* hint = quit ? "ACEPTAR: SALIR   ESC: VOLVER" : "ACEPTAR: SI   ESC: VOLVER";
#endif

        PcDrawText(dst, panelX + (panelW - PcTextWidth(question)) / 2, panelY + panelH / 2 - 12 * S, question, COLOR_TEXT);
        PcDrawText(dst, panelX + (panelW - PcTextWidth("LO NO GUARDADO SE PIERDE")) / 2, panelY + panelH / 2 + 2 * S,
            "LO NO GUARDADO SE PIERDE", COLOR_DIM);
        PcDrawText(dst, panelX + (panelW - PcTextWidth(hint)) / 2, panelY + panelH - 14 * S, hint, COLOR_DIM);
        return;
    }

    /* More items above or below: a small arrow on the right */
    if (sScroll > 0)
        for (i = 0; i < 4; i++)
            PcFillRect(dst, panelX + panelW - 12 - i, panelY + itemsTop - 8 + i, 1 + 2 * i, 1, COLOR_DIM);
    if (sScroll + shown < sItemCount)
        for (i = 0; i < 4; i++)
            PcFillRect(dst, panelX + panelW - 12 - i, panelY + itemsTop + spacing * shown + 1 - i, 1 + 2 * i, 1,
                COLOR_DIM);

    for (i = sScroll, y = panelY + itemsTop; i < sScroll + shown; i++, y += spacing)
    {
        char label[32], value[40];
        uint32_t color = i == sSelected ? COLOR_SELECTED : COLOR_TEXT;

        PcMenuItemText(sItems[i], label, value, sizeof(label));

        if (i == sSelected)
            PcDrawText(dst, panelX + 6 * S, y, ">", COLOR_SELECTED);
        PcDrawText(dst, panelX + 14 * S, y, label, color);

        if (value[0] != '\0')
        {
            char shown[48];

            if (i == sSelected && sItems[i] < ITEM_BIND && sSeedDigit < 0 && sItems[i] != ITEM_RANDO_CURRENT)
                snprintf(shown, sizeof(shown), "<%s>", value);
            else
                snprintf(shown, sizeof(shown), "%s", value);
            PcDrawText(dst, panelX + panelW - 8 * S - PcTextWidth(shown), y, shown, color);

            /* The digit of the seed being edited is underlined */
            if (i == sSelected && sSeedDigit >= 0)
            {
                char before[16];
                char digit[2] = { value[sSeedDigit], '\0' };
                int x = panelX + panelW - 8 * S - PcTextWidth(shown);

                snprintf(before, sizeof(before), "%.*s", sSeedDigit, value);
                if (sSeedDigit > 0)
                    x += PcTextWidth(before) + S;
                PcFillRect(dst, x, y + 8 * S, PcTextWidth(digit), S, COLOR_SELECTED);
            }
        }
    }

    {
#ifdef PC_HOST_3DS
        /* The 3DS's buttons, short enough for the menu twice as big */
        const char* hint = "<> CAMBIAR   B: VOLVER";

        if (sSeedDigit >= 0)
            hint = "ARRIBA/ABAJO   <> MOVER";
        else if (sSection == &sSections[PC_MENU_SECTION_CONTROLS])
            hint = "B: VOLVER";
#else
        const char* hint = "<> CAMBIAR   ESC: VOLVER";

        if (sWaitingBind >= 0)
            hint = "PULSA TECLA O BOTON   ESC: CANCELAR";
        else if (sSeedDigit >= 0)
            hint = "ARRIBA/ABAJO: DIGITO   <>: MOVER";
        else if (sSection == &sSections[PC_MENU_SECTION_CONTROLS])
            hint = "ACEPTAR: ASIGNAR   ESC: VOLVER";
#endif
        PcDrawText(dst, panelX + (panelW - PcTextWidth(hint)) / 2, panelY + panelH - (S == 2 ? 20 : 12), hint, COLOR_DIM);
    }
}
