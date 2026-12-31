// The hidden menu bar in a notched full-screen Space has its own opaque
// background, independent of the window's frame and of display compatibility.
// API reference: https://github.com/utmapp/UTM/blob/main/Platform/macOS/Display/VMDisplayWindow.swift
#import "camera.h"
#import "swizzle.h"
#include <dlfcn.h>

typedef NSRect (*FrameGetter)(NSWindow *, SEL);
static FrameGetter originalFrame, tileFrame;
static BOOL (*gameOwnsScreen)(NSWindow *);

static int32_t (*connectionID)(void);
static CFArrayRef (*windowSpaces)(int32_t, int32_t, CFArrayRef);
static int32_t (*spaceType)(int32_t, uint64_t);
static CFTypeRef (*beginTransaction)(int32_t);
static void (*setBarAlpha)(CFTypeRef, uint64_t, float);
static int32_t (*commitTransaction)(CFTypeRef, int32_t);

static BOOL signature(Class cls, const char *name, const char *encoding)
{
    Method method = class_getInstanceMethod(cls, sel_registerName(name));
    return method && !strcmp(method_getTypeEncoding(method), encoding);
}

static BOOL useCameraArea(NSScreen *screen)
{
    return screen.safeAreaInsets.top > 0 &&
           ![NSUserDefaults.standardUserDefaults boolForKey:@"AppleMenuBarVisibleInFullscreen"];
}

// AppKit must see the final frame from the first layout pass of the
// transition. A resize after didEnter alone can leave a masked top edge.
static NSRect cameraFrame(NSWindow *window, SEL selector)
{
    NSRect proposed = originalFrame(window, selector);
    if (!gameOwnsScreen(window) || !useCameraArea(window.screen)) return proposed;
    NSRect bounds = window.screen.frame;
    NSRect tile = tileFrame(window, sel_registerName("_tileFrameForFullScreen"));
    return NSEqualRects(tile, bounds) ? bounds : proposed;
}

void np_install_camera_frame(Class cls, BOOL (*isGame)(NSWindow *))
{
    // Private interfaces are optional. Don't touch NSWindow itself or
    // assume a particular Objective-C ABI on a future version of macOS.
    const char *rect = "{CGRect={CGPoint=dd}{CGSize=dd}}16@0:8";
    if (originalFrame || !signature(cls, "_frameForFullScreenMode", rect) ||
        !signature(cls, "_tileFrameForFullScreen", rect) ||
        !signature(cls, "_fullScreenContentController", "@16@0:8")) return;
#define LOOKUP(fn, name) if (!(fn = dlsym(RTLD_DEFAULT, name))) return
    LOOKUP(connectionID, "SLSMainConnectionID");
    LOOKUP(windowSpaces, "SLSCopySpacesForWindows");
    LOOKUP(spaceType, "SLSSpaceGetType");
    LOOKUP(beginTransaction, "SLSTransactionCreate");
    LOOKUP(setBarAlpha, "SLSTransactionSetMenuBarSystemOverrideAlpha");
    LOOKUP(commitTransaction, "SLSTransactionCommit");
#undef LOOKUP
    gameOwnsScreen = isGame;
    tileFrame = (FrameGetter)class_getMethodImplementation(cls, sel_registerName("_tileFrameForFullScreen"));
    originalFrame = (FrameGetter)np_replace(cls, sel_registerName("_frameForFullScreenMode"), (IMP)cameraFrame);
}

static uint64_t gameSpace(NSWindow *window)
{
    const int32_t allSpaces = 7, fullScreen = 4;
    int32_t cid = connectionID();
    NSArray *ids = CFBridgingRelease(windowSpaces(cid, allSpaces, (__bridge CFArrayRef)@[@(window.windowNumber)]));
    if (ids.count != 1 || ![ids.firstObject isKindOfClass:NSNumber.class]) return 0;
    uint64_t value = [ids.firstObject unsignedLongLongValue];
    return value && spaceType(cid, value) == fullScreen ? value : 0;
}

static void *revealContext = &revealContext;

@implementation NPGameMenuBar {
    uint64_t _space;
    __weak NSObject *_companion;
    BOOL _hidden, _trace;
}

// Observe only this window's reveal animation. The system menu remains
// available at the top edge and from the keyboard, without polling.
+ (instancetype)attachToWindow:(NSWindow *)window trace:(BOOL)trace
{
    if (!originalFrame || !gameOwnsScreen(window) || !useCameraArea(window.screen) ||
        !(window.styleMask & NSWindowStyleMaskFullScreen) || !NSEqualRects(window.frame, window.screen.frame))
        return nil;
    uint64_t space = gameSpace(window);
    if (!space) return nil;
    NSObject *content = [window valueForKey:@"_fullScreenContentController"];
    if (!signature(content.class, "menuBarCompanionController", "@16@0:8")) return nil;
    NSObject *companion = [content valueForKey:@"menuBarCompanionController"];
    if (!signature(companion.class, "menuBarReveal", "d16@0:8") ||
        !signature(companion.class, "setMenuBarReveal:", "v24@0:8d16")) return nil;
    NPGameMenuBar *bar = [self new];
    bar->_space = space;
    bar->_trace = trace;
    bar->_companion = companion;
    [companion addObserver:bar forKeyPath:@"menuBarReveal" options:NSKeyValueObservingOptionInitial context:revealContext];
    return bar;
}

- (void)setHidden:(BOOL)hidden
{
    if (!_space || hidden == _hidden) return;
    CFTypeRef tx = beginTransaction(connectionID());
    if (!tx) return;
    setBarAlpha(tx, _space, hidden ? 0.f : 1.f);
    commitTransaction(tx, 1);
    CFRelease(tx);
    if (_trace) fprintf(stderr, "game-space: notch space=%llu hidden=%d\n", _space, hidden);
    _hidden = hidden;
}

- (void)observeValueForKeyPath:(NSString *)key ofObject:(id)obj change:(NSDictionary *)change context:(void *)context
{
    if (context != revealContext) {
        [super observeValueForKeyPath:key ofObject:obj change:change context:context];
        return;
    }
    if (!NSThread.isMainThread) {
        dispatch_async(dispatch_get_main_queue(), ^{ [self updateReveal]; });
    } else [self updateReveal];
}

- (void)updateReveal
{
    NSObject *companion = _companion;
    if (companion) [self setHidden:[[companion valueForKey:@"menuBarReveal"] doubleValue] <= 0.0];
}

- (void)invalidate
{
    if (!_space) return;
    [_companion removeObserver:self forKeyPath:@"menuBarReveal" context:revealContext];
    [self setHidden:NO];
    _space = 0;
}

- (void)dealloc { [self invalidate]; }
@end
