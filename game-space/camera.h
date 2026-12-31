#import <AppKit/AppKit.h>

// Per-window lifetime. Never change presentation options for the desktop.
@interface NPGameMenuBar : NSObject
+ (instancetype)attachToWindow:(NSWindow *)window trace:(BOOL)trace;
- (void)invalidate;
@end

void np_install_camera_frame(Class windowClass, BOOL (*isGame)(NSWindow *));
