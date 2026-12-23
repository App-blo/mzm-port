/*
 * What the options menu shows, for a host that draws it its own way (the 3DS: menu_skin_3ds.c,
 * in the pause screen's style)
 */
#ifndef PC_MENU_VIEW_H
#define PC_MENU_VIEW_H

#include <stdint.h>

#define PC_MENU_VIEW_ROWS 10

struct PcMenuViewRow {
    char label[32];
    char value[48];
    int selected;
    /* The value can change with left and right */
    int arrows;
    /* The digit of the value being edited (the randomizer's seed), or -1 */
    int digit;
};

struct PcMenuView {
    const char* title;
    int rows;
    struct PcMenuViewRow row[PC_MENU_VIEW_ROWS];
    /* More items above the first row or below the last */
    int moreAbove, moreBelow;
    const char* hint;
    /* A confirmation instead of the items: the question and a note under it */
    const char* question;
    const char* note;
};

/* What the menu shows now (pc_menu.c) */
void PcMenuGetView(struct PcMenuView* view, int rows);

/*
 * Draws the menu into dst (ABGR, `w` pixels a row), which keeps what the last call drew: only what
 * changed since is drawn, unless `force`. Rows *y0 to *y1 - 1 changed; FALSE if none did.
 */
int PcMenuSkinDraw(uint32_t* dst, int w, int h, const struct PcMenuView* view, int force, int* y0, int* y1);

/* Makes the menu's background ahead of time (~100 ms on the Old 2DS), for its first opening */
void PcMenuSkinPrepare(void);

#endif
