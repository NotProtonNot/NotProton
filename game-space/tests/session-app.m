// Run the Wine callbacks on real AppKit objects without opening any windows.
#import <AppKit/AppKit.h>

extern void np_game_space_install(void);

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
}
@end

@interface WineWindow : NSWindow
@property BOOL ordered, noForeground;
@property NSInteger snapshots;
@end
@implementation WineWindow
- (BOOL)isVisible { return self.ordered; }
- (BOOL)canBecomeKeyWindow { return NO; }
- (void)orderBelow:(id)below orAbove:(id)above activate:(BOOL)activate { self.ordered = YES; }
- (void)doOrderOut { self.ordered = NO; }
- (void)windowWillClose:(NSNotification *)note { self.ordered = NO; }
- (void)windowDidBecomeKey:(NSNotification *)note {}
- (void)grabDockIconSnapshotFromWindow:(NSWindow *)window force:(BOOL)force { self.snapshots++; }
@end

static BOOL wait_for_policy(NSApplicationActivationPolicy policy)
{
    NSDate *limit = [NSDate dateWithTimeIntervalSinceNow:3];
    do {
        [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.03]];
        if (NSApp.activationPolicy == policy) return YES;
    } while (limit.timeIntervalSinceNow > 0);
    return NO;
}

int main(void)
{
    @autoreleasepool {
        alarm(12);
        np_game_space_install();
        [WineApplication sharedApplication];
        WineApplicationController *controller = [WineApplicationController new];
        NSApp.delegate = controller;
        [NSApp finishLaunching];
        [controller transformProcessToForeground:YES];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        if (getenv("NP_TEST_NO_SESSION"))
            return NSApp.activationPolicy == NSApplicationActivationPolicyRegular ? 0 : 1;
        if (NSApp.activationPolicy == NSApplicationActivationPolicyRegular) return 2;

        WineWindow *window = [[WineWindow alloc] initWithContentRect:NSMakeRect(0, 0, 900, 600)
                                                          styleMask:NSWindowStyleMaskTitled
                                                            backing:NSBackingStoreBuffered defer:YES];
        window.noForeground = YES;
        [window orderBelow:nil orAbove:nil activate:YES];
        [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.5]];
        if (NSApp.activationPolicy == NSApplicationActivationPolicyRegular) return 3;

        window.noForeground = NO;
        [window windowDidBecomeKey:nil];
        if (!wait_for_policy(NSApplicationActivationPolicyRegular)) return 4;
        NSImage *icon = NSApp.applicationIconImage;
        NSApp.applicationIconImage = [NSImage imageNamed:NSImageNameCaution];
        [window grabDockIconSnapshotFromWindow:window force:YES];
        if (!icon || ![icon.TIFFRepresentation isEqualToData:NSApp.applicationIconImage.TIFFRepresentation]
            || window.snapshots) return 5;
        [window doOrderOut];
        if (!wait_for_policy(NSApplicationActivationPolicyAccessory)) return 6;
        [window orderBelow:nil orAbove:nil activate:YES];
        if (!wait_for_policy(NSApplicationActivationPolicyRegular)) return 7;
        [window windowWillClose:nil];
        if (!wait_for_policy(NSApplicationActivationPolicyAccessory)) return 8;
        puts("Dock: helper suppression, game artwork, hide, reopen and close passed");
    }
}
