// For games without pages of their own.
#include "panel.h"
const char *const panel_tabs[] = { NULL };
void panel_draw(int tab) { (void)tab; }
int panel_tap(int tab, int x, int y) { (void)tab; (void)x; (void)y; return 0; }
