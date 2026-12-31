// Keep the WineWindow, its input queue and its render surfaces together as
// AppKit moves it between Spaces. Never resize a mirror or warp the pointer.
#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>
#import <objc/message.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include "banner.h"
#import "camera.h"
#import "session.h"
#import "swizzle.h"

typedef NS_ENUM(unsigned, NPPhase) { NPWindowed, NPEntering, NPFullscreen, NPExiting };

@interface NPGameWindow : NSObject
@property NPPhase phase;
@property BOOL pending, manualExit, automatic, windowedRequest, hasFrame, reported;
@property BOOL correcting;
@property BOOL expanding;
@property uint32_t hwnd;
@property id surfaceObserver;
@property NPGameMenuBar *menuBar;
@property NSRect lastFrame, launchFrame;
@property CGFloat launchAlpha;
@property NSWindowCollectionBehavior previousBehavior;
@property NSWindowLevel previousLevel;
@property CGFloat menuInset;
@property NSSize previousMin, previousMax;
@property NSWindowAnimationBehavior animation;
@end
@implementation NPGameWindow
- (void)dealloc
{
    if (_surfaceObserver) [NSNotificationCenter.defaultCenter removeObserver:_surfaceObserver];
}
@end

static const char stateKey;
static void (*wineSetFrame)(NSWindow *, SEL, NSRect, BOOL);
static void (*wineAnimateFrame)(NSWindow *, SEL, NSRect, BOOL, BOOL);
static void (*wineDisplaysChanged)(id, SEL, BOOL);
static NSRect (*wineConstrain)(NSWindow *, SEL, NSRect, NSScreen *);
static BOOL enabled, trace;
static __weak NSWindow *primary;
static __weak NSWindow *startupBanner;
static void (*wineOrder)(NSWindow *, SEL, id, id, BOOL);
static void (*wineOut)(NSWindow *, SEL);
static void (*wineClose)(NSWindow *, SEL, NSNotification *);
static void (*wineKey)(NSWindow *, SEL, NSNotification *);
static void (*wineAdjust)(NSWindow *, SEL, NSWindowCollectionBehavior);
static void (*wineFrame)(NSWindow *, SEL, NSRect);
static void (*winePost)(NSWindow *, SEL, NSRect, BOOL, BOOL, BOOL);
static NSInteger (*wineLevel)(NSWindow *, SEL, BOOL);
static void (*wineToggle)(NSWindow *, SEL, id);
static void (*appKitToggle)(NSWindow *, SEL, id);
static NSSize (*wineSize)(NSWindow *, SEL, NSWindow *, NSSize);
static void (*wineWillEnter)(NSWindow *, SEL, id);
static void (*wineDidEnter)(NSWindow *, SEL, id);
static void (*wineWillExit)(NSWindow *, SEL, id);
static void (*wineDidExit)(NSWindow *, SEL, id);
static void (*wineEnterFailed)(NSWindow *, SEL, id);
static void (*wineExitFailed)(NSWindow *, SEL, id);

static NPGameWindow *state(NSWindow *w)
{
    return objc_getAssociatedObject(w, &stateKey);
}

static BOOL game_owns_screen(NSWindow *w)
{
    NPPhase phase = state(w).phase;
    return primary == w && (phase == NPEntering || phase == NPFullscreen);
}

static void update_camera(NSWindow *w)
{
    NPGameWindow *s = state(w);
    if (s.phase == NPFullscreen && w == primary && !s.menuBar)
        s.menuBar = [NPGameMenuBar attachToWindow:w trace:trace];
}

static NPGameWindow *track(NSWindow *w)
{
    NPGameWindow *s = state(w);
    if (!s) {
        s = [NPGameWindow new];
        objc_setAssociatedObject(w, &stateKey, s, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return s;
}

static void log_window(NSWindow *w, const char *event)
{
    if (!trace) return;
    fprintf(stderr, "game-space[%d] %s #%ld %s style=%lx behavior=%lx level=%ld policy=%ld key=%d active=%d menu=%ld\n",
            getpid(), event, (long)w.windowNumber, NSStringFromRect(w.frame).UTF8String,
            (unsigned long)w.styleMask, (unsigned long)w.collectionBehavior, (long)w.level,
            (long)NSApp.activationPolicy, w.isKeyWindow, NSApp.isActive, (long)NSApp.mainMenu.numberOfItems);
}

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

static BOOL eligible(NSWindow *w)
{
    if (w.isMiniaturized || w.ignoresMouseEvents || (w.alphaValue <= 0 && !state(w).launchAlpha) ||
        owned(w) || flag(w, "disabled") || flag(w, "noForeground") || flag(w, "preventsAppActivation") ||
        flag(w, "isEmptyShaped") || flag(w, "closing")) return NO;
    if (w.styleMask & (NSWindowStyleMaskNonactivatingPanel | NSWindowStyleMaskUtilityWindow |
                       NSWindowStyleMaskDocModalWindow | NSWindowStyleMaskHUDWindow)) return NO;
    if (w.collectionBehavior & (NSWindowCollectionBehaviorTransient | NSWindowCollectionBehaviorIgnoresCycle))
        return NO;
    NSSize size = w.frame.size;
    return size.width >= 300 && size.height >= 200;
}

static BOOL candidate(NSWindow *w)
{
    return w.isVisible && eligible(w);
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

static BOOL fullscreen_game(NSWindow *w)
{
    return !(w.styleMask & NSWindowStyleMaskTitled) &&
           (covers(w.frame.size, w.screen) || rendered(w.contentView));
}

static void reveal_launch(NSWindow *w, NPGameWindow *s)
{
    if (!s.launchAlpha) return;
    CGFloat alpha = s.launchAlpha;
    s.launchAlpha = 0;
    if (w.alphaValue == 0) w.alphaValue = alpha;
}

// Wine orders the game before the session has chosen its foreground process.
// Hide only the first automatic fullscreen launch, without delaying Wine's
// window creation, activation or render surface setup.
static void hold_launch(NSWindow *w, NPGameWindow *s)
{
    if (!enabled || primary || NSApp.hidden || s.phase != NPWindowed || s.manualExit ||
        s.launchAlpha || s.reported || (w.styleMask & NSWindowStyleMaskFullScreen) ||
        !eligible(w) || !fullscreen_game(w)) return;
    s.launchAlpha = w.alphaValue;
    w.alphaValue = 0;
}

// Unreal orders a centered, untitled tool window before its main window.
// The main window can already have a Metal view while the splash is still
// visible. Starting a Space then carries the splash over the first frame.
static BOOL startup_banner(NSWindow *w)
{
    const NSWindowCollectionBehavior mask = NSWindowCollectionBehaviorTransient |
                                            NSWindowCollectionBehaviorIgnoresCycle;
    if (!w.isVisible || w.isMiniaturized || w.alphaValue <= 0 ||
        (w.collectionBehavior & mask) != mask || (w.styleMask & NSWindowStyleMaskTitled) ||
        w.title.length || owned(w) || rendered(w.contentView)) return NO;
    NSRect frame = w.frame, screen = w.screen.frame;
    return !NSIsEmptyRect(frame) && NSWidth(frame) < NSWidth(screen) && NSHeight(frame) < NSHeight(screen) &&
           fabs(NSMidX(frame) - NSMidX(screen)) <= 1 && fabs(NSMidY(frame) - NSMidY(screen)) <= 1;
}

static void release_banner(NSWindow *w)
{
    if (!w || w != startupBanner) return;
    startupBanner = nil;
    if (w.level == NSFloatingWindowLevel) w.level = state(w).previousLevel;
    log_window(w, "splash dismissed");
}

static void show_banner(NSWindow *w)
{
    if (w != startupBanner) {
        release_banner(startupBanner);
        track(w).previousLevel = w.level;
        startupBanner = w;
    }
    // Wine orders the splash while the process is still an accessory.
    // Keep it above Steam and the incoming game without taking focus.
    if (w.level < NSFloatingWindowLevel) w.level = NSFloatingWindowLevel;
    [w orderFrontRegardless];
    log_window(w, "splash");
}

static BOOL transition(NSWindow *w, NPGameWindow *s, uint32_t action)
{
    const char *dir = getenv("NOTPROTON_GAME_SESSION");
    if (!dir || !getenv("NOTPROTON_VIRTUAL_DISPLAY")) return NO;
    if (action != NP_LEAVE) {
        SEL sel = sel_registerName("hwnd");
        if (![w respondsToSelector:sel]) return NO;
        s.hwnd = (uint32_t)(uintptr_t)((void *(*)(id, SEL))objc_msgSend)(w, sel);
    }
    if (!s.hwnd) return NO;
    struct np_transition event = {s.hwnd, action};
    if (action == NP_LEAVE) s.hwnd = 0;
    char path[PATH_MAX];
    if (snprintf(path, sizeof path, "%s/fullscreen", dir) >= (int)sizeof path) return NO;
    // A write-only nonblocking open fails if the worker has already gone.
    // The game must survive a worker exit between open and write, too.
    int fd = open(path, O_WRONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
    struct stat st;
    BOOL sent = fd >= 0 && !fstat(fd, &st) && S_ISFIFO(st.st_mode) && st.st_uid == geteuid() &&
                !fcntl(fd, F_SETNOSIGPIPE, 1) &&
                write(fd, &event, sizeof event) == sizeof event;
    if (trace) fprintf(stderr, "game-space: hwnd=%x transition=%u sent=%d\n", event.hwnd, action, sent);
    if (fd >= 0) close(fd);
    return sent;
}

// Wine centers its virtual monitor when converting pointer positions. Some
// Metal backends instead pin the drawable to a corner of the native window.
// Move just that full-size surface, never stretch it or reposition child UI.
static void center_surface(NSWindow *w, NSView *view)
{
    if (!view || view.isHidden || ![view.layer isKindOfClass:CAMetalLayer.class] ||
        !covers(view.frame.size, w.screen)) return;
    NSRect frame = view.frame, bounds = w.contentView.bounds;
    if (NSWidth(frame) > NSWidth(bounds) + 1 || NSHeight(frame) > NSHeight(bounds) + 1) return;
    NSPoint origin = NSMakePoint(NSMidX(bounds) - NSWidth(frame) * .5,
                                 NSMidY(bounds) - NSHeight(frame) * .5);
    if (fabs(origin.x - frame.origin.x) < .25 && fabs(origin.y - frame.origin.y) < .25) return;
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    [view setFrameOrigin:origin];
    [CATransaction commit];
    if (trace) fprintf(stderr, "game-space: centered drawable %s\n", NSStringFromRect(view.frame).UTF8String);
}

static void watch_surface(NSWindow *w, NPGameWindow *s)
{
    if (!getenv("NOTPROTON_VIRTUAL_DISPLAY") || ![w.contentView isKindOfClass:NSView.class]) return;
    __weak NSWindow *weak = w;
    s.surfaceObserver = [NSNotificationCenter.defaultCenter
        addObserverForName:NSViewFrameDidChangeNotification object:nil queue:nil
        usingBlock:^(NSNotification *note) {
            NSWindow *window = weak;
            NSView *view = note.object;
            if (window && view.superview == window.contentView && state(window).phase == NPFullscreen)
                center_surface(window, view);
        }];
    for (NSView *view in w.contentView.subviews) center_surface(w, view);
}

static void end_transition(NSWindow *w, NPGameWindow *s)
{
    if (s.hwnd) transition(w, s, NP_LEAVE);
    if (s.surfaceObserver) [NSNotificationCenter.defaultCenter removeObserver:s.surfaceObserver];
    s.surfaceObserver = nil;
    s.expanding = NO;
}

static const NSWindowCollectionBehavior followsSpace =
    NSWindowCollectionBehaviorFullScreenAuxiliary | NSWindowCollectionBehaviorCanJoinAllSpaces |
    NSWindowCollectionBehaviorMoveToActiveSpace | NSWindowCollectionBehaviorCanJoinAllApplications;

static NSWindowCollectionBehavior behavior(NSWindowCollectionBehavior b, BOOL game)
{
    b &= ~(followsSpace | NSWindowCollectionBehaviorFullScreenPrimary | NSWindowCollectionBehaviorFullScreenNone);
    if (!game) return b | NSWindowCollectionBehaviorFullScreenNone;
    b &= ~(NSWindowCollectionBehaviorFullScreenAllowsTiling | NSWindowCollectionBehaviorTransient |
           NSWindowCollectionBehaviorIgnoresCycle | NSWindowCollectionBehaviorAuxiliary);
    return b | NSWindowCollectionBehaviorFullScreenPrimary | NSWindowCollectionBehaviorManaged |
           NSWindowCollectionBehaviorParticipatesInCycle | NSWindowCollectionBehaviorFullScreenDisallowsTiling;
}

static void set_behavior(NSWindow *w, NSWindowCollectionBehavior b)
{
    if (w.collectionBehavior != b) w.collectionBehavior = b;
}

static void schedule(NSWindow *w);
static void exit_space(NSWindow *w, BOOL manual);

static void restore(NSWindow *w, NPGameWindow *s)
{
    if (!s || s.phase == NPWindowed) return;
    end_transition(w, s);
    if (primary == w) primary = nil;
    s.menuBar = nil;
    if (!NSIsEmptyRect(s.launchFrame) && !s.hasFrame)
        [w setFrame:s.launchFrame display:YES animate:NO];
    s.launchFrame = NSZeroRect;
    s.phase = NPWindowed;
    w.animationBehavior = s.animation;
    w.level = s.previousLevel;
    w.contentMinSize = s.previousMin;
    w.contentMaxSize = s.previousMax;
    set_behavior(w, s.previousBehavior);
    if (s.hasFrame) {
        s.hasFrame = NO;
        wineFrame(w, sel_registerName("setFrameFromWine:"), s.lastFrame);
    }
    s.windowedRequest = NO;
    s.automatic = NO;
}

static void begin_space(NSWindow *w, BOOL automatic)
{
    if (!candidate(w) || (primary && primary != w) || (w.styleMask & NSWindowStyleMaskFullScreen)) return;
    NPGameWindow *s = track(w);
    if (s.phase != NPWindowed) return;
    primary = w;
    s.phase = NPEntering;
    s.automatic = automatic;
    s.manualExit = NO;
    s.previousBehavior = w.collectionBehavior;
    s.previousLevel = w.level;
    s.menuInset = NSMaxY(w.screen.frame) - NSMaxY(w.screen.visibleFrame);
    s.previousMin = w.contentMinSize;
    s.previousMax = w.contentMaxSize;
    s.animation = w.animationBehavior;
    set_behavior(w, behavior(w.collectionBehavior, YES));
    w.contentMinSize = NSZeroSize;
    w.contentMaxSize = NSMakeSize(CGFLOAT_MAX, CGFLOAT_MAX);
    w.level = NSNormalWindowLevel;
    if (!w.isKeyWindow && w.canBecomeKeyWindow) [w makeKeyWindow];
    s.expanding = automatic && !covers(w.frame.size, w.screen);
    // Drop startup banners from Wine's hit testing before the Space animation.
    // Check once more on completion for windows ordered during the transition.
    transition(w, s, NP_ENTER);
    if (!s.expanding && getenv("NOTPROTON_VIRTUAL_DISPLAY") && [w.contentView isKindOfClass:NSView.class])
        for (NSView *view in w.contentView.subviews) center_surface(w, view);
    // Give AppKit a distinct starting rectangle even for a desktop-sized
    // Wine window. NPEntering keeps this temporary geometry out of WM_SIZE.
    if (automatic && s.launchAlpha && !s.expanding) {
        s.launchFrame = w.frame;
        NSRect start = NSInsetRect(w.frame, round(NSWidth(w.frame) / 8), round(NSHeight(w.frame) / 8));
        start.origin.x = round(NSMidX(w.screen.frame) - NSWidth(start) / 2);
        start.origin.y = round(NSMidY(w.screen.frame) - NSHeight(start) / 2);
        [w setFrame:start display:YES animate:NO];
    }
    reveal_launch(w, s);
    log_window(w, "enter");
    appKitToggle(w, @selector(toggleFullScreen:), nil);
}

static void exit_space(NSWindow *w, BOOL manual)
{
    NPGameWindow *s = state(w);
    if (s.phase == NPEntering) { s.windowedRequest = YES; s.manualExit = manual; return; }
    if (s.phase != NPFullscreen) return;
    s.manualExit = manual;
    s.phase = NPExiting;
    log_window(w, "exit");
    appKitToggle(w, @selector(toggleFullScreen:), nil);
}

static void toggle(NSWindow *w)
{
    if (!enabled) { [w toggleFullScreen:nil]; return; }
    if (state(w).phase != NPWindowed) exit_space(w, YES);
    else if (w.styleMask & NSWindowStyleMaskFullScreen) wineToggle(w, @selector(toggleFullScreen:), nil);
    else begin_space(w, NO);
}

static void toggle_action(NSWindow *w, SEL sel, id sender)
{
    if (state(w).phase != NPWindowed || candidate(w)) toggle(w);
    else wineToggle(w, sel, sender);
}

static void evaluate(NSWindow *w, NPGameWindow *s)
{
    if (!w || state(w) != s) return;
    s.pending = NO;
    if (w == startupBanner && !startup_banner(w)) release_banner(w);
    if (!candidate(w)) { reveal_launch(w, s); return; }
    if (s.phase == NPFullscreen) {
        if (s.windowedRequest) exit_space(w, s.manualExit);
        return;
    }
    if (s.phase != NPWindowed) return;
    BOOL game = fullscreen_game(w);
    if (!game || primary || NSApp.hidden || s.manualExit || (w.styleMask & NSWindowStyleMaskFullScreen))
        reveal_launch(w, s);
    if (enabled && game && !primary && !s.manualExit && startup_banner(startupBanner)) {
        // Defer foreground activation as well as the automatic Space. Wine
        // can hide the splash without sending the game another frame event.
        if (trace && !s.reported) log_window(w, "waiting for splash");
        schedule(w);
        return;
    }
    np_session_present(w, game || rendered(w.contentView));
    // Bound the wait for promotion, counting from the end of any splash.
    // Another process may win ownership or the watcher may stop responding.
    if (!s.reported && s.launchAlpha) {
        __weak NSWindow *weak = w;
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC), dispatch_get_main_queue(), ^{
            if (state(weak) == s) reveal_launch(weak, s);
        });
    }
    s.reported = YES;
    if (w.styleMask & NSWindowStyleMaskTitled) s.manualExit = NO;
    if (enabled && game && !s.manualExit && !primary && !NSApp.hidden && np_session_is_owner(w))
        begin_space(w, YES);
}

static void owner_ready(NSWindow *w)
{
    NPGameWindow *s = state(w);
    if (s && s.phase == NPWindowed) evaluate(w, s);
}

static void schedule(NSWindow *w)
{
    if (!w.isVisible || w.isMiniaturized) { reveal_launch(w, state(w)); return; }
    NPGameWindow *s = track(w);
    hold_launch(w, s);
    if (s.pending || s.phase == NPEntering || s.phase == NPExiting) return;
    s.pending = YES;
    __weak NSWindow *weak = w;
    int delay = s.phase == NPFullscreen ? 80 : 260;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, delay * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
        evaluate(weak, s);
    });
}

static void order_window(NSWindow *w, SEL cmd, id below, id above, BOOL activate)
{
    if (enabled && !w.isVisible) hold_launch(w, track(w));
    wineOrder(w, cmd, below, above, activate);
    if (!owned(w) && enabled && !(w.styleMask & NSWindowStyleMaskFullScreen) &&
        (w.collectionBehavior & followsSpace))
        set_behavior(w, behavior(w.collectionBehavior, NO));
    if (enabled && !primary && !NSApp.hidden) {
        if (startup_banner(w)) show_banner(w);
        else if (startup_banner(startupBanner) && candidate(w) && fullscreen_game(w))
            show_banner(startupBanner);
    }
    schedule(w);
}

static void became_key(NSWindow *w, SEL sel, NSNotification *note)
{
    wineKey(w, sel, note);
    update_camera(w);
    schedule(w);
}

static void forget(NSWindow *w)
{
    reveal_launch(w, state(w));
    state(w).menuBar = nil;
    release_banner(w);
    end_transition(w, state(w));
    if (state(w).reported) np_session_dismiss(w);
    if (primary == w) primary = nil;
    objc_setAssociatedObject(w, &stateKey, nil, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

static void order_out(NSWindow *w, SEL sel)
{
    wineOut(w, sel);
    if (!w.isVisible && !w.isMiniaturized && !NSApp.hidden) forget(w);
}

static void closing(NSWindow *w, SEL sel, NSNotification *note)
{
    if (!flag(w, "isFakingClose")) forget(w);
    wineClose(w, sel, note);
}

static void adjust(NSWindow *w, SEL sel, NSWindowCollectionBehavior b)
{
    NPGameWindow *s = state(w);
    if (s.phase != NPWindowed) {
        // Wine normally toggles a borderless window back out of full screen
        // whenever it reapplies WS_POPUP. Keep one transition in flight.
        set_behavior(w, behavior(b, YES));
        if (s.automatic && (w.styleMask & NSWindowStyleMaskTitled)) {
            s.windowedRequest = YES;
            schedule(w);
        }
        return;
    }
    wineAdjust(w, sel, b);
    if (!owned(w) && (w.collectionBehavior & followsSpace))
        set_behavior(w, behavior(w.collectionBehavior, NO));
    if (w.isVisible && (!s.reported || !(w.styleMask & NSWindowStyleMaskTitled))) schedule(w);
}

static NSInteger minimum_level(NSWindow *w, SEL sel, BOOL active)
{
    if (w == startupBanner) return MAX(NSFloatingWindowLevel, state(w).previousLevel);
    if (state(w).phase != NPWindowed || (!(w.styleMask & NSWindowStyleMaskTitled) &&
        !owned(w) && covers(w.frame.size, w.screen))) return NSNormalWindowLevel;
    return wineLevel(w, sel, active);
}

static void from_wine(NSWindow *w, SEL sel, NSRect rect)
{
    NPGameWindow *s = state(w);
    if (s.phase != NPWindowed && !NSIsEmptyRect(rect)) {
        s.lastFrame = rect;
        s.hasFrame = YES;
        if (s.automatic) {
            s.windowedRequest = (w.styleMask & NSWindowStyleMaskTitled) ||
                (!covers(rect.size, w.screen) && !rendered(w.contentView));
            if (s.windowedRequest) schedule(w);
        }
        return;
    }
    wineFrame(w, sel, rect);
    if (w.isVisible) schedule(w);
}

static void check_fullscreen_frame(NSWindow *w)
{
    NPGameWindow *s = state(w);
    if (s.phase != NPFullscreen || s.correcting || !w.screen || NSEqualRects(w.frame, w.screen.frame)) return;
    // AppKit sometimes commits its saved visible frame *after* our setter
    // returns. Reconcile once at the end of that layout pass. Never start a
    // second animation, and do not forward the temporary frame to the game.
    s.correcting = YES;
    __weak NSWindow *weak = w;
    dispatch_async(dispatch_get_main_queue(), ^{
        NSWindow *window = weak;
        if (state(window) == s && s.phase == NPFullscreen && window.screen &&
            !NSEqualRects(window.frame, window.screen.frame)) {
            window.contentMinSize = NSZeroSize;
            window.contentMaxSize = NSMakeSize(CGFLOAT_MAX, CGFLOAT_MAX);
            [window setFrame:window.screen.frame display:YES animate:NO];
            log_window(window, "aligned");
        }
        s.correcting = NO;
    });
}

static void post_frame(NSWindow *w, SEL sel, NSRect frame, BOOL fullscreen, BOOL resizing, BOOL skip)
{
    // Do not feed intermediate animation frames back to WM_SIZE. Wine owns
    // the virtual desktop and its pointer transform throughout the animation.
    NPGameWindow *s = state(w);
    NPPhase phase = s.phase;
    if (phase == NPEntering || phase == NPExiting) return;
    if (phase == NPFullscreen && w.screen) {
        if (trace) fprintf(stderr, "game-space: wine frame %s actual %s\n",
                           NSStringFromRect(frame).UTF8String, NSStringFromRect(w.frame).UTF8String);
        check_fullscreen_frame(w);
        // The game owns its Windows rectangle until we leave the Space.
        // A pending fullscreen resize would undo a simultaneous change
        // back to WS_OVERLAPPEDWINDOW on the game's message thread.
        if (s.automatic || s.windowedRequest) return;
        frame = w.screen.frame;
    }
    winePost(w, sel, frame, fullscreen, resizing, skip);
}

static NSSize fullscreen_size(NSWindow *w, SEL sel, NSWindow *window, NSSize proposed)
{
    if (state(w).phase != NPWindowed) return w.screen.frame.size;
    return wineSize(w, sel, window, proposed);
}

static void displays_changed(id controller, SEL sel, BOOL activating)
{
    // Wine re-probes the physical desktop on activation after a hardware mode
    // switch. A virtual mode survives activation, including the Space switch.
    if (!activating) wineDisplaysChanged(controller, sel, activating);
}

static BOOL is_desktop_frame(NSWindow *window, NSScreen *screen, NSRect frame)
{
    if (!screen) return NO;
    NSRect bounds = screen.frame;
    if (NSEqualSizes(frame.size, bounds.size)) return YES;
    // On activation AppKit can propose the area below the menu bar, even
    // *after* windowDidEnterFullScreen:. The menu must overlay the game.
    if (fabs(NSWidth(frame) - NSWidth(bounds)) > 1 || fabs(NSMinX(frame) - NSMinX(bounds)) > 1 ||
        fabs(NSMinY(frame) - NSMinY(bounds)) > 1) return NO;
    CGFloat inset = MAX(state(window).menuInset, NSMaxY(bounds) - NSMaxY(screen.visibleFrame));
    if ([screen respondsToSelector:@selector(safeAreaInsets)]) inset = MAX(inset, screen.safeAreaInsets.top);
    CGFloat gap = NSHeight(bounds) - NSHeight(frame);
    if (trace) fprintf(stderr, "game-space: reserved %.2f proposed %.2f\n", inset, gap);
    return gap > 0 && gap <= inset + 1;
}

static NSRect aligned(NSWindow *w, NSRect frame)
{
    NPPhase phase = state(w).phase;
    if (phase != NPEntering && phase != NPFullscreen) return frame;
    NSScreen *screen = w.screen;
    if (trace) fprintf(stderr, "game-space: frame %s in %s\n", NSStringFromRect(frame).UTF8String,
                       NSStringFromRect(screen.frame).UTF8String);
    if (is_desktop_frame(w, screen, frame)) return screen.frame;
    return frame;
}

static void set_frame(NSWindow *w, SEL sel, NSRect frame, BOOL display)
{
    if (state(w).phase == NPFullscreen && is_desktop_frame(w, w.screen, frame) &&
        NSEqualRects(w.frame, w.screen.frame)) return;
    wineSetFrame(w, sel, aligned(w, frame), display);
    check_fullscreen_frame(w);
}

static void animate_frame(NSWindow *w, SEL sel, NSRect frame, BOOL display, BOOL animate)
{
    if (state(w).phase == NPFullscreen && is_desktop_frame(w, w.screen, frame) &&
        NSEqualRects(w.frame, w.screen.frame)) return;
    wineAnimateFrame(w, sel, aligned(w, frame), display, animate);
    check_fullscreen_frame(w);
}

static NSRect constrain(NSWindow *w, SEL sel, NSRect proposed, NSScreen *screen)
{
    if ((state(w).phase == NPEntering || state(w).phase == NPFullscreen) &&
        is_desktop_frame(w, screen, proposed)) return screen.frame;
    return wineConstrain(w, sel, proposed, screen);
}

static void will_enter(NSWindow *w, SEL sel, id note)
{
    wineWillEnter(w, sel, note);
    log_window(w, "will enter");
}

static void did_enter(NSWindow *w, SEL sel, id note)
{
    wineDidEnter(w, sel, note);
    NPGameWindow *s = state(w);
    if (s.phase != NPEntering) return;
    NSScreen *screen = w.screen;
    if (screen && !NSEqualRects(w.frame, screen.frame)) {
        log_window(w, "align");
        [w setFrame:screen.frame display:YES];
    }
    s.phase = NPFullscreen;
    w.level = NSNormalWindowLevel;
    log_window(w, "did enter");
    update_camera(w);
    if (s.windowedRequest) { schedule(w); return; }
    if (!transition(w, s, s.expanding ? NP_EXPAND : NP_ENTER)) s.expanding = NO;
    if (!s.expanding) winePost(w, sel_registerName("postWindowFrameChanged:fullscreen:resizing:skipSizeMove:"),
                               w.frame, YES, NO, YES);
    watch_surface(w, s);
}

static void will_exit(NSWindow *w, SEL sel, id note)
{
    NPGameWindow *s = state(w);
    if (s.phase == NPFullscreen) { s.manualExit = YES; s.phase = NPExiting; }
    state(w).menuBar = nil;
    wineWillExit(w, sel, note);
    log_window(w, "will exit");
}

static void did_exit(NSWindow *w, SEL sel, id note)
{
    NPGameWindow *s = state(w);
    wineDidExit(w, sel, note);
    if (s.phase != NPExiting) return;
    restore(w, s);
    winePost(w, sel_registerName("postWindowFrameChanged:fullscreen:resizing:skipSizeMove:"),
             w.frame, NO, NO, YES);
    log_window(w, "did exit");
}

static void enter_failed(NSWindow *w, SEL sel, id sender)
{
    wineEnterFailed(w, sel, sender);
    NPGameWindow *s = state(w);
    s.manualExit = YES;
    restore(w, s);
    log_window(w, "failed to enter");
}

static void exit_failed(NSWindow *w, SEL sel, id sender)
{
    wineExitFailed(w, sel, sender);
    NPGameWindow *s = state(w);
    if (s.phase == NPExiting) s.phase = NPFullscreen;
    s.windowedRequest = NO;
    update_camera(w);
    log_window(w, "failed to exit");
}

void np_game_space_install(void)
{
    @autoreleasepool {
        Class cls = objc_getClass("WineWindow");
        if (!cls) return;
        const char *option = getenv("NOTPROTON_GAME_SPACE");
        enabled = !option || strcmp(option, "0");
        trace = getenv("NOTPROTON_GAME_SPACE_TRACE") != NULL;
        // A runner can change its private selectors independently of the app.
        // Never start a native transition we cannot finish or report to Wine.
        const char *required[] = {
            "setFrameFromWine:", "postWindowFrameChanged:fullscreen:resizing:skipSizeMove:",
            "adjustFullScreenBehavior:", "windowDidEnterFullScreen:", "windowDidExitFullScreen:",
            "windowDidFailToEnterFullScreen:", "windowDidFailToExitFullScreen:"
        };
        for (size_t i = 0; enabled && i < sizeof(required) / sizeof(*required); ++i) {
            if (!class_getInstanceMethod(cls, sel_registerName(required[i]))) {
                fprintf(stderr, "NotProton: WineWindow lacks %s, keeping Wine's fullscreen behavior\n", required[i]);
                enabled = NO;
            }
        }
        if (class_getInstanceMethod(cls, sel_registerName("orderBelow:orAbove:activate:")) &&
            class_getInstanceMethod(cls, sel_registerName("doOrderOut")) &&
            class_getInstanceMethod(cls, @selector(windowWillClose:)))
            np_session_install(toggle, owner_ready);
#define REPLACE(fn, name, imp) fn = (void *)np_replace(cls, sel_registerName(name), (IMP)imp)
        REPLACE(wineOrder, "orderBelow:orAbove:activate:", order_window);
        REPLACE(wineOut, "doOrderOut", order_out);
        REPLACE(wineKey, "windowDidBecomeKey:", became_key);
        REPLACE(wineClose, "windowWillClose:", closing);
        if (!enabled) return;
        const char *notch = getenv("NOTPROTON_INVADE_NOTCH");
        if (!notch || strcmp(notch, "0")) np_install_camera_frame(cls, game_owns_screen);
        if (getenv("NOTPROTON_VIRTUAL_DISPLAY"))
            wineDisplaysChanged = (void *)np_replace(objc_getClass("WineApplicationController"),
                sel_registerName("sendDisplaysChanged:"), (IMP)displays_changed);
        REPLACE(wineSetFrame, "setFrame:display:", set_frame);
        REPLACE(wineAnimateFrame, "setFrame:display:animate:", animate_frame);
        REPLACE(wineConstrain, "constrainFrameRect:toScreen:", constrain);
        appKitToggle = (void *)class_getMethodImplementation(NSWindow.class, @selector(toggleFullScreen:));
        REPLACE(wineAdjust, "adjustFullScreenBehavior:", adjust);
        REPLACE(wineFrame, "setFrameFromWine:", from_wine);
        REPLACE(winePost, "postWindowFrameChanged:fullscreen:resizing:skipSizeMove:", post_frame);
        REPLACE(wineLevel, "minimumLevelForActive:", minimum_level);
        REPLACE(wineToggle, "toggleFullScreen:", toggle_action);
        REPLACE(wineSize, "window:willUseFullScreenContentSize:", fullscreen_size);
        REPLACE(wineWillEnter, "windowWillEnterFullScreen:", will_enter);
        REPLACE(wineDidEnter, "windowDidEnterFullScreen:", did_enter);
        REPLACE(wineWillExit, "windowWillExitFullScreen:", will_exit);
        REPLACE(wineDidExit, "windowDidExitFullScreen:", did_exit);
        REPLACE(wineEnterFailed, "windowDidFailToEnterFullScreen:", enter_failed);
        REPLACE(wineExitFailed, "windowDidFailToExitFullScreen:", exit_failed);
#undef REPLACE
    }
}
