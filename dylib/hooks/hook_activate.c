// Stops Steam from rudely stealing focus, and lets an auto-hidden menu bar show over its window
#include "hooks.h"
#include "menuhover.h"
#include "../util/log.h"

#include <ApplicationServices/ApplicationServices.h>
#include <CoreFoundation/CoreFoundation.h>
#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <string.h>
#include <unistd.h>

typedef void (*fn_did_become_active)(void *self, void *cmd, void *note);

static void *(*np_get_class)(const char *);
static void *(*np_sel)(const char *);
static void *np_msg_send;
static fn_did_become_active orig_did_become_active;
static void *np_watcher;
static int np_menu_bar_lost;
static int np_menu_bar_ours;
static CFRunLoopTimerRef np_hover_timer;
static int np_vgui_seen;

static void *np_msg(void *obj, const char *sel) {
    return ((void *(*)(void *, void *))np_msg_send)(obj, np_sel(sel));
}

static int np_owns_menu_bar(void *workspace) {
    void *owner = np_msg(workspace, "menuBarOwningApplication");
    return owner && ((int (*)(void *, void *))np_msg_send)(owner, np_sel("processIdentifier")) == getpid();
}

// Only runs while the menu bar is Steam's.
static void np_hover_timer_run(int on) {
    if (np_hover_timer)
        CFRunLoopTimerSetNextFireDate(np_hover_timer, CFAbsoluteTimeGetCurrent()
                                                          + (on ? NP_HOVER_TICK_MS / 1000.0 : 1e10));
}

static void np_menu_bar_sync(void *workspace) {
    int ours = np_owns_menu_bar(workspace);
    __atomic_store_n(&np_menu_bar_ours, ours, __ATOMIC_RELEASE);
    __atomic_store_n(&np_menu_bar_lost, !ours, __ATOMIC_RELEASE);
}

static void np_menu_bar_owner_changed(void *self, void *cmd, void *path, void *workspace,
                                      void *change, void *context) {
    (void)self; (void)cmd; (void)path; (void)change; (void)context;
    int ours = np_owns_menu_bar(workspace);
    __atomic_store_n(&np_menu_bar_ours, ours, __ATOMIC_RELEASE);
    if (ours)
        np_hover_timer_run(1);
    else
        __atomic_store_n(&np_menu_bar_lost, 1, __ATOMIC_RELEASE);
}

// Steam's window is Steam Helper's, but the menus are steam_osx's. macOS only shows or hides
// an auto-hidden menu bar while the app that owns it has focus, so steam_osx takes focus while
// the pointer is up there.
#define NP_HELPER_BUNDLE CFSTR("com.valvesoftware.steam.helper")
#define NP_BAR_HEIGHT 44.0

static np_hover_t np_hover;
static int np_hover_on;
static void *np_hover_workspace;
static void *np_hover_delegate;

static int np_flag(void *obj, const char *sel) {
    return obj && ((signed char (*)(void *, void *))np_msg_send)(obj, np_sel(sel)) != 0;
}

static void *np_shared_app(void) {
    void *cls = np_get_class("NSApplication");
    return cls ? np_msg(cls, "sharedApplication") : NULL;
}

// How far the pointer is from the top of its display, or -1.
static double np_pointer_depth(void) {
    CGEventRef event = CGEventCreate(NULL);
    if (!event)
        return -1;
    CGPoint at = CGEventGetLocation(event);
    CFRelease(event);

    CGDirectDisplayID display;
    uint32_t count = 0;
    if (CGGetDisplaysWithPoint(at, 1, &display, &count) != kCGErrorSuccess || !count)
        return -1;
    return at.y - CGDisplayBounds(display).origin.y;
}

static int np_at_edge(double depth) {
    return depth >= 0 && depth <= 1.5;
}

static int np_number(CFDictionaryRef window, CFStringRef key) {
    int value = -1;
    CFNumberRef number = CFDictionaryGetValue(window, key);
    if (number)
        CFNumberGetValue(number, kCFNumberIntType, &value);
    return value;
}

static void np_scan_windows(np_hover_input_t *in) {
    CFArrayRef list = CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly, kCGNullWindowID);
    if (!list)
        return;
    int bar_level = CGWindowLevelForKey(kCGMainMenuWindowLevelKey);
    int menu_level = CGWindowLevelForKey(kCGPopUpMenuWindowLevelKey);
    for (CFIndex i = 0; i < CFArrayGetCount(list); i++) {
        CFDictionaryRef window = CFArrayGetValueAtIndex(list, i);
        int level = np_number(window, kCGWindowLayer);
        if (level == menu_level && np_number(window, kCGWindowOwnerPID) == getpid())
            in->menu_open = 1;
        if (level != bar_level)
            continue;
        CGRect frame;
        char owner[64];
        CFDictionaryRef bounds = CFDictionaryGetValue(window, kCGWindowBounds);
        CFStringRef name = CFDictionaryGetValue(window, kCGWindowOwnerName);
        if (bounds && CGRectMakeWithDictionaryRepresentation(bounds, &frame)
            && name && CFStringGetCString(name, owner, sizeof(owner), kCFStringEncodingUTF8)
            && np_hover_is_bar(owner, frame.size.width, frame.size.height))
            in->bar_visible = 1;
    }
    CFRelease(list);
}

static int np_menu_tracking(void) {
    CFStringRef mode = CFRunLoopCopyCurrentMode(CFRunLoopGetMain());
    int tracking = mode && CFEqual(mode, CFSTR("NSEventTrackingRunLoopMode"));
    if (mode)
        CFRelease(mode);
    return tracking;
}

static int np_autohide_setting(void) {
    return CFPreferencesGetAppBooleanValue(CFSTR("_HIHideMenuBar"), kCFPreferencesAnyApplication, NULL);
}

static int np_menu_bar_off(void) {
    void *app = np_shared_app();
    unsigned long options = app ? ((unsigned long (*)(void *, void *))np_msg_send)(
                                      app, np_sel("currentSystemPresentationOptions")) : 0;
    return (options & (1 << 3)) != 0; // NSApplicationPresentationHideMenuBar
}

static int np_helper_front(void) {
    void *front = np_msg(np_hover_workspace, "frontmostApplication");
    CFStringRef bundle = front ? np_msg(front, "bundleIdentifier") : NULL;
    return bundle && CFEqual(bundle, NP_HELPER_BUNDLE);
}

static void np_hover_take_focus(void) {
    void *app = np_shared_app();
    if (app)
        ((void (*)(void *, void *, signed char))np_msg_send)(
            app, np_sel("activateIgnoringOtherApps:"), 1);
}

// Usually set by the hook below, unless Steam got focus before we were loaded.
static int np_hover_find_delegate(void) {
    if (np_hover_delegate)
        return 1;
    void *app = np_shared_app();
    void *delegate = app ? np_msg(app, "delegate") : NULL;
    if (delegate && ((signed char (*)(void *, void *, void *))np_msg_send)(
                        delegate, np_sel("isKindOfClass:"), np_get_class("VGUIApplicationDelegate")))
        np_hover_delegate = delegate;
    return np_hover_delegate != NULL;
}

static void np_hover_tick(CFRunLoopTimerRef timer, void *info) {
    (void)timer; (void)info;
    if (np_hover.phase == NP_HOVER_IDLE && !__atomic_load_n(&np_menu_bar_ours, __ATOMIC_ACQUIRE)) {
        np_hover_init(&np_hover);
        np_hover_timer_run(0);
        return;
    }

    double depth = np_pointer_depth();
    np_hover_input_t in = {0};
    in.at_edge = np_at_edge(depth);
    in.in_bar = depth >= 0 && depth < NP_BAR_HEIGHT;
    if (np_hover_must_look(&np_hover, in.in_bar) && np_hover_find_delegate()) {
        in.owns_bar = np_owns_menu_bar(np_hover_workspace);
        in.button_down = CGEventSourceButtonState(kCGEventSourceStateCombinedSessionState,
                                                  kCGMouseButtonLeft);
        in.active = np_flag(np_shared_app(), "isActive");
        in.helper_front = !in.active && np_helper_front();
        in.menu_open = np_menu_tracking();
        in.autohide = np_autohide_setting();
        in.bar_off = np_menu_bar_off();
        np_scan_windows(&in);
    }

    np_hover_phase_t before = np_hover.phase;
    np_hover_action_t action = np_hover_step(&np_hover, &in);
    if (action == NP_HOVER_ACTIVATE) {
        NP_LOG("[menuhover] taking focus so the menu bar can %s",
               !in.bar_visible ? "show" : in.in_bar ? "move again" : "hide");
        np_hover_take_focus();
    } else if (action == NP_HOVER_HANDBACK) {
        NP_LOG("[menuhover] giving focus back to Steam's window%s",
               in.bar_visible ? ", the menu bar is still out" : "");
        orig_did_become_active(np_hover_delegate, np_sel("applicationDidBecomeActive:"), NULL);
    } else if (before == NP_HOVER_WAIT && np_hover.phase == NP_HOVER_IDLE) {
        NP_WARN("[menuhover] macOS did not let steam_osx take focus");
    }
}

static void np_hover_install(void *workspace) {
    if (np_hooks_env_lists_label("NOTPROTON_DISABLE", "menuhover")) {
        NP_WARN("[menuhover] DISABLED via NOTPROTON_DISABLE");
        return;
    }
    double every = NP_HOVER_TICK_MS / 1000.0;
    np_hover_timer = CFRunLoopTimerCreate(NULL, CFAbsoluteTimeGetCurrent() + every, every, 0, 0,
                                          np_hover_tick, NULL);
    if (!np_hover_timer) {
        NP_WARN("[menuhover] cannot create the timer, not installed");
        return;
    }
    CFRunLoopTimerSetTolerance(np_hover_timer, every / 5);
    np_hover_init(&np_hover);
    np_hover_workspace = workspace;
    np_hover_on = 1;
    // Common modes, so it also runs while a menu is open.
    CFRunLoopAddTimer(CFRunLoopGetMain(), np_hover_timer, kCFRunLoopCommonModes);
    NP_LOG("[menuhover] installed");
}

static void np_hook_did_become_active(void *self, void *cmd, void *note) {
    np_hover_delegate = self;
    // We asked for this focus, so keep it.
    if (np_hover_on && np_hover.phase == NP_HOVER_WAIT) {
        __atomic_store_n(&np_menu_bar_lost, 0, __ATOMIC_RELEASE);
        return;
    }
    if (!__atomic_exchange_n(&np_menu_bar_lost, 0, __ATOMIC_ACQ_REL)) {
        NP_LOG("[activate] skipped, Steam kept the menu bar so this was a menu bar click");
        return;
    }
    if (np_hover_on && np_at_edge(np_pointer_depth()) && np_autohide_setting()) {
        NP_LOG("[menuhover] pointer is on the menu bar, letting Steam's window up first");
        np_hover_raise(&np_hover);
        np_hover_timer_run(1);
    }
    orig_did_become_active(self, cmd, note);
}

static void np_activate_install_main(void *unused) {
    (void)unused;
    void *(*alloc_pair)(void *, const char *, size_t) = dlsym(RTLD_DEFAULT, "objc_allocateClassPair");
    void (*register_pair)(void *) = dlsym(RTLD_DEFAULT, "objc_registerClassPair");
    int (*add_method)(void *, void *, void *, const char *) = dlsym(RTLD_DEFAULT, "class_addMethod");
    void *(*get_method)(void *, void *) = dlsym(RTLD_DEFAULT, "class_getInstanceMethod");
    void *(*set_imp)(void *, void *) = dlsym(RTLD_DEFAULT, "method_setImplementation");
    if (!alloc_pair || !register_pair || !add_method || !get_method || !set_imp) {
        NP_WARN("[activate] objc class functions unavailable, not hooked");
        return;
    }

    void *delegate = np_get_class("VGUIApplicationDelegate");
    void *method = delegate ? get_method(delegate, np_sel("applicationDidBecomeActive:")) : NULL;
    void *ws_cls = np_get_class("NSWorkspace");
    void *workspace = ws_cls ? np_msg(ws_cls, "sharedWorkspace") : NULL;
    if (!method || !workspace) {
        NP_WARN("[activate] VGUIApplicationDelegate or NSWorkspace not found, not hooked");
        return;
    }

    void *watcher_cls = alloc_pair(np_get_class("NSObject"), "NPActivateWatcher", 0);
    if (!watcher_cls) {
        NP_WARN("[activate] cannot create the menu bar watcher, not hooked");
        return;
    }
    add_method(watcher_cls, np_sel("observeValueForKeyPath:ofObject:change:context:"),
               (void *)np_menu_bar_owner_changed, "v@:@@@^v");
    register_pair(watcher_cls);
    np_watcher = np_msg(np_msg(watcher_cls, "alloc"), "init");
    ((void (*)(void *, void *, void *, CFStringRef, unsigned long, void *))np_msg_send)(
        workspace, np_sel("addObserver:forKeyPath:options:context:"), np_watcher,
        CFSTR("menuBarOwningApplication"), 0, NULL);
    np_menu_bar_sync(workspace);

    orig_did_become_active = (fn_did_become_active)set_imp(method, (void *)np_hook_did_become_active);
    NP_LOG("[activate] hooked");
    np_hover_install(workspace);
}

static void np_activate_image_added(const struct mach_header *mh, intptr_t slide) {
    (void)slide;
    Dl_info di;
    if (!dladdr(mh, &di) || !di.dli_fname)
        return;
    const char *base = strrchr(di.dli_fname, '/');
    if (strcmp(base ? base + 1 : di.dli_fname, "vgui2_s.dylib") != 0)
        return;
    if (__atomic_exchange_n(&np_vgui_seen, 1, __ATOMIC_ACQ_REL))
        return;
    dispatch_async_f(dispatch_get_main_queue(), NULL, np_activate_install_main);
}

void np_hooks_activate_install(void) {
    if (np_hooks_env_lists_label("NOTPROTON_DISABLE", "activate")) {
        NP_WARN("[activate] DISABLED via NOTPROTON_DISABLE");
        return;
    }

    np_get_class = (void *(*)(const char *))dlsym(RTLD_DEFAULT, "objc_getClass");
    np_sel       = (void *(*)(const char *))dlsym(RTLD_DEFAULT, "sel_registerName");
    np_msg_send  = dlsym(RTLD_DEFAULT, "objc_msgSend");
    if (!np_get_class || !np_sel || !np_msg_send) {
        NP_WARN("[activate] objc runtime unavailable, not hooked");
        return;
    }
    _dyld_register_func_for_add_image(np_activate_image_added);
}
