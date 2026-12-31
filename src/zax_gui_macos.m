#import <Cocoa/Cocoa.h>
#include "zax_gui.h"

extern void zax_gui_draw_pixel_buf(uint32_t *fb, int w, int h, int x, int y, uint32_t rgb);
extern void zax_gui_draw_rect_buf(uint32_t *fb, int w, int h, int x, int y, int rw, int rh, uint32_t rgb);
extern void zax_gui_draw_line_buf(uint32_t *fb, int w, int h, int x0, int y0, int x1, int y1, uint32_t rgb);
extern void zax_gui_draw_text_buf(uint32_t *fb, int w, int h, int x, int y, uint32_t rgb, const char *s, int len);

@interface ZaxCanvasView : NSView
@property (nonatomic, assign) int winIdx;
@end

@interface ZaxWinDelegate : NSObject <NSWindowDelegate>
@property (nonatomic, assign) int winIdx;
@end

typedef struct {
    BOOL used;
    BOOL open;
    int width;
    int height;
    uint32_t *fb;
    NSWindow * __strong window;
    ZaxCanvasView * __strong view;
    ZaxWinDelegate * __strong delegate;
    int64_t lastKey;
    int64_t mx;
    int64_t my;
    int64_t mb;
} MacWin;

static MacWin g_wins[ZAX_GUI_MAX_WINDOWS + 1];
static BOOL g_app_inited = NO;

static void ensure_app(void) {
    if (!g_app_inited) {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        [NSApp finishLaunching];
        g_app_inited = YES;
    }
}

@implementation ZaxCanvasView
- (BOOL)isFlipped { return YES; }
- (BOOL)acceptsFirstResponder { return YES; }

- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    MacWin *mw = &g_wins[self.winIdx];
    if (!mw->used || !mw->fb) return;

    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    CGContextRef ctx = CGBitmapContextCreate(
        mw->fb, (size_t)mw->width, (size_t)mw->height, 8, (size_t)mw->width * 4,
        cs, kCGImageAlphaNoneSkipFirst | kCGBitmapByteOrder32Little);
    if (ctx) {
        CGImageRef img = CGBitmapContextCreateImage(ctx);
        if (img) {
            CGContextRef nsctx = [[NSGraphicsContext currentContext] CGContext];
            CGContextDrawImage(nsctx, CGRectMake(0, 0, mw->width, mw->height), img);
            CGImageRelease(img);
        }
        CGContextRelease(ctx);
    }
    CGColorSpaceRelease(cs);
}

- (void)keyDown:(NSEvent *)event {
    NSString *chars = event.charactersIgnoringModifiers;
    if (chars.length > 0) {
        g_wins[self.winIdx].lastKey = (int64_t)[chars characterAtIndex:0];
    }
}

- (void)mouseMoved:(NSEvent *)event {
    NSPoint pt = [self convertPoint:event.locationInWindow fromView:nil];
    g_wins[self.winIdx].mx = (int64_t)pt.x;
    g_wins[self.winIdx].my = (int64_t)pt.y;
}

- (void)mouseDragged:(NSEvent *)event { [self mouseMoved:event]; }

- (void)mouseDown:(NSEvent *)event {
    [self mouseMoved:event];
    g_wins[self.winIdx].mb |= 1;
}
- (void)mouseUp:(NSEvent *)event {
    [self mouseMoved:event];
    g_wins[self.winIdx].mb &= ~1LL;
}
- (void)rightMouseDown:(NSEvent *)event {
    [self mouseMoved:event];
    g_wins[self.winIdx].mb |= 2;
}
- (void)rightMouseUp:(NSEvent *)event {
    [self mouseMoved:event];
    g_wins[self.winIdx].mb &= ~2LL;
}
@end

@implementation ZaxWinDelegate
- (void)windowWillClose:(NSNotification *)notification {
    (void)notification;
    g_wins[self.winIdx].open = NO;
}
@end

static int64_t mac_win_create(int64_t w, int64_t h, const char *title, int64_t title_len) {
    ensure_app();
    if (w < 16) w = 16;
    if (h < 16) h = 16;
    int slot = -1;
    for (int i = 1; i <= ZAX_GUI_MAX_WINDOWS; i++) {
        if (!g_wins[i].used) { slot = i; break; }
    }
    if (slot < 0) return 0;

    MacWin *mw = &g_wins[slot];
    mw->lastKey = 0; mw->mx = 0; mw->my = 0; mw->mb = 0;
    mw->used = YES;
    mw->open = YES;
    mw->width = (int)w;
    mw->height = (int)h;
    mw->fb = (uint32_t *)calloc((size_t)w * (size_t)h, sizeof(uint32_t));

    NSRect rect = NSMakeRect(120 + (slot - 1) * 40, 200 + (slot - 1) * 30, w, h);
    NSUInteger style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable;
    NSWindow *win = [[NSWindow alloc] initWithContentRect:rect
                                                styleMask:style
                                                  backing:NSBackingStoreBuffered
                                                    defer:NO];
    NSString *nsTitle = (title && title_len > 0)
        ? [[NSString alloc] initWithBytes:title length:(NSUInteger)title_len encoding:NSUTF8StringEncoding]
        : @"ZAX Window";
    win.title = nsTitle ?: @"ZAX Window";
    win.acceptsMouseMovedEvents = YES;

    ZaxCanvasView *view = [[ZaxCanvasView alloc] initWithFrame:NSMakeRect(0, 0, w, h)];
    view.winIdx = slot;
    ZaxWinDelegate *del = [[ZaxWinDelegate alloc] init];
    del.winIdx = slot;

    win.contentView = view;
    win.delegate = del;
    [win makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];

    mw->window = win;
    mw->view = view;
    mw->delegate = del;
    return (int64_t)slot;
}

static void mac_win_close(int64_t id) {
    if (id < 1 || id > ZAX_GUI_MAX_WINDOWS || !g_wins[id].used) return;
    MacWin *mw = &g_wins[id];
    mw->open = NO;
    mw->used = NO;
    if (mw->window) [mw->window close];
    mw->window = nil;
    mw->view = nil;
    mw->delegate = nil;
    free(mw->fb);
    mw->fb = NULL;
}

static int64_t mac_win_poll(void) {
    ensure_app();
    @autoreleasepool {
        for (;;) {
            NSEvent *ev = [NSApp nextEventMatchingMask:NSEventMaskAny
                                            untilDate:[NSDate distantPast]
                                               inMode:NSDefaultRunLoopMode
                                              dequeue:YES];
            if (!ev) break;
            [NSApp sendEvent:ev];
        }
    }
    int64_t any_open = 0;
    for (int i = 1; i <= ZAX_GUI_MAX_WINDOWS; i++) {
        if (g_wins[i].used && g_wins[i].open) { any_open = 1; break; }
    }
    return any_open;
}

static int64_t mac_win_is_open(int64_t id) {
    if (id < 1 || id > ZAX_GUI_MAX_WINDOWS) return 0;
    return (g_wins[id].used && g_wins[id].open) ? 1 : 0;
}

static int64_t mac_win_key(int64_t id) {
    if (id < 1 || id > ZAX_GUI_MAX_WINDOWS || !g_wins[id].used) return 0;
    int64_t k = g_wins[id].lastKey;
    g_wins[id].lastKey = 0;
    return k;
}

static int64_t mac_win_mx(int64_t id) {
    return (id >= 1 && id <= ZAX_GUI_MAX_WINDOWS && g_wins[id].used) ? g_wins[id].mx : 0;
}
static int64_t mac_win_my(int64_t id) {
    return (id >= 1 && id <= ZAX_GUI_MAX_WINDOWS && g_wins[id].used) ? g_wins[id].my : 0;
}
static int64_t mac_win_mb(int64_t id) {
    return (id >= 1 && id <= ZAX_GUI_MAX_WINDOWS && g_wins[id].used) ? g_wins[id].mb : 0;
}

static void mac_win_cls(int64_t id, int64_t rgb) {
    if (id < 1 || id > ZAX_GUI_MAX_WINDOWS || !g_wins[id].used) return;
    MacWin *mw = &g_wins[id];
    zax_gui_draw_rect_buf(mw->fb, mw->width, mw->height, 0, 0, mw->width, mw->height, (uint32_t)rgb);
}

static void mac_win_pix(int64_t id, int64_t x, int64_t y, int64_t rgb) {
    if (id < 1 || id > ZAX_GUI_MAX_WINDOWS || !g_wins[id].used) return;
    MacWin *mw = &g_wins[id];
    zax_gui_draw_pixel_buf(mw->fb, mw->width, mw->height, (int)x, (int)y, (uint32_t)rgb);
}

static void mac_win_rect(int64_t id, int64_t x, int64_t y, int64_t w, int64_t h, int64_t rgb) {
    if (id < 1 || id > ZAX_GUI_MAX_WINDOWS || !g_wins[id].used) return;
    MacWin *mw = &g_wins[id];
    zax_gui_draw_rect_buf(mw->fb, mw->width, mw->height, (int)x, (int)y, (int)w, (int)h, (uint32_t)rgb);
}

static void mac_win_line(int64_t id, int64_t x0, int64_t y0, int64_t x1, int64_t y1, int64_t rgb) {
    if (id < 1 || id > ZAX_GUI_MAX_WINDOWS || !g_wins[id].used) return;
    MacWin *mw = &g_wins[id];
    zax_gui_draw_line_buf(mw->fb, mw->width, mw->height, (int)x0, (int)y0, (int)x1, (int)y1, (uint32_t)rgb);
}

static void mac_win_text(int64_t id, int64_t x, int64_t y, int64_t rgb, const char *str, int64_t len) {
    if (id < 1 || id > ZAX_GUI_MAX_WINDOWS || !g_wins[id].used) return;
    MacWin *mw = &g_wins[id];
    zax_gui_draw_text_buf(mw->fb, mw->width, mw->height, (int)x, (int)y, (uint32_t)rgb, str, (int)len);
}

static void mac_win_flip(int64_t id) {
    if (id < 1 || id > ZAX_GUI_MAX_WINDOWS || !g_wins[id].used || !g_wins[id].view) return;
    [g_wins[id].view setNeedsDisplay:YES];
    [g_wins[id].view displayIfNeeded];
}

static const ZaxGuiVTable MAC_VTABLE = {
    mac_win_create,
    mac_win_close,
    mac_win_poll,
    mac_win_is_open,
    mac_win_key,
    mac_win_mx,
    mac_win_my,
    mac_win_mb,
    mac_win_cls,
    mac_win_pix,
    mac_win_rect,
    mac_win_line,
    mac_win_text,
    mac_win_flip
};

const ZaxGuiVTable *zax_gui_get_vtable(void) {
    return &MAC_VTABLE;
}
