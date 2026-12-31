// Report the top-level Wine window that can own the game's Dock icon.
#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>
#import <objc/message.h>
#import "session.h"
#import "swizzle.h"

static void (*wineOrder)(NSWindow *, SEL, id, id, BOOL);
static void (*wineOut)(NSWindow *, SEL);
static void (*wineClose)(NSWindow *, SEL, NSNotification *);
static void (*wineKey)(NSWindow *, SEL, NSNotification *);

static BOOL flag(id obj, const char *name)
{
    SEL sel = sel_registerName(name);
    return [obj respondsToSelector:sel] && ((BOOL (*)(id, SEL))objc_msgSend)(obj, sel);
}

static BOOL owned(NSWindow *w)
{
    SEL sel = sel_registerName("latentParentWindow");
    return w.parentWindow || w.sheetParent ||
           ([w respondsToSelector:sel] && ((id (*)(id, SEL))objc_msgSend)(w, sel));
}

static BOOL candidate(NSWindow *w)
{
    if (!w.isVisible || w.isMiniaturized || w.ignoresMouseEvents || w.alphaValue <= 0 ||
        owned(w) || flag(w, "disabled") || flag(w, "noForeground") || flag(w, "preventsAppActivation") ||
        flag(w, "isEmptyShaped") || flag(w, "closing")) return NO;
    if (w.styleMask & (NSWindowStyleMaskNonactivatingPanel | NSWindowStyleMaskUtilityWindow |
                       NSWindowStyleMaskDocModalWindow | NSWindowStyleMaskHUDWindow)) return NO;
    if (w.collectionBehavior & (NSWindowCollectionBehaviorTransient | NSWindowCollectionBehaviorIgnoresCycle))
        return NO;
    NSSize size = w.frame.size;
    return size.width >= 300 && size.height >= 200;
}

static BOOL rendered(NSView *view)
{
    if (!view || view.isHidden) return NO;
    if ([view.layer isKindOfClass:CAMetalLayer.class] || [view isKindOfClass:NSClassFromString(@"WineMetalView")] ||
        flag(view, "hasGLDescendant")) return YES;
    for (NSView *child in view.subviews)
        if (rendered(child)) return YES;
    return NO;
}

static BOOL covers(NSSize size, NSScreen *screen)
{
    NSSize bounds = screen.frame.size;
    if (bounds.width <= 0 || bounds.height <= 0) return NO;
    // A letterboxed mode occupies the full extent of one axis. Wine centers
    // the other axis, including its rounding to backing pixels.
    return (fabs(size.width - bounds.width) <= 1 && size.height >= bounds.height * .5) ||
           (fabs(size.height - bounds.height) <= 1 && size.width >= bounds.width * .5);
}

// Window creation can precede the game's first render surface.
static void schedule(NSWindow *w)
{
    static const char pending;
    if (objc_getAssociatedObject(w, &pending)) return;
    objc_setAssociatedObject(w, &pending, @YES, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    __weak NSWindow *weak = w;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 260 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
        NSWindow *window = weak;
        if (!window) return;
        objc_setAssociatedObject(window, &pending, nil, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
        if (!candidate(window)) return;
        BOOL borderless = !(window.styleMask & NSWindowStyleMaskTitled);
        np_session_present(window, (borderless && covers(window.frame.size, window.screen)) ||
                           rendered(window.contentView));
    });
}

static void order_window(NSWindow *w, SEL cmd, id below, id above, BOOL activate)
{
    wineOrder(w, cmd, below, above, activate);
    schedule(w);
}

static void became_key(NSWindow *w, SEL sel, NSNotification *note)
{
    wineKey(w, sel, note);
    schedule(w);
}

static void order_out(NSWindow *w, SEL sel)
{
    wineOut(w, sel);
    if (!w.isVisible && !w.isMiniaturized && !NSApp.hidden) np_session_dismiss(w);
}

static void closing(NSWindow *w, SEL sel, NSNotification *note)
{
    if (!flag(w, "isFakingClose")) np_session_dismiss(w);
    wineClose(w, sel, note);
}

void np_game_space_install(void)
{
    @autoreleasepool {
        Class cls = objc_getClass("WineWindow");
        if (!cls || !class_getInstanceMethod(cls, sel_registerName("orderBelow:orAbove:activate:")) ||
            !class_getInstanceMethod(cls, sel_registerName("doOrderOut")) ||
            !class_getInstanceMethod(cls, @selector(windowWillClose:)) || !np_session_install()) return;
#define REPLACE(fn, name, imp) fn = (void *)np_replace(cls, sel_registerName(name), (IMP)imp)
        REPLACE(wineOrder, "orderBelow:orAbove:activate:", order_window);
        REPLACE(wineOut, "doOrderOut", order_out);
        REPLACE(wineKey, "windowDidBecomeKey:", became_key);
        REPLACE(wineClose, "windowWillClose:", closing);
#undef REPLACE
    }
}
