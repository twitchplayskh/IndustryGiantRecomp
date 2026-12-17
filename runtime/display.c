/* Display layer: the game runs on a virtual screen of a chosen size, scaled to the monitor.
 *
 * Industry Giant sizes everything (its window, map view, toolbar, dialogs, the 2018 patch's
 * menu pillarbox) from GetSystemMetrics(SM_CXSCREEN / SM_CYSCREEN) and draws with GDI into
 * its window. Here:
 *   - the process is per-monitor DPI aware, so the monitor's real pixels are used (without it
 *     Windows stretches the whole window by the desktop scale, blurry);
 *   - GetSystemMetrics reports the virtual size V, picked at startup: 1080 tall with the
 *     monitor's shape (1920x1080 on a 4K monitor, 2560x1080 on 3440x1440); recomp.ini
 *     [display] Resolution=H picks another height, 0 = this default. The game reads the size
 *     once and lays everything out from it, so it cannot change while the game runs;
 *   - window positions and sizes the game sets are multiplied by s = monitor height / V height,
 *     the ones it reads are divided by s, so its full-screen window covers the monitor;
 *   - every DC of a game window gets a world transform scaling by s: all of the game's GDI
 *     drawing (blits, text, lines) lands on the monitor enlarged, with nearest-pixel stretching;
 *   - mouse positions in window messages and cursor calls are divided by s.
 * Screen coordinates: virtual = (real - monitor origin) / s; client coordinates: real / s. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <emmintrin.h>
#include <malloc.h>
#include "rt.h"
#include "display.h"

DispState g_disp;

/* per-second counters shown by RECOMP_STATS=1 (filled in by the display and timing code) */
volatile LONG g_presents, g_steps, g_simticks, g_scrollpx, g_scrollcalls, g_scrollsteps;

void disp_ini_path(char *p) {
    DWORD n = GetModuleFileNameA(NULL, p, MAX_PATH);
    while (n && p[n - 1] != '\\' && p[n - 1] != '/') n--;
    strcpy(p + n, "recomp.ini");
}

/* the virtual size for a chosen height (0: the default for this monitor) */
void disp_size_for(int h, int *vw, int *vh) {
    int rw = g_disp.rw, rh = g_disp.rh;
    /* default: the game screen is 1080 tall (the UI was drawn for 640..1024 wide screens, so
     * this keeps it readable) and has the monitor's shape; smaller monitors run at their size.
     * 1080p: 1x, 1440p: 1.33x, 4K: 2x, 5K: 2.67x, 8K: 4x */
    if (h <= 0 || h > rh) h = rh > 1080 ? 1080 : rh;
    *vh = h;
    *vw = (int)((double)rw * h / rh + 0.5);
    if (*vw > 3840) *vw = 3840;   /* the game refuses a screen wider than 3840 or taller than 2160 */
    if (*vh > 2160) *vh = 2160;
}

static void set_scale(int vw, int vh) {
    g_disp.vw = vw; g_disp.vh = vh;
    g_disp.s = (double)g_disp.rh / vh;
    rt_log("display: monitor %dx%d at %d,%d, game screen %dx%d, scale %.3f",
           g_disp.rw, g_disp.rh, g_disp.mx, g_disp.my, vw, vh, g_disp.s);
}

void disp_init(void) {
    HMODULE u = GetModuleHandleA("user32.dll");
    BOOL (WINAPI *ctx)(HANDLE) = u ? (BOOL (WINAPI *)(HANDLE))GetProcAddress(u, "SetProcessDpiAwarenessContext") : NULL;
    if (!ctx || !ctx((HANDLE)-4)) SetProcessDPIAware();   /* -4: per-monitor aware v2 */
    MONITORINFO mi = { sizeof mi };
    GetMonitorInfoA(MonitorFromPoint((POINT){0, 0}, MONITOR_DEFAULTTOPRIMARY), &mi);
    g_disp.mx = mi.rcMonitor.left; g_disp.my = mi.rcMonitor.top;
    g_disp.rw = mi.rcMonitor.right - mi.rcMonitor.left; g_disp.rh = mi.rcMonitor.bottom - mi.rcMonitor.top;
    char ini[MAX_PATH]; disp_ini_path(ini);
    int h = GetPrivateProfileIntA("display", "Resolution", 0, ini);
    const char *e = getenv("RECOMP_RES");
    int vw, vh;
    if (!(e && sscanf(e, "%dx%d", &vw, &vh) == 2 && vw > 0 && vh > 0)) disp_size_for(h, &vw, &vh);
    set_scale(vw, vh);
}

/* ------------------------------------------------------------------ conversions */
static int to_real(int v) { return (int)(v * g_disp.s + (v >= 0 ? 0.5 : -0.5)); }
static int to_virt(int r) { return (int)floor(r / g_disp.s); }
static int sx_real(int v) { return g_disp.mx + to_real(v); }
static int sy_real(int v) { return g_disp.my + to_real(v); }
static int sx_virt(int r) { return to_virt(r - g_disp.mx); }
static int sy_virt(int r) { return to_virt(r - g_disp.my); }
static int ours(HWND h) {
    DWORD pid = 0;
    return h && IsWindow(h) && GetWindowThreadProcessId(h, &pid) && pid == GetCurrentProcessId();
}
static void rect_virt(RECT *r, int screen) {
    if (screen) { r->left = sx_virt(r->left); r->top = sy_virt(r->top); r->right = sx_virt(r->right); r->bottom = sy_virt(r->bottom); }
    else { r->left = to_virt(r->left); r->top = to_virt(r->top); r->right = to_virt(r->right); r->bottom = to_virt(r->bottom); }
}
static void rect_real(RECT *r, int screen) {
    if (screen) { r->left = sx_real(r->left); r->top = sy_real(r->top); r->right = sx_real(r->right); r->bottom = sy_real(r->bottom); }
    else { r->left = to_real(r->left); r->top = to_real(r->top); r->right = to_real(r->right); r->bottom = to_real(r->bottom); }
}

/* a DC of a game window: logical units are virtual pixels */
static void scale_dc(HDC dc) {
    if (!dc || g_disp.s == 1.0) return;
    SetGraphicsMode(dc, GM_ADVANCED);
    XFORM x = { (FLOAT)g_disp.s, 0, 0, (FLOAT)g_disp.s, 0, 0 };
    SetWorldTransform(dc, &x);
    SetStretchBltMode(dc, COLORONCOLOR);
}

/* the generated pass-through for an import, by name (the arguments stay on the guest stack) */
static int imp(const char *n) {
    for (int k = 0; k < g_nimports; k++) if (g_imports[k].name && !strcmp(g_imports[k].name, n)) return k;
    rt_log("display: import %s not found", n);
    return -1;
}
#define PASS(name, n) do { static int i_ = -2; if (i_ == -2) i_ = imp(name); rt_passthrough(c, i_, n, 1); } while (0)

/* ------------------------------------------------------------------ windows the size of the screen */
static HWND g_full[32];
static int g_nfull;
static void track_window(HWND h) {
    RECT r;
    GetWindowRect(h, &r);
    if (r.right - r.left < g_disp.rw || r.bottom - r.top < g_disp.rh) return;
    for (int k = 0; k < g_nfull; k++) if (!IsWindow(g_full[k]) || g_full[k] == h) { g_full[k] = h; return; }
    if (g_nfull < 32) g_full[g_nfull++] = h;
}

/* ------------------------------------------------------------------ window messages */
/* called for every guest callback before it runs, on the guest's copy of the arguments:
 * window procedures get virtual coordinates */
void disp_callback_args(u32 *a) {
    u32 m = a[1];
    if (m == WM_KEYDOWN && a[2] == VK_F12 && getenv("RECOMP_TRACEKEY")) {   /* testing aid: API trace on/off */
        extern int g_trace;
        static DWORD last;
        if (GetTickCount() - last > 500) { last = GetTickCount(); g_trace = !g_trace; rt_log("==== trace %s", g_trace ? "on" : "off"); }
        return;
    }
    if (g_disp.s == 1.0 && !g_disp.mx && !g_disp.my) return;
    int mouse = m >= 0x200 && m <= 0x20D && m != 0x20A, wheel = m == 0x20A || m == 0x20E;
    if (!(mouse || wheel || m == WM_SIZE || m == WM_MOVE)) return;
    if (!ours((HWND)(uintptr_t)a[0])) return;
    int x = (short)LOWORD(a[3]), y = (short)HIWORD(a[3]);
    if (mouse || m == WM_SIZE) { x = to_virt(x); y = to_virt(y); }
    else { x = sx_virt(x); y = sy_virt(y); }
    a[3] = MAKELPARAM((WORD)(short)x, (WORD)(short)y);
}

/* Windows' own controls (the name box, list boxes) draw themselves, past the DC scaling:
 * they get a copy of their font enlarged by s */
static struct { HFONT from, to; } g_fonts[64];
static int g_nfonts;
static HFONT scaled_font(HFONT f) {
    if (!f) f = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    for (int k = 0; k < g_nfonts; k++) if (g_fonts[k].from == f || g_fonts[k].to == f) return g_fonts[k].to;
    LOGFONTA lf;
    if (!GetObjectA(f, sizeof lf, &lf)) return f;
    if (!lf.lfHeight) lf.lfHeight = -12;
    lf.lfHeight = (LONG)(lf.lfHeight * g_disp.s);
    lf.lfWidth = (LONG)(lf.lfWidth * g_disp.s);
    HFONT t = CreateFontIndirectA(&lf);
    if (g_nfonts < 64) { g_fonts[g_nfonts].from = f; g_fonts[g_nfonts].to = t; g_nfonts++; }
    return t;
}
static int is_control(HWND h) {
    char cls[32];
    if (!GetClassNameA(h, cls, sizeof cls)) return 0;
    static const char *k[] = {"Edit", "Button", "Static", "ListBox", "ComboBox", "ComboLBox", "RichEdit", "SysListView32", "SysTreeView32"};
    for (unsigned i = 0; i < sizeof k / sizeof k[0]; i++) if (!_stricmp(cls, k[i])) return 1;
    return 0;
}
static void scale_font(HWND h, HFONT f) {
    if (g_disp.s == 1.0 || !is_control(h)) return;
    SendMessageA(h, WM_SETFONT, (WPARAM)scaled_font(f), TRUE);
}

void HLE(user32, SendMessageA) {
    HWND h = (HWND)(uintptr_t)ARG(0);
    if (ARG(1) == WM_SETFONT && g_disp.s != 1.0 && ours(h) && is_control(h)) {
        WR32(c->esp + 12, (u32)(uintptr_t)scaled_font((HFONT)(uintptr_t)ARG(2)));
    }
    PASS("SendMessageA", 4);
}

/* ------------------------------------------------------------------ USER32 / GDI32 */
void HLE(user32, GetSystemMetrics) {
    int i = (int)ARG(0);
    if (i == SM_CXSCREEN || i == SM_CXFULLSCREEN || i == SM_CXVIRTUALSCREEN || i == SM_CXMAXIMIZED) HLE_RET(g_disp.vw, 1);
    else if (i == SM_CYSCREEN || i == SM_CYFULLSCREEN || i == SM_CYVIRTUALSCREEN || i == SM_CYMAXIMIZED) HLE_RET(g_disp.vh, 1);
    else if (i == SM_XVIRTUALSCREEN || i == SM_YVIRTUALSCREEN) HLE_RET(0, 1);
    else HLE_RET(GetSystemMetrics(i), 1);
}

void HLE(user32, CreateWindowExA) {
    u32 sp = c->esp;
    int top = !RD32(sp + 4 + 4 * 8) || (RD32(sp + 4 + 4 * 3) & WS_POPUP);
    for (int k = 4; k < 8; k++) {
        int v = (int)RD32(sp + 4 + 4 * k);
        if (v == (int)CW_USEDEFAULT) continue;
        WR32(sp + 4 + 4 * k, (k < 6 && top) ? (u32)(k == 4 ? sx_real(v) : sy_real(v)) : (u32)to_real(v));
    }
    PASS("CreateWindowExA", 12);
    HWND h = (HWND)(uintptr_t)c->eax;
    if (h && !top) scale_font(h, (HFONT)SendMessageA(h, WM_GETFONT, 0, 0));
    if (h) track_window(h);
}

void HLE(user32, MoveWindow) {
    HWND h = (HWND)(uintptr_t)ARG(0);
    int top = !GetParent(h);
    u32 sp = c->esp;
    WR32(sp + 8, top ? sx_real((int)ARG(1)) : to_real((int)ARG(1)));
    WR32(sp + 12, top ? sy_real((int)ARG(2)) : to_real((int)ARG(2)));
    WR32(sp + 16, to_real((int)ARG(3)));
    WR32(sp + 20, to_real((int)ARG(4)));
    PASS("MoveWindow", 6);
}

void HLE(user32, SetWindowPos) {
    HWND h = (HWND)(uintptr_t)ARG(0);
    int top = !GetParent(h);
    u32 sp = c->esp, fl = ARG(6);
    if (!(fl & SWP_NOMOVE)) {
        WR32(sp + 12, top ? sx_real((int)ARG(2)) : to_real((int)ARG(2)));
        WR32(sp + 16, top ? sy_real((int)ARG(3)) : to_real((int)ARG(3)));
    }
    if (!(fl & SWP_NOSIZE)) { WR32(sp + 20, to_real((int)ARG(4))); WR32(sp + 24, to_real((int)ARG(5))); }
    PASS("SetWindowPos", 7);
}

void HLE(user32, GetWindowRect) {
    HWND h = (HWND)(uintptr_t)ARG(0);
    RECT *r = (RECT *)(uintptr_t)ARG(1);
    BOOL ok = GetWindowRect(h, r);
    if (ok && ours(h)) rect_virt(r, 1);
    HLE_RET(ok, 2);
}

void HLE(user32, GetClientRect) {
    HWND h = (HWND)(uintptr_t)ARG(0);
    RECT *r = (RECT *)(uintptr_t)ARG(1);
    BOOL ok = GetClientRect(h, r);
    if (ok && ours(h)) rect_virt(r, 0);
    HLE_RET(ok, 2);
}

void HLE(user32, GetDC) {
    HWND h = (HWND)(uintptr_t)ARG(0);
    HDC dc = GetDC(h);
    if (ours(h)) scale_dc(dc);
    HLE_RET((u32)(uintptr_t)dc, 1);
}

void HLE(user32, GetWindowDC) {
    HWND h = (HWND)(uintptr_t)ARG(0);
    HDC dc = GetWindowDC(h);
    if (ours(h)) scale_dc(dc);
    HLE_RET((u32)(uintptr_t)dc, 1);
}

void HLE(user32, BeginPaint) {
    HWND h = (HWND)(uintptr_t)ARG(0);
    PAINTSTRUCT *ps = (PAINTSTRUCT *)(uintptr_t)ARG(1);
    HDC dc = BeginPaint(h, ps);
    if (dc && ours(h)) {
        scale_dc(dc);
        RECT r = ps->rcPaint;   /* whole virtual pixels that cover the real area */
        ps->rcPaint.left = to_virt(r.left); ps->rcPaint.top = to_virt(r.top);
        ps->rcPaint.right = to_virt(r.right + (int)g_disp.s); ps->rcPaint.bottom = to_virt(r.bottom + (int)g_disp.s);
    }
    HLE_RET((u32)(uintptr_t)dc, 2);
}

void HLE(user32, InvalidateRect) {
    HWND h = (HWND)(uintptr_t)ARG(0);
    RECT *p = (RECT *)(uintptr_t)ARG(1), r;
    if (p && ours(h)) { r = *p; rect_real(&r, 0); r.right += 1; r.bottom += 1; p = &r; }
    HLE_RET(InvalidateRect(h, p, (BOOL)ARG(2)), 3);
}

void HLE(user32, ValidateRect) {
    HWND h = (HWND)(uintptr_t)ARG(0);
    RECT *p = (RECT *)(uintptr_t)ARG(1), r;
    if (p && ours(h)) { r = *p; rect_real(&r, 0); p = &r; }
    HLE_RET(ValidateRect(h, p), 2);
}

void HLE(user32, ScrollWindow) {
    HWND h = (HWND)(uintptr_t)ARG(0);
    RECT *a = (RECT *)(uintptr_t)ARG(3), *b = (RECT *)(uintptr_t)ARG(4), ra, rb;
    if (a) { ra = *a; rect_real(&ra, 0); a = &ra; }
    if (b) { rb = *b; rect_real(&rb, 0); b = &rb; }
    HLE_RET(ScrollWindow(h, to_real((int)ARG(1)), to_real((int)ARG(2)), a, b), 5);
}

void HLE(user32, ScrollWindowEx) {
    HWND h = (HWND)(uintptr_t)ARG(0);
    RECT *a = (RECT *)(uintptr_t)ARG(3), *b = (RECT *)(uintptr_t)ARG(4), ra, rb;
    RECT *upd = (RECT *)(uintptr_t)ARG(6);
    if (a) { ra = *a; rect_real(&ra, 0); a = &ra; }
    if (b) { rb = *b; rect_real(&rb, 0); b = &rb; }
    int r = ScrollWindowEx(h, to_real((int)ARG(1)), to_real((int)ARG(2)), a, b, (HRGN)(uintptr_t)ARG(5), upd, ARG(7));
    if (upd) rect_virt(upd, 0);
    HLE_RET(r, 8);
}

void HLE(user32, GetCursorPos) {
    POINT *p = (POINT *)(uintptr_t)ARG(0);
    BOOL ok = GetCursorPos(p);
    if (ok) { p->x = sx_virt(p->x); p->y = sy_virt(p->y); }
    HLE_RET(ok, 1);
}

void HLE(user32, SetCursorPos) {
    HLE_RET(SetCursorPos(sx_real((int)ARG(0)), sy_real((int)ARG(1))), 2);
}

/* The mouse stays on the game's monitor while the game is in front (it was written for a
 * full-screen mode switch, where it could not leave); it is let go when another program comes
 * to the front (Alt+Tab, the Windows key). A clip the game asks for itself comes first.
 * recomp.ini [input] LockCursor=0 or RECOMP_LOCKCURSOR=0 turns it off. */
static int g_guest_clip, g_locked;
static RECT g_guest_rect;
static int lock_wanted(void) {
    static int on = -1;
    if (on < 0) {
        const char *e = getenv("RECOMP_LOCKCURSOR");
        char ini[MAX_PATH]; disp_ini_path(ini);
        on = e ? atoi(e) != 0 : GetPrivateProfileIntA("input", "LockCursor", 1, ini) != 0;
    }
    return on;
}
static void cursor_lock(void) {
    if (!g_guest_clip && !lock_wanted()) return;
    HWND fg = GetForegroundWindow(), root = fg ? GetAncestor(fg, GA_ROOTOWNER) : NULL;
    int want = fg && ours(fg) && !(root && IsIconic(root));
    if (want) {
        RECT mon = { g_disp.mx, g_disp.my, g_disp.mx + g_disp.rw, g_disp.my + g_disp.rh };
        const RECT *r = g_guest_clip ? &g_guest_rect : &mon;
        RECT cur;   /* Windows drops a clip on focus changes and desktop switches: set it again when it went */
        if (!g_locked || !GetClipCursor(&cur) || !EqualRect(&cur, r)) { ClipCursor(r); g_locked = 1; }
    } else if (g_locked) {
        ClipCursor(NULL);
        g_locked = 0;
    }
}

void HLE(user32, PeekMessageA) {
    cursor_lock();
    PASS("PeekMessageA", 5);
}

void HLE(user32, GetMessageA) {
    cursor_lock();
    PASS("GetMessageA", 4);
}

void HLE(user32, ClipCursor) {
    RECT *p = (RECT *)(uintptr_t)ARG(0);
    if (p) { g_guest_rect = *p; rect_real(&g_guest_rect, 1); g_guest_clip = 1; }
    else { g_guest_clip = 0; ClipCursor(NULL); }
    g_locked = 0;
    cursor_lock();
    HLE_RET(TRUE, 1);
}

void HLE(user32, GetMessagePos) {
    DWORD v = GetMessagePos();
    HLE_RET(MAKELONG((WORD)(short)sx_virt((short)LOWORD(v)), (WORD)(short)sy_virt((short)HIWORD(v))), 0);
}

void HLE(user32, ScreenToClient) {
    HWND h = (HWND)(uintptr_t)ARG(0);
    POINT *p = (POINT *)(uintptr_t)ARG(1);
    POINT r = { sx_real(p->x), sy_real(p->y) };
    BOOL ok = ScreenToClient(h, &r);
    if (ok) { p->x = to_virt(r.x); p->y = to_virt(r.y); }
    HLE_RET(ok, 2);
}

void HLE(user32, ClientToScreen) {
    HWND h = (HWND)(uintptr_t)ARG(0);
    POINT *p = (POINT *)(uintptr_t)ARG(1);
    POINT r = { to_real(p->x), to_real(p->y) };
    BOOL ok = ClientToScreen(h, &r);
    if (ok) { p->x = sx_virt(r.x); p->y = sy_virt(r.y); }
    HLE_RET(ok, 2);
}

void HLE(user32, MapWindowPoints) {
    HWND a = (HWND)(uintptr_t)ARG(0), b = (HWND)(uintptr_t)ARG(1);
    POINT *p = (POINT *)(uintptr_t)ARG(2);
    UINT n = ARG(3);
    for (UINT k = 0; k < n; k++) {
        p[k].x = a ? to_real(p[k].x) : sx_real(p[k].x);
        p[k].y = a ? to_real(p[k].y) : sy_real(p[k].y);
    }
    int r = MapWindowPoints(a, b, p, n);
    for (UINT k = 0; k < n; k++) {
        p[k].x = b ? to_virt(p[k].x) : sx_virt(p[k].x);
        p[k].y = b ? to_virt(p[k].y) : sy_virt(p[k].y);
    }
    HLE_RET((u32)MAKELONG((WORD)(short)to_virt((short)LOWORD(r)), (WORD)(short)to_virt((short)HIWORD(r))), 4);
}

void HLE(user32, WindowFromPoint) {
    POINT p = { sx_real((int)ARG(0)), sy_real((int)ARG(1)) };
    HLE_RET((u32)(uintptr_t)WindowFromPoint(p), 2);
}

/* ------------------------------------------------------------------ sharp scaling */
/* At a whole-number scale (4K: 2x) each game pixel becomes an exact block of monitor pixels.
 * At an in-between one (1440p: 1.33x) nearest-pixel scaling makes some game pixels a monitor
 * pixel wider than others, which shows as wobbly lines and text. There the game's blits to its
 * windows (nearly all it draws: the map, toolbar and dialogs come from its own off-screen
 * pictures) are enlarged "sharp bilinear": every game pixel stays a solid block, and only the
 * monitor pixels on the seam between two of them get a mix of both. recomp.ini
 * [display] Scaling=nearest turns it off. */
static int sharp_on(void) {
    static int on = -1;
    if (on < 0) {
        char ini[MAX_PATH], v[32];
        disp_ini_path(ini);
        GetPrivateProfileStringA("display", "Scaling", "sharp", v, sizeof v, ini);
        const char *e = getenv("RECOMP_SCALING");
        on = _stricmp(e ? e : v, "nearest") != 0;
    }
    return on && fabs(g_disp.s - floor(g_disp.s + 0.5)) > 1e-6;
}

/* a DC of a game window that draws scaled (see scale_dc) */
static int scaled_dc(HDC dc) {
    if (GetGraphicsMode(dc) != GM_ADVANCED) return 0;
    XFORM x;
    return GetWorldTransform(dc, &x) && fabs(x.eM11 - g_disp.s) < 1e-4 && x.eM12 == 0 && x.eDx == 0 && x.eDy == 0;
}

typedef struct { HDC dc; HBITMAP bm, old; u32 *px; int w, h; } Buf;
static int buf_size(Buf *b, int w, int h) {
    if (b->dc && b->w >= w && b->h >= h) return 1;
    if (b->dc) { SelectObject(b->dc, b->old); DeleteObject(b->bm); DeleteDC(b->dc); }
    memset(b, 0, sizeof *b);
    w = (w + 255) & ~255; h = (h + 255) & ~255;
    BITMAPINFO bi = {{sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB}};
    void *bits;
    HBITMAP bm = CreateDIBSection(NULL, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!bm) return 0;
    b->dc = CreateCompatibleDC(NULL); b->bm = bm; b->old = SelectObject(b->dc, bm);
    b->px = bits; b->w = w; b->h = h;
    return 1;
}
static Buf g_src, g_dst;

/* weights for one axis: output pixel o (real, from r0) reads source texels i and i+1 (index
 * within the source buffer, whose texel 0 is virtual coordinate v0) with weight f/256 on i+1 */
static void axis(int r0, int n, int v0, int vmax, int *ix, int *fx) {
    double s = g_disp.s;
    for (int o = 0; o < n; o++) {
        double t = (r0 + o + 0.5) / s - 0.5;    /* in virtual texel units, texel centres at k */
        double i = floor(t), f = t - i;
        f = (f - 0.5) * s + 0.5;
        if (f < 0) f = 0; else if (f > 1) f = 1;
        int k = (int)i - v0;
        if (k < 0) { k = 0; f = 0; }
        if (k >= vmax - 1) { k = vmax - 1; f = 0; }
        ix[o] = k; fx[o] = (int)(f * 128 + 0.5);
    }
}
static inline u32 mix(u32 a, u32 b, int f) {   /* f: 0..128 */
    if (!f) return a;
    if (f == 128) return b;
    u32 rb = ((a & 0xFF00FF) * (128 - f) + (b & 0xFF00FF) * f) >> 7 & 0xFF00FF;
    u32 g = ((a & 0xFF00) * (128 - f) + (b & 0xFF00) * f) >> 7 & 0xFF00;
    return rb | g;
}

/* 4 pixels: a + (b - a) * w / 128, w per pixel in 16-bit lanes (lo: pixels 0-1, hi: 2-3) */
static inline __m128i lerp4(__m128i a, __m128i b, __m128i wlo, __m128i whi) {
    __m128i z = _mm_setzero_si128();
    __m128i al = _mm_unpacklo_epi8(a, z), ah = _mm_unpackhi_epi8(a, z);
    __m128i bl = _mm_unpacklo_epi8(b, z), bh = _mm_unpackhi_epi8(b, z);
    al = _mm_add_epi16(al, _mm_srai_epi16(_mm_mullo_epi16(_mm_sub_epi16(bl, al), wlo), 7));
    ah = _mm_add_epi16(ah, _mm_srai_epi16(_mm_mullo_epi16(_mm_sub_epi16(bh, ah), whi), 7));
    return _mm_packus_epi16(al, ah);
}

/* one job: output rows [o0, o1) of the current sharp_out call */
static struct {
    const u32 *src; int sstride, sw, sh;
    u32 *dst; int dstride, W;
    const int *ix, *fx, *iy, *fy;
    const __m128i *wlo, *whi;
} g_job;
static void sharp_rows(int o0, int o1) {
    int W = g_job.W, W4 = W & ~3, sw = g_job.sw;
    const int *ix = g_job.ix;
    for (int o = o0; o < o1; o++) {
        int y = g_job.iy[o], f = g_job.fy[o];
        const u32 *r0 = g_job.src + y * g_job.sstride, *r1 = y + 1 < g_job.sh ? r0 + g_job.sstride : r0;
        u32 *out = g_job.dst + o * g_job.dstride;
        __m128i fv = _mm_set1_epi16((short)f);
        for (int p = 0; p < W4; p += 4) {
            int k0 = ix[p], k1 = ix[p + 1], k2 = ix[p + 2], k3 = ix[p + 3];
            int n0 = k0 + 1 < sw ? k0 + 1 : k0, n1 = k1 + 1 < sw ? k1 + 1 : k1, n2 = k2 + 1 < sw ? k2 + 1 : k2, n3 = k3 + 1 < sw ? k3 + 1 : k3;
            const __m128i wl = g_job.wlo[p >> 2], wh = g_job.whi[p >> 2];
            __m128i h0 = lerp4(_mm_setr_epi32(r0[k0], r0[k1], r0[k2], r0[k3]), _mm_setr_epi32(r0[n0], r0[n1], r0[n2], r0[n3]), wl, wh);
            if (f) {
                __m128i h1 = lerp4(_mm_setr_epi32(r1[k0], r1[k1], r1[k2], r1[k3]), _mm_setr_epi32(r1[n0], r1[n1], r1[n2], r1[n3]), wl, wh);
                h0 = lerp4(h0, h1, fv, fv);
            }
            _mm_storeu_si128((__m128i *)(out + p), h0);
        }
        for (int p = W4; p < W; p++) {
            int k = ix[p], n = k + 1 < sw ? k + 1 : k, fx = g_job.fx[p];
            u32 a = mix(r0[k], r0[n], fx);
            out[p] = f ? mix(a, mix(r1[k], r1[n], fx), f) : a;
        }
    }
}

/* worker threads: each output picture is split into bands */
#define MAXW 16
static int g_nw;
static HANDLE g_go[MAXW], g_done[MAXW];
static volatile LONG g_band[MAXW][2];
static DWORD WINAPI worker(LPVOID arg) {
    int k = (int)(intptr_t)arg;
    for (;;) {
        WaitForSingleObject(g_go[k], INFINITE);
        sharp_rows(g_band[k][0], g_band[k][1]);
        SetEvent(g_done[k]);
    }
    return 0;
}
static void run_rows(int H) {
    if (!g_nw) {
        SYSTEM_INFO si; GetSystemInfo(&si);
        int n = (int)si.dwNumberOfProcessors - 1;
        if (n > MAXW) n = MAXW;
        if (n > 7) n = 7;
        for (int k = 0; k < n; k++) {
            g_go[k] = CreateEventA(NULL, FALSE, FALSE, NULL); g_done[k] = CreateEventA(NULL, FALSE, FALSE, NULL);
            CloseHandle(CreateThread(NULL, 0, worker, (LPVOID)(intptr_t)k, 0, NULL));
        }
        g_nw = n > 0 ? n : -1;
    }
    int nw = g_nw > 0 && H >= 64 ? g_nw : 0, parts = nw + 1;
    for (int k = 0; k < nw; k++) {
        g_band[k][0] = H * (k + 1) / parts; g_band[k][1] = H * (k + 2) / parts;
        SetEvent(g_go[k]);
    }
    sharp_rows(0, H / parts);
    if (nw) WaitForMultipleObjects(nw, g_done, TRUE, INFINITE);
}

/* the source's pixels for virtual rect (x, y, w, h) are in g_src at (m, m), with a margin m of
 * the source's own neighbouring pixels where it has them: scale them onto dst */
static void sharp_out(HDC dst, int x, int y, int w, int h, int ml, int mt, int sw, int sh) {
    int X0 = (int)floor(x * g_disp.s), Y0 = (int)floor(y * g_disp.s);
    int X1 = (int)ceil((x + w) * g_disp.s), Y1 = (int)ceil((y + h) * g_disp.s);
    int W = X1 - X0, H = Y1 - Y0;
    if (W <= 0 || H <= 0 || !buf_size(&g_dst, W, H)) return;
    static int *ix, *fx, *iy, *fy, cap;
    if (cap < W || cap < H) {
        cap = (W > H ? W : H) + 256;
        ix = realloc(ix, cap * sizeof *ix); fx = realloc(fx, cap * sizeof *fx);
        iy = realloc(iy, cap * sizeof *iy); fy = realloc(fy, cap * sizeof *fy);
    }
    axis(X0, W, x - ml, sw, ix, fx);
    axis(Y0, H, y - mt, sh, iy, fy);
    static int stats = -1;
    static LARGE_INTEGER fq, t0, tick; static double busy; static long npx, ncalls;
    if (stats < 0) { stats = getenv("RECOMP_SCALESTATS") != NULL; QueryPerformanceFrequency(&fq); QueryPerformanceCounter(&tick); }
    if (stats) QueryPerformanceCounter(&t0);
    GdiFlush();
    static __m128i *wlo, *whi; static int wcap;
    if (wcap < W / 4 + 1) { wcap = W / 4 + 257; wlo = _aligned_malloc(wcap * 16, 16); whi = _aligned_malloc(wcap * 16, 16); }
    for (int p = 0; p < W; p += 4) {
        short f[4];
        for (int q = 0; q < 4; q++) f[q] = (short)(p + q < W ? fx[p + q] : 0);
        wlo[p >> 2] = _mm_setr_epi16(f[0], f[0], f[0], f[0], f[1], f[1], f[1], f[1]);
        whi[p >> 2] = _mm_setr_epi16(f[2], f[2], f[2], f[2], f[3], f[3], f[3], f[3]);
    }
    g_job.src = g_src.px; g_job.sstride = g_src.w; g_job.sw = sw; g_job.sh = sh;
    g_job.dst = g_dst.px; g_job.dstride = g_dst.w; g_job.W = W;
    g_job.ix = ix; g_job.fx = fx; g_job.iy = iy; g_job.fy = fy; g_job.wlo = wlo; g_job.whi = whi;
    run_rows(H);
    XFORM keep;
    GetWorldTransform(dst, &keep);
    ModifyWorldTransform(dst, NULL, MWT_IDENTITY);
    BitBlt(dst, X0, Y0, W, H, g_dst.dc, 0, 0, SRCCOPY);
    SetWorldTransform(dst, &keep);
    if (stats) {
        LARGE_INTEGER t1; QueryPerformanceCounter(&t1);
        busy += (double)(t1.QuadPart - t0.QuadPart) / fq.QuadPart; npx += (long)W * H; ncalls++;
        double el = (double)(t1.QuadPart - tick.QuadPart) / fq.QuadPart;
        if (el >= 1.0) {
            rt_log("sharp: %ld blits, %.1f Mpx, %.0f ms busy in %.1f s", ncalls, npx / 1e6, busy * 1000, el);
            busy = 0; npx = 0; ncalls = 0; tick = t1;
        }
    }
}

void HLE(gdi32, BitBlt) {
    HDC dst = (HDC)(uintptr_t)ARG(0), src = (HDC)(uintptr_t)ARG(5);
    int x = (int)ARG(1), y = (int)ARG(2), w = (int)ARG(3), h = (int)ARG(4), sx = (int)ARG(6), sy = (int)ARG(7);
    if (ARG(8) != SRCCOPY || !src || w <= 0 || h <= 0 || !sharp_on() || !scaled_dc(dst) || scaled_dc(src)) { PASS("BitBlt", 9); return; }
    /* a margin of one source pixel on each side, where the source picture has one */
    BITMAP bm = {0};
    HGDIOBJ sb = GetCurrentObject(src, OBJ_BITMAP);
    if (!sb || !GetObjectA(sb, sizeof bm, &bm)) { PASS("BitBlt", 9); return; }
    int ml = sx > 0, mt = sy > 0, mr = sx + w < bm.bmWidth, mb = sy + h < abs(bm.bmHeight);
    int sw = w + ml + mr, sh = h + mt + mb;
    if (!buf_size(&g_src, sw, sh)) { PASS("BitBlt", 9); return; }
    BitBlt(g_src.dc, 0, 0, sw, sh, src, sx - ml, sy - mt, SRCCOPY);
    sharp_out(dst, x, y, w, h, ml, mt, sw, sh);
    HLE_RET(TRUE, 9);
}

void HLE(gdi32, StretchDIBits) {
    HDC dst = (HDC)(uintptr_t)ARG(0);
    int x = (int)ARG(1), y = (int)ARG(2), dw = (int)ARG(3), dh = (int)ARG(4);
    int sx = (int)ARG(5), sy = (int)ARG(6), sw = (int)ARG(7), sh = (int)ARG(8);
    if (ARG(12) != SRCCOPY || dw != sw || dh != sh || dw <= 0 || dh <= 0 || !sharp_on() || !scaled_dc(dst) || !buf_size(&g_src, sw, sh)) {
        PASS("StretchDIBits", 13);
        return;
    }
    int r = StretchDIBits(g_src.dc, 0, 0, sw, sh, sx, sy, sw, sh, (void *)(uintptr_t)ARG(9),
                          (BITMAPINFO *)(uintptr_t)ARG(10), ARG(11), SRCCOPY);
    if (r) sharp_out(dst, x, y, dw, dh, 0, 0, sw, sh);
    HLE_RET(r ? (u32)sh : 0, 13);
}
