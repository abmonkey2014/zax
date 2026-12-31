#include "zax_gui.h"
#include <stdlib.h>
#include <string.h>

extern void zax_gui_draw_pixel_buf(uint32_t *fb, int w, int h, int x, int y, uint32_t rgb);
extern void zax_gui_draw_rect_buf(uint32_t *fb, int w, int h, int x, int y, int rw, int rh, uint32_t rgb);
extern void zax_gui_draw_line_buf(uint32_t *fb, int w, int h, int x0, int y0, int x1, int y1, uint32_t rgb);
extern void zax_gui_draw_text_buf(uint32_t *fb, int w, int h, int x, int y, uint32_t rgb, const char *s, int len);

#if defined(_WIN32)
#include <windows.h>

typedef struct {
    int used;
    int open;
    int width;
    int height;
    uint32_t *fb;
    HWND hwnd;
    int64_t last_key;
    int64_t mx, my, mb;
} Win32Win;

static Win32Win g_wins[ZAX_GUI_MAX_WINDOWS + 1];
static int g_cls_reg = 0;

static LRESULT CALLBACK zax_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    int idx = (int)(intptr_t)GetWindowLongPtrA(hwnd, GWLP_USERDATA);
    if (idx >= 1 && idx <= ZAX_GUI_MAX_WINDOWS) {
        Win32Win *w = &g_wins[idx];
        switch (msg) {
            case WM_CLOSE: w->open = 0; DestroyWindow(hwnd); return 0;
            case WM_KEYDOWN: w->last_key = (int64_t)wp; break;
            case WM_MOUSEMOVE: w->mx = (int16_t)LOWORD(lp); w->my = (int16_t)HIWORD(lp); break;
            case WM_LBUTTONDOWN: w->mb |= 1; break;
            case WM_LBUTTONUP: w->mb &= ~1LL; break;
            case WM_RBUTTONDOWN: w->mb |= 2; break;
            case WM_RBUTTONUP: w->mb &= ~2LL; break;
            case WM_PAINT: {
                PAINTSTRUCT ps;
                HDC hdc = BeginPaint(hwnd, &ps);
                if (w->fb) {
                    BITMAPINFO bmi;
                    memset(&bmi, 0, sizeof(bmi));
                    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                    bmi.bmiHeader.biWidth = w->width;
                    bmi.bmiHeader.biHeight = -w->height;
                    bmi.bmiHeader.biPlanes = 1;
                    bmi.bmiHeader.biBitCount = 32;
                    bmi.bmiHeader.biCompression = BI_RGB;
                    StretchDIBits(hdc, 0, 0, w->width, w->height, 0, 0, w->width, w->height,
                                  w->fb, &bmi, DIB_RGB_COLORS, SRCCOPY);
                }
                EndPaint(hwnd, &ps);
                return 0;
            }
        }
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static int64_t p_win_create(int64_t w, int64_t h, const char *title, int64_t title_len) {
    if (!g_cls_reg) {
        WNDCLASSA wc = {0};
        wc.lpfnWndProc = zax_wndproc;
        wc.hInstance = GetModuleHandleA(NULL);
        wc.lpszClassName = "ZaxWindow";
        RegisterClassA(&wc);
        g_cls_reg = 1;
    }
    int slot = -1;
    for (int i = 1; i <= ZAX_GUI_MAX_WINDOWS; i++) if (!g_wins[i].used) { slot = i; break; }
    if (slot < 0) return 0;
    Win32Win *ww = &g_wins[slot];
    memset(ww, 0, sizeof(*ww));
    ww->used = 1; ww->open = 1; ww->width = (int)w; ww->height = (int)h;
    ww->fb = (uint32_t *)calloc((size_t)w * (size_t)h, 4);
    char tbuf[128] = "ZAX Window";
    if (title && title_len > 0) {
        int n = title_len < 127 ? (int)title_len : 127;
        memcpy(tbuf, title, (size_t)n); tbuf[n] = '\0';
    }
    RECT rc = {0, 0, (LONG)w, (LONG)h};
    AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, FALSE);
    ww->hwnd = CreateWindowExA(0, "ZaxWindow", tbuf, WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                               CW_USEDEFAULT, CW_USEDEFAULT, rc.right - rc.left, rc.bottom - rc.top,
                               NULL, NULL, GetModuleHandleA(NULL), NULL);
    SetWindowLongPtrA(ww->hwnd, GWLP_USERDATA, (LONG_PTR)slot);
    return slot;
}

static void p_win_close(int64_t id) {
    if (id < 1 || id > ZAX_GUI_MAX_WINDOWS || !g_wins[id].used) return;
    if (g_wins[id].hwnd) DestroyWindow(g_wins[id].hwnd);
    free(g_wins[id].fb);
    memset(&g_wins[id], 0, sizeof(Win32Win));
}

static int64_t p_win_poll(void) {
    MSG msg;
    while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    for (int i = 1; i <= ZAX_GUI_MAX_WINDOWS; i++) if (g_wins[i].used && g_wins[i].open) return 1;
    return 0;
}

static int64_t p_win_is_open(int64_t id) { return (id >= 1 && id <= ZAX_GUI_MAX_WINDOWS && g_wins[id].used && g_wins[id].open); }
static int64_t p_win_key(int64_t id) {
    if (id < 1 || id > ZAX_GUI_MAX_WINDOWS || !g_wins[id].used) return 0;
    int64_t k = g_wins[id].last_key; g_wins[id].last_key = 0; return k;
}
static int64_t p_win_mx(int64_t id) { return (id >= 1 && id <= ZAX_GUI_MAX_WINDOWS && g_wins[id].used) ? g_wins[id].mx : 0; }
static int64_t p_win_my(int64_t id) { return (id >= 1 && id <= ZAX_GUI_MAX_WINDOWS && g_wins[id].used) ? g_wins[id].my : 0; }
static int64_t p_win_mb(int64_t id) { return (id >= 1 && id <= ZAX_GUI_MAX_WINDOWS && g_wins[id].used) ? g_wins[id].mb : 0; }
static void p_win_cls(int64_t id, int64_t rgb) { if (p_win_is_open(id)) zax_gui_draw_rect_buf(g_wins[id].fb, g_wins[id].width, g_wins[id].height, 0, 0, g_wins[id].width, g_wins[id].height, (uint32_t)rgb); }
static void p_win_pix(int64_t id, int64_t x, int64_t y, int64_t rgb) { if (p_win_is_open(id)) zax_gui_draw_pixel_buf(g_wins[id].fb, g_wins[id].width, g_wins[id].height, (int)x, (int)y, (uint32_t)rgb); }
static void p_win_rect(int64_t id, int64_t x, int64_t y, int64_t w, int64_t h, int64_t rgb) { if (p_win_is_open(id)) zax_gui_draw_rect_buf(g_wins[id].fb, g_wins[id].width, g_wins[id].height, (int)x, (int)y, (int)w, (int)h, (uint32_t)rgb); }
static void p_win_line(int64_t id, int64_t x0, int64_t y0, int64_t x1, int64_t y1, int64_t rgb) { if (p_win_is_open(id)) zax_gui_draw_line_buf(g_wins[id].fb, g_wins[id].width, g_wins[id].height, (int)x0, (int)y0, (int)x1, (int)y1, (uint32_t)rgb); }
static void p_win_text(int64_t id, int64_t x, int64_t y, int64_t rgb, const char *s, int64_t len) { if (p_win_is_open(id)) zax_gui_draw_text_buf(g_wins[id].fb, g_wins[id].width, g_wins[id].height, (int)x, (int)y, (uint32_t)rgb, s, (int)len); }
static void p_win_flip(int64_t id) { if (p_win_is_open(id)) { InvalidateRect(g_wins[id].hwnd, NULL, FALSE); UpdateWindow(g_wins[id].hwnd); } }

#else /* Linux / POSIX (dlopen libX11.so.6 dynamically — zero build-time X11 dependency) */
#include <dlfcn.h>

typedef unsigned long XID;
typedef struct {
    int used, open, width, height;
    uint32_t *fb;
    XID win;
    void *ximg;
    int64_t last_key, mx, my, mb;
} LinWin;

static LinWin g_wins[ZAX_GUI_MAX_WINDOWS + 1];
static void *g_x11 = NULL;
static void *g_dpy = NULL;
static XID g_wm_del = 0;

/* Minimal X11 function pointers */
static void *(*x_open_dpy)(const char *) = NULL;
static int   (*x_default_scr)(void *) = NULL;
static XID   (*x_root_win)(void *, int) = NULL;
static XID   (*x_create_win)(void *, XID, int, int, unsigned int, unsigned int, unsigned int, unsigned long, unsigned long) = NULL;
static int   (*x_map_win)(void *, XID) = NULL;
static int   (*x_destroy_win)(void *, XID) = NULL;
static int   (*x_store_name)(void *, XID, const char *) = NULL;
static int   (*x_select_input)(void *, XID, long) = NULL;
static XID   (*x_intern_atom)(void *, const char *, int) = NULL;
static int   (*x_set_wm_prot)(void *, XID, XID *, int) = NULL;
static int   (*x_pending)(void *) = NULL;
static int   (*x_next_event)(void *, void *) = NULL;
static void *(*x_default_gc)(void *, int) = NULL;
static void *(*x_default_vis)(void *, int) = NULL;
static int   (*x_default_depth)(void *, int) = NULL;
static void *(*x_create_img)(void *, void *, unsigned int, int, int, char *, unsigned int, unsigned int, int, int) = NULL;
static int   (*x_put_img)(void *, XID, void *, void *, int, int, int, int, unsigned int, unsigned int) = NULL;
static int   (*x_flush)(void *) = NULL;

static int ensure_x11(void) {
    if (g_dpy) return 1;
    if (!g_x11) g_x11 = dlopen("libX11.so.6", RTLD_LAZY);
    if (!g_x11) g_x11 = dlopen("libX11.so", RTLD_LAZY);
    if (!g_x11) return 0;
    *(void **)(&x_open_dpy) = dlsym(g_x11, "XOpenDisplay");
    *(void **)(&x_default_scr) = dlsym(g_x11, "XDefaultScreen");
    *(void **)(&x_root_win) = dlsym(g_x11, "XRootWindow");
    *(void **)(&x_create_win) = dlsym(g_x11, "XCreateSimpleWindow");
    *(void **)(&x_map_win) = dlsym(g_x11, "XMapWindow");
    *(void **)(&x_destroy_win) = dlsym(g_x11, "XDestroyWindow");
    *(void **)(&x_store_name) = dlsym(g_x11, "XStoreName");
    *(void **)(&x_select_input) = dlsym(g_x11, "XSelectInput");
    *(void **)(&x_intern_atom) = dlsym(g_x11, "XInternAtom");
    *(void **)(&x_set_wm_prot) = dlsym(g_x11, "XSetWMProtocols");
    *(void **)(&x_pending) = dlsym(g_x11, "XPending");
    *(void **)(&x_next_event) = dlsym(g_x11, "XNextEvent");
    *(void **)(&x_default_gc) = dlsym(g_x11, "XDefaultGC");
    *(void **)(&x_default_vis) = dlsym(g_x11, "XDefaultVisual");
    *(void **)(&x_default_depth) = dlsym(g_x11, "XDefaultDepth");
    *(void **)(&x_create_img) = dlsym(g_x11, "XCreateImage");
    *(void **)(&x_put_img) = dlsym(g_x11, "XPutImage");
    *(void **)(&x_flush) = dlsym(g_x11, "XFlush");
    if (!x_open_dpy) return 0;
    g_dpy = x_open_dpy(NULL);
    if (!g_dpy) return 0;
    g_wm_del = x_intern_atom(g_dpy, "WM_DELETE_WINDOW", 0);
    return 1;
}

static int64_t p_win_create(int64_t w, int64_t h, const char *title, int64_t title_len) {
    if (!ensure_x11()) return 0;
    int slot = -1;
    for (int i = 1; i <= ZAX_GUI_MAX_WINDOWS; i++) if (!g_wins[i].used) { slot = i; break; }
    if (slot < 0) return 0;
    LinWin *lw = &g_wins[slot];
    memset(lw, 0, sizeof(*lw));
    lw->used = 1; lw->open = 1; lw->width = (int)w; lw->height = (int)h;
    lw->fb = (uint32_t *)calloc((size_t)w * (size_t)h, 4);
    int scr = x_default_scr(g_dpy);
    lw->win = x_create_win(g_dpy, x_root_win(g_dpy, scr), 100, 100, (unsigned)w, (unsigned)h, 1, 0, 0);
    char tbuf[128] = "ZAX Window";
    if (title && title_len > 0) {
        int n = title_len < 127 ? (int)title_len : 127;
        memcpy(tbuf, title, (size_t)n); tbuf[n] = '\0';
    }
    x_store_name(g_dpy, lw->win, tbuf);
    x_select_input(g_dpy, lw->win, (1L<<0)|(1L<<2)|(1L<<3)|(1L<<6)|(1L<<15));
    x_set_wm_prot(g_dpy, lw->win, &g_wm_del, 1);
    x_map_win(g_dpy, lw->win);
    lw->ximg = x_create_img(g_dpy, x_default_vis(g_dpy, scr), (unsigned)x_default_depth(g_dpy, scr),
                            2 /* ZPixmap */, 0, (char *)lw->fb, (unsigned)w, (unsigned)h, 32, 0);
    x_flush(g_dpy);
    return slot;
}

static void p_win_close(int64_t id) {
    if (id < 1 || id > ZAX_GUI_MAX_WINDOWS || !g_wins[id].used) return;
    if (g_dpy && g_wins[id].win) x_destroy_win(g_dpy, g_wins[id].win);
    free(g_wins[id].fb);
    memset(&g_wins[id], 0, sizeof(LinWin));
}

static int64_t p_win_poll(void) {
    if (!g_dpy) return 0;
    uint8_t evbuf[256];
    while (x_pending(g_dpy) > 0) {
        x_next_event(g_dpy, evbuf);
        int type = *(int *)evbuf;
        XID ewin = *(XID *)(evbuf + sizeof(int) + sizeof(unsigned long) + sizeof(int) + sizeof(void *));
        for (int i = 1; i <= ZAX_GUI_MAX_WINDOWS; i++) {
            if (g_wins[i].used && g_wins[i].win == ewin) {
                if (type == 33 /* ClientMessage */) g_wins[i].open = 0;
                break;
            }
        }
    }
    for (int i = 1; i <= ZAX_GUI_MAX_WINDOWS; i++) if (g_wins[i].used && g_wins[i].open) return 1;
    return 0;
}

static int64_t p_win_is_open(int64_t id) { return (id >= 1 && id <= ZAX_GUI_MAX_WINDOWS && g_wins[id].used && g_wins[id].open); }
static int64_t p_win_key(int64_t id) { (void)id; return 0; }
static int64_t p_win_mx(int64_t id) { return (id >= 1 && id <= ZAX_GUI_MAX_WINDOWS && g_wins[id].used) ? g_wins[id].mx : 0; }
static int64_t p_win_my(int64_t id) { return (id >= 1 && id <= ZAX_GUI_MAX_WINDOWS && g_wins[id].used) ? g_wins[id].my : 0; }
static int64_t p_win_mb(int64_t id) { return (id >= 1 && id <= ZAX_GUI_MAX_WINDOWS && g_wins[id].used) ? g_wins[id].mb : 0; }
static void p_win_cls(int64_t id, int64_t rgb) { if (p_win_is_open(id)) zax_gui_draw_rect_buf(g_wins[id].fb, g_wins[id].width, g_wins[id].height, 0, 0, g_wins[id].width, g_wins[id].height, (uint32_t)rgb); }
static void p_win_pix(int64_t id, int64_t x, int64_t y, int64_t rgb) { if (p_win_is_open(id)) zax_gui_draw_pixel_buf(g_wins[id].fb, g_wins[id].width, g_wins[id].height, (int)x, (int)y, (uint32_t)rgb); }
static void p_win_rect(int64_t id, int64_t x, int64_t y, int64_t w, int64_t h, int64_t rgb) { if (p_win_is_open(id)) zax_gui_draw_rect_buf(g_wins[id].fb, g_wins[id].width, g_wins[id].height, (int)x, (int)y, (int)w, (int)h, (uint32_t)rgb); }
static void p_win_line(int64_t id, int64_t x0, int64_t y0, int64_t x1, int64_t y1, int64_t rgb) { if (p_win_is_open(id)) zax_gui_draw_line_buf(g_wins[id].fb, g_wins[id].width, g_wins[id].height, (int)x0, (int)y0, (int)x1, (int)y1, (uint32_t)rgb); }
static void p_win_text(int64_t id, int64_t x, int64_t y, int64_t rgb, const char *s, int64_t len) { if (p_win_is_open(id)) zax_gui_draw_text_buf(g_wins[id].fb, g_wins[id].width, g_wins[id].height, (int)x, (int)y, (uint32_t)rgb, s, (int)len); }
static void p_win_flip(int64_t id) {
    if (!g_dpy || !p_win_is_open(id) || !g_wins[id].ximg) return;
    int scr = x_default_scr(g_dpy);
    x_put_img(g_dpy, g_wins[id].win, x_default_gc(g_dpy, scr), g_wins[id].ximg,
              0, 0, 0, 0, (unsigned)g_wins[id].width, (unsigned)g_wins[id].height);
    x_flush(g_dpy);
}
#endif

static const ZaxGuiVTable PORTABLE_VTABLE = {
    p_win_create, p_win_close, p_win_poll, p_win_is_open,
    p_win_key, p_win_mx, p_win_my, p_win_mb,
    p_win_cls, p_win_pix, p_win_rect, p_win_line, p_win_text, p_win_flip
};

const ZaxGuiVTable *zax_gui_get_vtable(void) {
    return &PORTABLE_VTABLE;
}
