/*
 * Start of the game's variables, for the suspend point (pc_suspend.c). The Makefile links this
 * file before the game's objects and pc_state_end.c after them, so the game's .data and .bss sit
 * between the two markers.
 */
char gPcStateBeginData = 1;
char gPcStateBeginBss;
