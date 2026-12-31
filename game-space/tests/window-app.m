// Exercise the real swizzles and deferred callbacks without connecting to WindowServer.
// The stand-ins expose only selectors Wine and AppKit exchange during the transition.
#import "../window.m"

#define CHECK(test) do { if (!(test)) { fprintf(stderr, "%s:%d: %s\n", __func__, __LINE__, #test); exit(1); } } while (0)

@interface Screen : NSObject
@property NSRect frame, visibleFrame;
@property NSEdgeInsets safeAreaInsets;
@property CGFloat backingScaleFactor;
@end
@implementation Screen
@end

@interface Surface : NSObject
@property NSRect frame, bounds;
@property(getter=isHidden) BOOL hidden;
@property BOOL hasGLDescendant;
@property NSArray *subviews;
@property CALayer *layer;
@end
@implementation Surface
- (void)setFrameOrigin:(NSPoint)origin { _frame.origin = origin; }
@end

@interface WineMetalView : Surface
@end
@implementation WineMetalView
@end

@interface Panel : NSObject
@property NSRect frame;
@end
@implementation Panel
- (void)setFrame:(NSRect)f display:(BOOL)display { self.frame = f; }
- (void)setFrame:(NSRect)f display:(BOOL)display animate:(BOOL)animate { self.frame = f; }
- (NSRect)constrainFrameRect:(NSRect)f toScreen:(Screen *)screen { return f; }
@end

@interface WineWindow : Panel
@property Screen *screen;
@property Surface *contentView;
@property(copy) NSString *title;
@property NSWindowStyleMask styleMask;
@property NSWindowCollectionBehavior collectionBehavior;
@property NSWindowAnimationBehavior animationBehavior;
@property NSSize contentMinSize, contentMaxSize;
@property NSInteger level;
@property CGFloat alphaValue, orderedAlpha;
@property(weak) id parentWindow, sheetParent, latentParentWindow;
@property(getter=isVisible) BOOL visible;
@property(getter=isKeyWindow) BOOL keyWindow;
@property(getter=isMiniaturized) BOOL miniaturized;
@property BOOL noForeground, preventsAppActivation, disabled, ignoresMouseEvents, closing, isEmptyShaped, isFakingClose;
@property int nativeToggles, wineToggles, posts, updates, presented, dismissed;
@property int frontOrders;
@property BOOL reportedGame, postedFullScreen;
@property NSRect postedFrame;
@end
@implementation WineWindow
- (void *)hwnd { return (void *)(uintptr_t)0x1006c; }
- (instancetype)init
{
    if ((self = [super init])) {
        _screen = [Screen new];
        _screen.frame = NSMakeRect(-1728, 120, 1728, 1117);
        _screen.visibleFrame = NSMakeRect(-1728, 120, 1728, 1080);
        _screen.safeAreaInsets = NSEdgeInsetsMake(37, 0, 0, 0);
        _screen.backingScaleFactor = 2;
        self.frame = _screen.frame;
        _contentView = [Surface new];
        _alphaValue = 1;
        _visible = YES;
        _contentMinSize = NSMakeSize(600, 400);
        _contentMaxSize = NSMakeSize(1800, 1200);
        _animationBehavior = NSWindowAnimationBehaviorDocumentWindow;
        _collectionBehavior = NSWindowCollectionBehaviorManaged | NSWindowCollectionBehaviorParticipatesInCycle;
    }
    return self;
}
- (BOOL)canBecomeKeyWindow { return !self.disabled && !self.noForeground; }
- (void)makeKeyWindow { self.keyWindow = YES; }
- (void)orderFrontRegardless { self.frontOrders++; }
- (void)orderBelow:(id)below orAbove:(id)above activate:(BOOL)activate
{
    self.orderedAlpha = self.alphaValue;
    self.visible = YES;
}
- (void)doOrderOut { self.visible = NO; }
- (void)windowDidBecomeKey:(id)note { self.keyWindow = YES; }
- (void)windowWillClose:(id)note {}
- (void)adjustFullScreenBehavior:(NSWindowCollectionBehavior)b { self.collectionBehavior = b; }
- (void)setFrameFromWine:(NSRect)f { self.frame = f; self.updates++; }
- (void)postWindowFrameChanged:(NSRect)f fullscreen:(BOOL)full resizing:(BOOL)resizing skipSizeMove:(BOOL)skip
{
    self.posts++;
    self.postedFrame = f;
    self.postedFullScreen = full;
}
- (NSInteger)minimumLevelForActive:(BOOL)active { return NSFloatingWindowLevel; }
- (void)toggleFullScreen:(id)sender { self.wineToggles++; }
- (NSSize)window:(id)window willUseFullScreenContentSize:(NSSize)size { return size; }
- (void)windowWillEnterFullScreen:(id)note {}
- (void)windowDidEnterFullScreen:(id)note {}
- (void)windowWillExitFullScreen:(id)note {}
- (void)windowDidExitFullScreen:(id)note {}
- (void)windowDidFailToEnterFullScreen:(id)note {}
- (void)windowDidFailToExitFullScreen:(id)note {}
@end

@interface WineApplicationController : NSObject
@property int displayChanges;
@end
@implementation WineApplicationController
- (void)sendDisplaysChanged:(BOOL)activating { self.displayChanges++; }
@end

static BOOL owner;
static void (*menu_toggle)(NSWindow *), (*promoted)(NSWindow *);
void np_session_install(void (*toggle)(NSWindow *), void (*ready)(NSWindow *))
{
    menu_toggle = toggle;
    promoted = ready;
}
BOOL np_session_is_owner(NSWindow *w) { return owner && w; }
void np_session_present(NSWindow *w, BOOL game)
{
    WineWindow *window = (id)w;
    window.presented++;
    window.reportedGame = game;
}
void np_session_dismiss(NSWindow *w) { ((WineWindow *)(id)w).dismissed++; }

static void native_toggle(NSWindow *w, SEL action, id sender)
{
    CHECK(!sender && sel_isEqual(action, @selector(toggleFullScreen:)));
    ((WineWindow *)(id)w).nativeToggles++;
}

static void drain(WineWindow *w)
{
    NSDate *deadline = [NSDate dateWithTimeIntervalSinceNow:2];
    while (state((id)w).pending && deadline.timeIntervalSinceNow > 0)
        [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.01]];
    CHECK(!state((id)w).pending);
}

static void filtering(void)
{
    WineWindow *w = [WineWindow new], *parent = [WineWindow new];
    CHECK(candidate((id)w));
    for (NSString *key in @[@"miniaturized", @"ignoresMouseEvents", @"closing", @"isEmptyShaped",
                            @"noForeground", @"preventsAppActivation", @"disabled"]) {
        [w setValue:@YES forKey:key];
        if (candidate((id)w)) { fprintf(stderr, "eligible despite %s\n", key.UTF8String); exit(1); }
        [w setValue:@NO forKey:key];
    }
    w.visible = NO;
    CHECK(!candidate((id)w));
    w.visible = YES;
    w.alphaValue = 0;
    CHECK(!candidate((id)w));
    w.alphaValue = 1;
    for (NSString *key in @[@"parentWindow", @"sheetParent", @"latentParentWindow"]) {
        [w setValue:parent forKey:key];
        CHECK(!candidate((id)w));
        [w setValue:nil forKey:key];
    }
    for (NSNumber *mask in @[@(NSWindowStyleMaskNonactivatingPanel), @(NSWindowStyleMaskUtilityWindow),
                              @(NSWindowStyleMaskDocModalWindow), @(NSWindowStyleMaskHUDWindow)]) {
        w.styleMask = mask.unsignedIntegerValue;
        CHECK(!candidate((id)w));
    }
    w.styleMask = NSWindowStyleMaskBorderless;
    w.collectionBehavior = NSWindowCollectionBehaviorTransient;
    CHECK(!candidate((id)w));
    w.collectionBehavior = NSWindowCollectionBehaviorIgnoresCycle;
    CHECK(!candidate((id)w));
    w.collectionBehavior = NSWindowCollectionBehaviorDefault;
    w.frame = NSMakeRect(0, 0, 299, 200);
    CHECK(!candidate((id)w));
    w.frame = NSMakeRect(0, 0, 300, 199);
    CHECK(!candidate((id)w));
    w.frame = NSMakeRect(0, 0, 960, 600);
    CHECK(candidate((id)w) && !fullscreen_game((id)w));
    WineMetalView *metal = [WineMetalView new];
    w.contentView.subviews = @[metal];
    CHECK(fullscreen_game((id)w));
    metal.hidden = YES;
    CHECK(!fullscreen_game((id)w));
    w.contentView.hasGLDescendant = YES;
    CHECK(fullscreen_game((id)w));
    w.styleMask = NSWindowStyleMaskTitled;
    CHECK(!fullscreen_game((id)w));
    CHECK(covers(NSMakeSize(1728, 972), (id)w.screen));
    CHECK(covers(NSMakeSize(1500, 1117), (id)w.screen));
    CHECK(!covers(NSMakeSize(1728, 210), (id)w.screen));
    CHECK(!covers(NSMakeSize(1728, 1117), nil));
}

static void banners(void)
{
    WineWindow *w = [WineWindow new];
    w.frame = NSMakeRect(0, 0, 1728, 210);
    NSWindowCollectionBehavior joins = NSWindowCollectionBehaviorCanJoinAllSpaces |
        NSWindowCollectionBehaviorMoveToActiveSpace | NSWindowCollectionBehaviorCanJoinAllApplications;
    w.collectionBehavior = joins | NSWindowCollectionBehaviorTransient | NSWindowCollectionBehaviorFullScreenAuxiliary;
    [w orderBelow:nil orAbove:nil activate:NO];
    CHECK(!(w.collectionBehavior & (joins | NSWindowCollectionBehaviorFullScreenAuxiliary)));
    CHECK(w.collectionBehavior & NSWindowCollectionBehaviorFullScreenNone);
    [w adjustFullScreenBehavior:NSWindowCollectionBehaviorTransient | NSWindowCollectionBehaviorCanJoinAllSpaces];
    CHECK(!(w.collectionBehavior & joins));
    drain(w);
    CHECK(!w.presented && !w.nativeToggles);
    WineWindow *dialog = [WineWindow new];
    dialog.parentWindow = w;
    [dialog adjustFullScreenBehavior:NSWindowCollectionBehaviorFullScreenAuxiliary];
    CHECK(dialog.collectionBehavior == NSWindowCollectionBehaviorFullScreenAuxiliary);
    drain(dialog);
    CHECK(!dialog.nativeToggles && !dialog.presented);
}

static void unreal_startup(void)
{
    WineWindow *splash = [WineWindow new], *game = [WineWindow new];
    NSRect screen = NSMakeRect(0, 0, 2056, 1329);
    game.screen.frame = splash.screen.frame = game.frame = screen;
    splash.frame = NSMakeRect(668, 480, 720, 370);
    splash.collectionBehavior = NSWindowCollectionBehaviorTransient | NSWindowCollectionBehaviorIgnoresCycle;
    splash.title = @"Tools";
    CHECK(!startup_banner((id)splash));
    splash.title = @"";
    [splash orderBelow:nil orAbove:nil activate:NO];
    CHECK(startupBanner == (id)splash && !candidate((id)splash));
    CHECK(splash.frontOrders == 1 && !splash.keyWindow && splash.level == NSFloatingWindowLevel);
    CHECK([splash minimumLevelForActive:NO] == NSFloatingWindowLevel);
    CHECK(NSEqualRects(splash.frame, NSMakeRect(668, 480, 720, 370)));
    splash.level = NSNormalWindowLevel; // Wine may match the incoming window's level.
    [game orderBelow:nil orAbove:nil activate:YES];
    CHECK(splash.frontOrders == 2 && splash.level > game.level && !splash.keyWindow);
    CHECK(!game.frontOrders && !game.alphaValue && splash.alphaValue == 1);
    drain(splash);
    CHECK(!game.nativeToggles && !splash.nativeToggles && !primary);
    game.contentView.subviews = @[[WineMetalView new]];
    evaluate((id)game, state((id)game));
    CHECK(!game.presented && !game.nativeToggles && state((id)game).pending && !game.alphaValue);
    [splash doOrderOut];
    CHECK(!startupBanner && splash.level == NSNormalWindowLevel);
    drain(game);
    CHECK(game.nativeToggles == 1 && primary == (id)game && !splash.nativeToggles);
    CHECK(game.alphaValue == 1 && NSWidth(game.frame) < NSWidth(screen));
    [game windowDidEnterFullScreen:nil];
    [game windowWillClose:nil];
    CHECK(!primary);
}

static void surface_alignment(void)
{
    WineWindow *w = [WineWindow new];
    w.contentView.bounds = NSMakeRect(0, 0, 2056, 1329);
    w.screen.frame = NSOffsetRect(w.contentView.bounds, -2056, 95);
    Surface *surface = [Surface new];
    surface.layer = [CAMetalLayer layer];
    surface.frame = NSMakeRect(0, 44, 2056, 1285);
    center_surface((id)w, (id)surface);
    CHECK(NSEqualRects(surface.frame, NSMakeRect(0, 22, 2056, 1285)));
    surface.frame = NSMakeRect(0, 0, 1772, 1329);
    center_surface((id)w, (id)surface);
    CHECK(NSEqualRects(surface.frame, NSMakeRect(142, 0, 1772, 1329)));
    NSRect partial = NSMakeRect(120, 45, 600, 400);
    surface.frame = partial;
    center_surface((id)w, (id)surface);
    CHECK(NSEqualRects(surface.frame, partial));
}

static void transition_messages(void)
{
    char dir[] = "/tmp/np-game.XXXXXX";
    CHECK(mkdtemp(dir) && !setenv("NOTPROTON_GAME_SESSION", dir, 1));
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/fullscreen", dir);
    CHECK(!mkfifo(path, 0600));
    WineWindow *w = [WineWindow new];
    NPGameWindow *s = track((id)w);
    CHECK(!transition((id)w, s, NP_ENTER));
    int reader = open(path, O_RDONLY | O_NONBLOCK);
    CHECK(reader >= 0);
    uint32_t actions[] = { NP_ENTER, NP_EXPAND, NP_LEAVE };
    for (unsigned i = 0; i < sizeof actions / sizeof *actions; ++i) {
        CHECK(transition((id)w, s, actions[i]));
        struct np_transition message;
        CHECK(read(reader, &message, sizeof message) == sizeof message);
        CHECK(message.hwnd == 0x1006c && message.action == actions[i]);
    }
    CHECK(!s.hwnd);
    close(reader);
    CHECK(!unlink(path) && !rmdir(dir));
    unsetenv("NOTPROTON_GAME_SESSION");
}

static void launch_visibility(void)
{
    WineWindow *w = [WineWindow new];
    NSRect original = w.frame;
    w.visible = NO;
    w.alphaValue = .8;
    [w orderBelow:nil orAbove:nil activate:YES];
    CHECK(!w.orderedAlpha && !w.alphaValue && candidate((id)w));
    drain(w);
    CHECK(w.nativeToggles == 1 && w.alphaValue == .8 && !w.posts);
    CHECK(NSContainsRect(original, w.frame) && NSWidth(w.frame) < NSWidth(original));
    CHECK(fabs(NSMidX(w.frame) - NSMidX(original)) <= .5 && fabs(NSMidY(w.frame) - NSMidY(original)) <= .5);
    CHECK(!state((id)w).expanding);
    [w windowDidFailToEnterFullScreen:nil];
    CHECK(!primary && NSEqualRects(w.frame, original) && w.alphaValue == .8);
    [w windowWillClose:nil];

    w = [WineWindow new];
    [w orderBelow:nil orAbove:nil activate:YES];
    CHECK(!w.alphaValue);
    [w doOrderOut];
    CHECK(w.alphaValue == 1 && !state((id)w));
    w.styleMask = NSWindowStyleMaskTitled;
    [w orderBelow:nil orAbove:nil activate:YES];
    CHECK(w.orderedAlpha == 1 && w.alphaValue == 1);
    [w windowWillClose:nil];

    owner = NO;
    w = [WineWindow new];
    [w orderBelow:nil orAbove:nil activate:YES];
    drain(w);
    CHECK(w.reportedGame && !w.alphaValue);
    NSDate *deadline = [NSDate dateWithTimeIntervalSinceNow:2];
    while (!w.alphaValue && deadline.timeIntervalSinceNow > 0)
        [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.01]];
    CHECK(w.alphaValue == 1 && !w.nativeToggles && NSEqualRects(w.frame, original));
    [w windowWillClose:nil];
    owner = YES;
}

static void transitions(void)
{
    WineWindow *w = [WineWindow new];
    NSRect screen = w.screen.frame, offset = NSOffsetRect(screen, 0, -37);
    NSSize min = w.contentMinSize, max = w.contentMaxSize;
    NSWindowCollectionBehavior prior = w.collectionBehavior;
    NSWindowAnimationBehavior animation = w.animationBehavior;
    [w setFrame:offset display:NO];
    CHECK(NSEqualRects(w.frame, offset));
    owner = NO;
    [w orderBelow:nil orAbove:nil activate:YES];
    [w windowDidBecomeKey:nil];
    drain(w);
    CHECK(w.presented == 1 && w.reportedGame && !w.nativeToggles);
    owner = YES;
    promoted((id)w);
    CHECK(state((id)w).phase == NPEntering && primary == (id)w);
    CHECK(w.nativeToggles == 1 && w.wineToggles == 0);
    CHECK((w.collectionBehavior & NSWindowCollectionBehaviorFullScreenPrimary) && w.level == NSNormalWindowLevel);
    CHECK(NSEqualSizes(w.contentMinSize, NSZeroSize) && w.contentMaxSize.width > screen.size.width);
    [w windowWillEnterFullScreen:nil];
    CHECK(NSEqualSizes([w window:w willUseFullScreenContentSize:w.screen.visibleFrame.size], screen.size));
    CHECK(NSEqualRects([w constrainFrameRect:offset toScreen:w.screen], screen));
    [w setFrame:offset display:YES animate:YES];
    CHECK(NSEqualRects(w.frame, screen));
    NSRect intermediate = NSMakeRect(-1544, 154, 1450, 960);
    [w setFrame:intermediate display:YES];
    CHECK(NSEqualRects(w.frame, intermediate));
    [w postWindowFrameChanged:intermediate fullscreen:YES resizing:YES skipSizeMove:NO];
    CHECK(!w.posts);
    [w windowDidEnterFullScreen:nil];
    CHECK(state((id)w).phase == NPFullscreen && NSEqualRects(w.frame, screen));
    CHECK(w.posts == 1 && w.postedFullScreen && NSEqualRects(w.postedFrame, screen));
    // DXGI may leave exclusive mode immediately before restoring the game's
    // window. A queued resize to the Mac desktop would undo its new size.
    [w postWindowFrameChanged:screen fullscreen:YES resizing:NO skipSizeMove:YES];
    CHECK(w.posts == 1);
    [w adjustFullScreenBehavior:NSWindowCollectionBehaviorFullScreenAuxiliary];
    CHECK(w.collectionBehavior & NSWindowCollectionBehaviorFullScreenPrimary);
    CHECK(!(w.collectionBehavior & NSWindowCollectionBehaviorFullScreenAuxiliary));
    CHECK([w minimumLevelForActive:YES] == NSNormalWindowLevel);
    WineWindow *other = [WineWindow new];
    [other orderBelow:nil orAbove:nil activate:NO];
    drain(other);
    CHECK(!other.nativeToggles && primary == (id)w);
    [other doOrderOut];
    CHECK(other.dismissed == 1 && !state((id)other));
    NSRect latest = NSMakeRect(-1728, 120, 1728, 972);
    [w setFrameFromWine:offset];
    [w setFrameFromWine:latest];
    CHECK(!w.updates && NSEqualRects(w.frame, screen));
    menu_toggle((id)w);
    CHECK(state((id)w).phase == NPExiting && w.nativeToggles == 2);
    [w windowWillExitFullScreen:nil];
    [w postWindowFrameChanged:intermediate fullscreen:NO resizing:YES skipSizeMove:NO];
    CHECK(w.posts == 1);
    [w windowDidExitFullScreen:nil];
    CHECK(!primary && state((id)w).phase == NPWindowed);
    CHECK(w.collectionBehavior == prior && w.animationBehavior == animation);
    CHECK(NSEqualSizes(w.contentMinSize, min) && NSEqualSizes(w.contentMaxSize, max));
    CHECK(w.updates == 1 && NSEqualRects(w.frame, latest));
    CHECK(w.posts == 2 && !w.postedFullScreen && NSEqualRects(w.postedFrame, latest));
    [w windowDidBecomeKey:nil];
    drain(w);
    CHECK(w.nativeToggles == 2);
    [w windowWillClose:nil];
    CHECK(w.dismissed == 1 && !state((id)w));
}

static void normal_window(void)
{
    WineWindow *w = [WineWindow new];
    w.styleMask = NSWindowStyleMaskTitled | NSWindowStyleMaskResizable;
    w.level = NSFloatingWindowLevel;
    [w orderBelow:nil orAbove:nil activate:YES];
    drain(w);
    CHECK(w.presented == 1 && !w.reportedGame && !w.nativeToggles);
    CHECK([w minimumLevelForActive:YES] == NSFloatingWindowLevel);
    [w toggleFullScreen:nil];
    CHECK(state((id)w).phase == NPEntering);
    [w windowDidFailToEnterFullScreen:nil];
    CHECK(!primary && state((id)w).phase == NPWindowed);
    CHECK(w.level == NSFloatingWindowLevel);
    [w toggleFullScreen:nil];
    [w windowDidEnterFullScreen:nil];
    [w toggleFullScreen:nil];
    [w windowDidFailToExitFullScreen:nil];
    CHECK(state((id)w).phase == NPFullscreen);
    [w windowWillExitFullScreen:nil];
    [w windowDidExitFullScreen:nil];
    CHECK(!primary && state((id)w).phase == NPWindowed);
    CHECK(w.level == NSFloatingWindowLevel);

    // A real close before the deferred callback must invalidate the old identity.
    [w windowDidBecomeKey:nil];
    NPGameWindow *old = state((id)w);
    w.isFakingClose = YES;
    [w windowWillClose:nil];
    CHECK(state((id)w) == old && !w.dismissed);
    w.isFakingClose = NO;
    [w windowWillClose:nil];
    evaluate((id)w, old);
    CHECK(!state((id)w) && w.dismissed == 1);
}

static void mode_change_during_entry(void)
{
    WineWindow *w = [WineWindow new];
    [w orderBelow:nil orAbove:nil activate:YES];
    drain(w);
    CHECK(state((id)w).phase == NPEntering && w.nativeToggles == 1);
    w.styleMask = NSWindowStyleMaskTitled;
    NSRect changed = NSMakeRect(-1500, 250, 960, 600);
    [w setFrameFromWine:changed];
    [w adjustFullScreenBehavior:NSWindowCollectionBehaviorManaged];
    CHECK(w.nativeToggles == 1 && !w.updates);
    [w windowDidEnterFullScreen:nil];
    drain(w);
    CHECK(state((id)w).phase == NPExiting && w.nativeToggles == 2);
    [w windowDidExitFullScreen:nil];
    CHECK(w.updates == 1 && NSEqualRects(w.frame, changed));
    CHECK(!primary && state((id)w).phase == NPWindowed);
    [w windowWillClose:nil];
}

static void late_menu_inset(void)
{
    WineWindow *w = [WineWindow new];
    NSRect screen = NSMakeRect(0, 0, 2056, 1329);
    NSRect inset = NSMakeRect(0, 0, 2056, 1290);
    w.screen.frame = screen;
    w.screen.visibleFrame = inset;
    w.screen.safeAreaInsets = NSEdgeInsetsMake(38, 0, 0, 0);
    [w setFrame:inset display:NO];
    CHECK(NSEqualRects(w.frame, inset));
    w.frame = screen;
    [w orderBelow:nil orAbove:nil activate:YES];
    drain(w);
    CHECK(w.keyWindow && w.nativeToggles == 1);
    promoted((id)w);
    [w windowDidBecomeKey:nil];
    [w windowDidEnterFullScreen:nil];
    CHECK(state((id)w).phase == NPFullscreen && w.nativeToggles == 1);

    // The title bar can arrive after didEnter, including after an app switch.
    // AppKit sometimes includes a one-point divider in the reserved area.
    [w setFrame:w.screen.visibleFrame display:YES];
    CHECK(NSEqualRects(w.frame, screen));
    CHECK(NSEqualRects([w constrainFrameRect:inset toScreen:w.screen], screen));
    w.screen.visibleFrame = screen;
    [w windowDidBecomeKey:nil];
    [w setFrame:inset display:YES animate:NO];
    CHECK(NSEqualRects(w.frame, screen));
    drain(w);
    CHECK(w.nativeToggles == 1 && w.posts == 1);
    menu_toggle((id)w);
    menu_toggle((id)w);
    CHECK(w.nativeToggles == 2 && state((id)w).phase == NPExiting);
    [w setFrame:inset display:YES animate:YES];
    CHECK(NSEqualRects(w.frame, inset));
    [w windowDidExitFullScreen:nil];
    [w windowDidBecomeKey:nil];
    drain(w);
    CHECK(w.nativeToggles == 2 && !primary);
    menu_toggle((id)w);
    CHECK(w.nativeToggles == 3 && state((id)w).phase == NPEntering);
    menu_toggle((id)w);
    CHECK(w.nativeToggles == 3);
    [w windowDidEnterFullScreen:nil];
    drain(w);
    CHECK(w.nativeToggles == 4 && state((id)w).phase == NPExiting);
    [w windowDidExitFullScreen:nil];
    [w windowWillClose:nil];
    CHECK(!primary && w.dismissed == 1);
}

int main(void)
{
    @autoreleasepool {
        alarm(15);
        IMP inherited = class_getMethodImplementation(Panel.class, @selector(setFrame:display:));
        np_game_space_install();
        CHECK(class_getMethodImplementation(Panel.class, @selector(setFrame:display:)) == inherited);
        CHECK(menu_toggle && promoted && !NSApp);
        appKitToggle = native_toggle;
        owner = YES;
        if (!enabled) {
            WineWindow *w = [WineWindow new];
            w.collectionBehavior = NSWindowCollectionBehaviorFullScreenAuxiliary;
            [w orderBelow:nil orAbove:nil activate:YES];
            drain(w);
            CHECK(w.presented == 1 && !w.nativeToggles && w.alphaValue == 1);
            CHECK(w.collectionBehavior == NSWindowCollectionBehaviorFullScreenAuxiliary);
            menu_toggle((id)w);
            CHECK(w.wineToggles == 1);
            puts("game window: disabled mode preserves Wine behavior");
            return 0;
        }
        WineApplicationController *controller = [WineApplicationController new];
        [controller sendDisplaysChanged:YES];
        CHECK(!controller.displayChanges);
        [controller sendDisplaysChanged:NO];
        CHECK(controller.displayChanges == 1);
        filtering();
        banners();
        unreal_startup();
        surface_alignment();
        transition_messages();
        launch_visibility();
        transitions();
        normal_window();
        mode_change_during_entry();
        late_menu_inset();
        CHECK(!NSApp);
        puts("game window: filters, banners, native geometry, transitions and restore passed");
    }
}
