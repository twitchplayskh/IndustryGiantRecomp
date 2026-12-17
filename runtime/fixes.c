/* Fixes for bugs of the game itself (not of the recompilation). */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdlib.h>
#include "rt.h"

/* Shops: picking another product in the "Choose product" window left the shop page showing
 * the old product (picture, price, demand) until Statistics was opened and closed, or the shop
 * was left and opened again. The shop window's handler for the choice (0x54E800) stores the
 * new product (this+0x48) and hides the chooser, then relies on Windows repainting the part
 * of the shop page the chooser covered. Windows XP did; since Vista every window keeps its
 * own image, nothing is repainted, and the page goes on showing the old product. The shop
 * page is redrawn here. */
void LIFTED ORIG(0054E800)(CPU *c);
void OVERRIDE(0x54e800) {
    u32 self = c->ecx;
    ORIG(0054E800)(c);
    HWND h = self ? (HWND)(uintptr_t)RD32(self + 0x1c) : NULL;   /* CWnd::m_hWnd */
    if (h && IsWindow(h)) {
        InvalidateRect(h, NULL, FALSE);
        UpdateWindow(h);
    }
    if (getenv("RECOMP_FIXLOG")) rt_log("fix: shop page redrawn after a product choice (hwnd %p)", (void *)h);
}
