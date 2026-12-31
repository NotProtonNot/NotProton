// Hidden AppKit integration fixture. Build in an LSUIElement bundle.
#import "../session.h"

@interface WineApplication : NSApplication
@end
@implementation WineApplication
@end

@interface WineApplicationController : NSObject <NSApplicationDelegate>
@end
@implementation WineApplicationController
- (void)transformProcessToForeground:(BOOL)activate
{
    [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    if (!getenv("NP_TEST_WINE_MENU")) return;
    NSMenu *main = [NSMenu new];
    for (NSString *title in @[@"Wine", @"Edit", @"Window"]) {
        NSMenuItem *item = [main addItemWithTitle:title action:nil keyEquivalent:@""];
        item.submenu = [[NSMenu alloc] initWithTitle:title];
    }
    NSMenu *app = main.itemArray.firstObject.submenu;
    [app addItemWithTitle:@"Hide Wine" action:@selector(hide:) keyEquivalent:@""];
    [app addItemWithTitle:@"Quit Wine" action:@selector(terminate:) keyEquivalent:@"q"]
        .keyEquivalentModifierMask = NSEventModifierFlagOption | NSEventModifierFlagCommand;
    NSMenu *window = [main itemWithTitle:@"Window"].submenu;
    [window addItemWithTitle:@"Enter Full Screen" action:@selector(toggleFullScreen:) keyEquivalent:@"f"];
    NSApp.mainMenu = main;
    NSApp.windowsMenu = window;
}
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication *)sender
{
    return NSTerminateCancel;
}
@end

static NSWindow *target, *ready_window;
static void toggle(NSWindow *window) { target = window; }
static void ready(NSWindow *window) { ready_window = window; }

static BOOL wait_for_owner(NSWindow *window)
{
    NSDate *limit = [NSDate dateWithTimeIntervalSinceNow:3];
    while (ready_window != window && limit.timeIntervalSinceNow > 0)
        [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.03]];
    return NSApp.activationPolicy == NSApplicationActivationPolicyRegular &&
        ready_window == window && np_session_is_owner(window);
}

int main(void)
{
    @autoreleasepool {
        alarm(12);
        np_session_install(toggle, ready);
        [WineApplication sharedApplication];
        WineApplicationController *controller = [WineApplicationController new];
        NSApp.delegate = controller;
        [NSApp finishLaunching];
        [controller transformProcessToForeground:YES];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        if (getenv("NP_TEST_NO_SESSION"))
            return NSApp.activationPolicy == NSApplicationActivationPolicyRegular ? 0 : 15;
        if (NSApp.activationPolicy == NSApplicationActivationPolicyRegular) return 1;

        NSWindow *window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 900, 600)
                                                     styleMask:NSWindowStyleMaskTitled
                                                       backing:NSBackingStoreBuffered defer:YES];
        np_session_present(window, NO);
        if (!wait_for_owner(window)) return 2;
        NSMenu *view = [NSApp.mainMenu itemWithTitle:@"View"].submenu;
        NSMenuItem *item = [view itemWithTitle:@"Enter Full Screen"];
        // AppKit may present Fn-F while keeping Control-Command-F as a hidden equivalent.
        BOOL shortcut = NO;
        for (NSMenuItem *candidate in view.itemArray)
            if ([candidate.keyEquivalent isEqualToString:@"f"] &&
                candidate.keyEquivalentModifierMask == (NSEventModifierFlagCommand | NSEventModifierFlagControl) &&
                candidate.action == item.action && candidate.target == item.target) shortcut = YES;
        if (!NSApp.windowsMenu || !item || !shortcut) return 3;
        [NSApp sendAction:item.action to:item.target from:item];
        if (target != window) return 4;
        NSMenu *app = NSApp.mainMenu.itemArray.firstObject.submenu;
        if (getenv("NOTPROTON_GAME_SPACE_TRACE"))
            fprintf(stderr, "session fixture: title=%s app=%s localized=%s\n",
                    NSApp.mainMenu.itemArray.firstObject.title.UTF8String, app.title.UTF8String,
                    NSRunningApplication.currentApplication.localizedName.UTF8String);
        if (![app.title isEqualToString:@"NotProton Test"] ||
            ![NSApp.mainMenu.itemArray.firstObject.title isEqualToString:app.title]) return 14;
        NSMenuItem *quit = [app itemWithTitle:@"Quit NotProton Test"];
        if (!quit || quit.target != NSApp || quit.action != @selector(terminate:) ||
            ![quit.keyEquivalent isEqualToString:@"q"] || quit.keyEquivalentModifierMask != NSEventModifierFlagCommand ||
            ![app itemWithTitle:@"Hide NotProton Test"] || ![app itemWithTitle:@"About NotProton Test"]) return 5;
        if (getenv("NP_TEST_WINE_MENU") && ![NSApp.mainMenu itemWithTitle:@"Edit"]) return 8;
        for (NSMenuItem *candidate in NSApp.windowsMenu.itemArray)
            if (candidate.action == @selector(toggleFullScreen:)) return 9;
        if ([controller applicationShouldTerminate:NSApp] != NSTerminateCancel) return 10;
        NSImage *icon = NSApp.applicationIconImage;
        NSApp.applicationIconImage = [NSImage imageNamed:NSImageNameCaution];
        if (!icon || ![icon.TIFFRepresentation isEqualToData:NSApp.applicationIconImage.TIFFRepresentation]) return 6;
        NSWindow *game = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 1600, 900)
                                                   styleMask:NSWindowStyleMaskBorderless
                                                     backing:NSBackingStoreBuffered defer:YES];
        np_session_present(game, YES);
        if (!wait_for_owner(game) || np_session_is_owner(window)) return 11;
        [NSApp sendAction:item.action to:item.target from:item];
        if (target != game) return 12;
        np_session_dismiss(game);
        if (!wait_for_owner(window) || np_session_is_owner(game)) return 13;
        np_session_dismiss(window);
        target = nil;
        [NSApp sendAction:item.action to:item.target from:item];
        if (target) return 7;
        puts("game session: promotion, localized menus, icon, Quit cancellation and window handoff passed");
    }
}
