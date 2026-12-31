#ifndef NP_GAME_SESSION_H
#define NP_GAME_SESSION_H

#import <AppKit/AppKit.h>

// Install after loading winemac. Report real top-level windows on the main thread.
void np_session_install(void (*toggle)(NSWindow *), void (*ready)(NSWindow *));
BOOL np_session_is_owner(NSWindow *window);
void np_session_present(NSWindow *window, BOOL game);
void np_session_dismiss(NSWindow *window);

#endif
