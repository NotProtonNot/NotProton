#ifndef NP_GAME_SESSION_H
#define NP_GAME_SESSION_H

#import <AppKit/AppKit.h>

// Install after loading winemac. Report real top-level windows on the main thread.
BOOL np_session_install(void);
void np_session_present(NSWindow *window, BOOL game);
void np_session_dismiss(NSWindow *window);

#endif
