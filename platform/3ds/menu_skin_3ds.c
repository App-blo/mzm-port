/*
 * The options menu in the pause screen's style: its grid, visor frame and bars (pause_wide_3ds.c
 * composes them from the game's graphics), the section's name in the name box, and the items in
 * the game's own message font (with its outline, and the accents of the European version).
 */
#include <stdio.h>
#include <string.h>
#include "pc_platform.h"
#include "pc_menu_view.h"
#include "pause_wide_3ds.h"
#include "data/text_data.h"
#include "data/menus/pause_screen_data.h"

#define W PAUSE_WIDE_W
#define H PAUSE_WIDE_H

/* Layout */
#define ITEMS_Y 26
#define ROW_H 17
#define CURSOR_X 22
#define LABEL_X 32
#define VALUE_RIGHT 294
#define HINT_Y 204
/* The name box holds this many pixels of text as the game draws it; wider names widen it */
#define NAME_BOX_TEXT 44
#define NAME_Y (-1)

/* Colors, as the menu's texture takes them (ABGR) */
#define RGB(c) (0xFF000000 | (((c) & 0xFF) << 16) | ((c) & 0xFF00) | (((c) >> 16) & 0xFF))
#define COLOR_TEXT     RGB(0xF8F8F8)
#define COLOR_SELECTED RGB(0xF8E030)
#define COLOR_VALUE    RGB(0x90D8F0)
#define COLOR_DIM      RGB(0xA8B0B8)
#define COLOR_OUTLINE  RGB(0x101018)
#define COLOR_NAME     RGB(0xF8F858)
#define COLOR_NAME_OUT RGB(0x580058)
#define COLOR_BAND     RGB(0x103848)
#define COLOR_ARROW    RGB(0xF838F8)

static uint16_t sBg[W * H];

/* ---------------------------------------------------------------- The game's font */

/* The character of a (UTF-8) letter in the game's font, and the letter's length */
static int PcGlyphOf(const char* s, int* len)
{
    unsigned char c = (unsigned char)s[0];

    *len = 1;
    if (c == 0xC3 || c == 0xC2)
    {
        static const struct { unsigned char lead, c; uint16_t id; } sAccents[] = {
            { 0xC3, 0xA1, 0x3C1 }, { 0xC3, 0xA9, 0x3C9 }, { 0xC3, 0xAD, 0x3CD }, { 0xC3, 0xB3, 0x3D3 },
            { 0xC3, 0xBA, 0x3DA }, { 0xC3, 0xB1, 0x3D1 }, { 0xC3, 0x81, 0x381 }, { 0xC3, 0x89, 0x389 },
            { 0xC3, 0x8D, 0x38D }, { 0xC3, 0x93, 0x393 }, { 0xC3, 0x9A, 0x39A }, { 0xC3, 0x91, 0x391 },
            { 0xC2, 0xBF, 0x35F }, { 0xC2, 0xA1, 0x341 },
        };
        int i;

        *len = s[1] != '\0' ? 2 : 1;
        for (i = 0; i < (int)(sizeof(sAccents) / sizeof(sAccents[0])); i++)
            if (sAccents[i].lead == c && sAccents[i].c == (unsigned char)s[1])
                return sAccents[i].id;
        return 0x5F; /* ? */
    }
    if (c >= 'A' && c <= 'Z')
        return 0x81 + (c - 'A');
    if (c >= 'a' && c <= 'z')
        return 0xC1 + (c - 'a');
    if (c >= ' ' && c <= '?')
        return 0x40 + (c - ' ');
    if (c == '[')
        return 0x9B;
    if (c == ']')
        return 0x9D;
    return 0x5F;
}

static int PcGlyphWidth(int id)
{
    return id < (int)sizeof(sCharacterWidths) ? sCharacterWidths[id] : 8;
}

static void PcSkinPixel(uint32_t* dst, int w, int h, int x, int y, uint32_t color)
{
    if (x >= 0 && y >= 0 && x < w && y < h)
        dst[y * w + x] = color;
}

/* A small triangle pointing left (dir -1), right (1), up (-2) or down (2), with an outline */
static void PcTriangle(uint32_t* dst, int w, int h, int x, int y, int dir, uint32_t color)
{
    int i, j;

    for (i = -1; i <= 4; i++)
        for (j = -1; j <= 7; j++)
        {
            /* Rows of the triangle: half widths 3, 2, 1, 0 (inside), one more for the outline */
            int half = 3 - i, d = j - 3;
            int inside = i >= 0 && i <= 3 && d >= -half && d <= half;
            int edge = !inside && i >= -1 && i <= 4 && d >= -half - 1 && d <= half + 1 && 3 - i + 1 >= 0;
            int px, py;

            if (!inside && !edge)
                continue;
            if (dir == 1 || dir == -1)
            {
                px = dir == 1 ? x + i : x + 3 - i;
                py = y + j;
            }
            else
            {
                px = x + j;
                py = dir == 2 ? y + i : y + 3 - i;
            }
            PcSkinPixel(dst, w, h, px, py, inside ? color : COLOR_OUTLINE);
        }
}

/* Text in the game's font at (x, y) (the glyphs' 16 pixel cell); '<' and '>' are triangles.
   Returns its width. With dst NULL, only measures. */
static int PcText(uint32_t* dst, int w, int h, int x, int y, const char* s, uint32_t fill, uint32_t outline)
{
    int x0 = x;

    while (*s != '\0')
    {
        int len, id, width, px, py;

        if (*s == '<' || *s == '>')
        {
            if (dst != NULL)
                PcTriangle(dst, w, h, x + 1, y + 4, *s == '<' ? -1 : 1, fill);
            x += 7;
            s++;
            continue;
        }
        id = PcGlyphOf(s, &len);
        s += len;
        width = PcGlyphWidth(id);
        if (dst != NULL)
        {
            for (py = 0; py < 16; py++)
            {
                for (px = 0; px < (width > 8 ? 16 : 8); px++)
                {
                    int tile = id + (px >> 3) + (py >> 3) * 32;
                    uint8_t b = sCharactersGfx[tile * 32 + (py & 7) * 4 + ((px & 7) >> 1)];
                    int v = (px & 1) ? (b >> 4) : (b & 0xF);

                    if (v != 0)
                        PcSkinPixel(dst, w, h, x + px, y + py, v == 1 ? outline : fill);
                }
            }
        }
        x += width;
    }
    return x - x0;
}

/* ---------------------------------------------------------------- Drawing */

static void PcBand(uint32_t* dst, int w, int x0, int y0, int bw, int bh, uint32_t color)
{
    int x, y;

    for (y = y0; y < y0 + bh; y++)
        for (x = x0; x < x0 + bw; x++)
        {
            uint32_t p = dst[y * w + x];

            /* Half the background, half the band */
            dst[y * w + x] = 0xFF000000 | (((p & 0xFEFEFE) >> 1) + ((color & 0xFEFEFE) >> 1));
        }
}

/* Rows y0 to y1 - 1 of the background */
static void PcBackground(uint32_t* dst, int w, int y0, int y1)
{
    int x, y;

    for (y = y0; y < y1; y++)
        for (x = 0; x < W; x++)
        {
            uint32_t c = sBg[y * W + x];

            dst[y * w + x] = 0xFF000000 | ((c & 31) << 19) | (((c >> 5) & 63) << 10) | ((c >> 11) << 3);
        }
}

static void PcCentered(uint32_t* dst, int w, int h, int y, const char* s, uint32_t fill, uint32_t outline)
{
    PcText(dst, w, h, (W - PcText(NULL, 0, 0, 0, 0, s, 0, 0)) / 2, y, s, fill, outline);
}

static void PcRow(uint32_t* dst, int w, int h, int rowY, const struct PcMenuViewRow* row)
{
    char shown[56];
    int vw, x;

    if (row->selected)
    {
        PcBand(dst, w, 16, rowY + 2, W - 32, ROW_H - 2, COLOR_BAND);
        PcTriangle(dst, w, h, CURSOR_X, rowY + 6, 1, COLOR_SELECTED);
    }
    PcText(dst, w, h, LABEL_X, rowY, row->label, row->selected ? COLOR_SELECTED : COLOR_TEXT, COLOR_OUTLINE);
    if (row->value[0] == '\0')
        return;
    snprintf(shown, sizeof(shown), row->arrows ? "<%s>" : "%s", row->value);
    vw = PcText(NULL, 0, 0, 0, 0, shown, 0, 0);
    PcText(dst, w, h, VALUE_RIGHT - vw, rowY, shown, row->selected ? COLOR_SELECTED : COLOR_VALUE, COLOR_OUTLINE);

    /* The seed's digit being edited: underlined */
    if (row->digit >= 0)
    {
        char before[48];
        char digit[2] = { row->value[row->digit], '\0' };
        int dx = VALUE_RIGHT - vw + (row->arrows ? 7 : 0), dw = PcText(NULL, 0, 0, 0, 0, digit, 0, 0);

        snprintf(before, sizeof(before), "%.*s", row->digit, row->value);
        dx += PcText(NULL, 0, 0, 0, 0, before, 0, 0);
        for (x = 0; x < dw - 1; x++)
            PcSkinPixel(dst, w, h, dx + x, rowY + 13, COLOR_SELECTED);
    }
}

/* The background: made once, then only its top bar, when the name box's width changes */
static void PcMakeBackground(const char* title)
{
    static int sBgExtra = -1;
    int nameW = PcText(NULL, 0, 0, 0, 0, title, 0, 0);
    int extra = nameW > NAME_BOX_TEXT ? ((nameW - NAME_BOX_TEXT + 1) & ~1) : 0;

    if (extra != sBgExtra)
        PcPauseWideMenu(sBg, "VOLVER", extra, sBgExtra >= 0);
    sBgExtra = extra;
}

void PcMenuSkinPrepare(void)
{
    PcMakeBackground("OPCIONES");
}

int PcMenuSkinDraw(uint32_t* dst, int w, int h, const struct PcMenuView* view, int force, int* y0, int* y1)
{
    static struct PcMenuView sShown;
    int i, all;

    *y0 = *y1 = 0;
    if (w < W || h < H)
        return 0;

    /* Only the rows that changed (the cursor, a value), unless something around them did */
    all = force || sShown.title != view->title || sShown.rows != view->rows || sShown.hint != view->hint ||
        sShown.question != view->question || sShown.note != view->note || sShown.moreAbove != view->moreAbove ||
        sShown.moreBelow != view->moreBelow;
    if (!all)
    {
        for (i = 0; i < view->rows; i++)
        {
            int rowY = ITEMS_Y + i * ROW_H;

            if (memcmp(&sShown.row[i], &view->row[i], sizeof(view->row[i])) == 0)
                continue;
            PcBackground(dst, w, rowY, rowY + ROW_H);
            PcRow(dst, w, h, rowY, &view->row[i]);
            if (*y1 == 0)
                *y0 = rowY;
            *y1 = rowY + ROW_H;
        }
        sShown = *view;
        return *y1 != 0;
    }
    sShown = *view;
    *y1 = H;

    PcMakeBackground(view->title);
    PcBackground(dst, w, 0, H);
    PcCentered(dst, w, h, NAME_Y, view->title, COLOR_NAME, COLOR_NAME_OUT);

    if (view->question != NULL)
    {
        PcCentered(dst, w, h, 84, view->question, COLOR_TEXT, COLOR_OUTLINE);
        if (view->note != NULL)
            PcCentered(dst, w, h, 106, view->note, COLOR_DIM, COLOR_OUTLINE);
    }
    else
    {
        if (view->moreAbove)
            PcTriangle(dst, w, h, W / 2 - 3, ITEMS_Y - 6, -2, COLOR_ARROW);
        if (view->moreBelow)
            PcTriangle(dst, w, h, W / 2 - 3, ITEMS_Y + ROW_H * view->rows + 1, 2, COLOR_ARROW);
        for (i = 0; i < view->rows; i++)
            PcRow(dst, w, h, ITEMS_Y + i * ROW_H, &view->row[i]);
    }
    if (view->hint != NULL)
        PcCentered(dst, w, h, HINT_Y, view->hint, COLOR_DIM, COLOR_OUTLINE);
    return 1;
}
