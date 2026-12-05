// Asks for the permissions Steam needs on the first call that needs them
#include "hooks.h"
#include "../util/log.h"

#include <ApplicationServices/ApplicationServices.h>
#include <CoreGraphics/CoreGraphics.h>
#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <stdatomic.h>

extern int DobbyHook(void *address, void *replace_call, void **origin_call);

#define IOKIT_PATH "/System/Library/Frameworks/IOKit.framework/IOKit"
#define CG_PATH    "/System/Library/Frameworks/CoreGraphics.framework/CoreGraphics"

typedef struct {
    const char *name;
    int (*granted)(void);
    void (*ask)(void);
    atomic_int settled;
} permission_t;

static int ax_granted(void) { return AXIsProcessTrusted(); }

static void ax_ask(void) {
    const void *k[] = { kAXTrustedCheckOptionPrompt }, *v[] = { kCFBooleanTrue };
    CFDictionaryRef opts = CFDictionaryCreate(NULL, k, v, 1, &kCFTypeDictionaryKeyCallBacks,
                                              &kCFTypeDictionaryValueCallBacks);
    if (!opts) return;
    AXIsProcessTrustedWithOptions(opts);
    CFRelease(opts);
}

static int post_granted(void) { return CGPreflightPostEventAccess(); }
static void post_ask(void) { CGRequestPostEventAccess(); }

// The Remote Play controller needs Accessibility, Steam Input's key and mouse events need PostEvent.
static permission_t g_ax   = { "Accessibility", ax_granted, ax_ask, 0 };
static permission_t g_post = { "PostEvent", post_granted, post_ask, 0 };

enum { H_CREATE, H_CREATE_PROPS, H_CREATE_OPTS, H_POST, H_POST_PID, H_POST_PSN, H_TAP_POST, H_COUNT };

typedef void *(*fn_device_create)(CFAllocatorRef, CFDictionaryRef);
typedef void *(*fn_device_create_opts)(CFAllocatorRef, CFDictionaryRef, IOOptionBits);
typedef void (*fn_event_post)(CGEventTapLocation, CGEventRef);
typedef void (*fn_event_post_pid)(pid_t, CGEventRef);
typedef void (*fn_event_post_ptr)(void *, CGEventRef);

static void *hook_device_create(CFAllocatorRef a, CFDictionaryRef props);
static void *hook_device_create_props(CFAllocatorRef a, CFDictionaryRef props, IOOptionBits opts);
static void *hook_device_create_opts(CFAllocatorRef a, CFDictionaryRef props, IOOptionBits opts);
static void hook_event_post(CGEventTapLocation tap, CGEventRef event);
static void hook_event_post_pid(pid_t pid, CGEventRef event);
static void hook_event_post_psn(void *psn, CGEventRef event);
static void hook_tap_post(void *proxy, CGEventRef event);

static struct {
    const char *image, *sym;
    permission_t *perm;
    void *repl, *orig;
} g_hooks[H_COUNT] = {
    [H_CREATE]       = { IOKIT_PATH, "IOHIDUserDeviceCreate",               &g_ax,   (void *)hook_device_create,       NULL },
    [H_CREATE_PROPS] = { IOKIT_PATH, "IOHIDUserDeviceCreateWithProperties", &g_ax,   (void *)hook_device_create_props, NULL },
    [H_CREATE_OPTS]  = { IOKIT_PATH, "IOHIDUserDeviceCreateWithOptions",    &g_ax,   (void *)hook_device_create_opts,  NULL },
    [H_POST]         = { CG_PATH,    "CGEventPost",                         &g_post, (void *)hook_event_post,          NULL },
    [H_POST_PID]     = { CG_PATH,    "CGEventPostToPid",                    &g_post, (void *)hook_event_post_pid,      NULL },
    [H_POST_PSN]     = { CG_PATH,    "CGEventPostToPSN",                    &g_post, (void *)hook_event_post_psn,      NULL },
    [H_TAP_POST]     = { CG_PATH,    "CGEventTapPostEvent",                 &g_post, (void *)hook_tap_post,            NULL },
};

static dispatch_queue_t g_ask_queue;

static void ask_now(void *perm) { ((permission_t *)perm)->ask(); }

static void *ask_once(int h) {
    permission_t *p = g_hooks[h].perm;
    if (!atomic_load_explicit(&p->settled, memory_order_relaxed) && !atomic_exchange(&p->settled, 1)
        && !p->granted()) {
        NP_LOG("[access] %s missing, asking macOS on Steam's first %s", p->name, g_hooks[h].sym);
        dispatch_async_f(g_ask_queue, p, ask_now);
    }
    return g_hooks[h].orig;
}

static void *hook_device_create(CFAllocatorRef a, CFDictionaryRef props) {
    fn_device_create orig = (fn_device_create)ask_once(H_CREATE);
    return orig ? orig(a, props) : NULL;
}

static void *hook_device_create_props(CFAllocatorRef a, CFDictionaryRef props, IOOptionBits opts) {
    fn_device_create_opts orig = (fn_device_create_opts)ask_once(H_CREATE_PROPS);
    return orig ? orig(a, props, opts) : NULL;
}

static void *hook_device_create_opts(CFAllocatorRef a, CFDictionaryRef props, IOOptionBits opts) {
    fn_device_create_opts orig = (fn_device_create_opts)ask_once(H_CREATE_OPTS);
    return orig ? orig(a, props, opts) : NULL;
}

static void hook_event_post(CGEventTapLocation tap, CGEventRef event) {
    fn_event_post orig = (fn_event_post)ask_once(H_POST);
    if (orig) orig(tap, event);
}

static void hook_event_post_pid(pid_t pid, CGEventRef event) {
    fn_event_post_pid orig = (fn_event_post_pid)ask_once(H_POST_PID);
    if (orig) orig(pid, event);
}

static void hook_event_post_psn(void *psn, CGEventRef event) {
    fn_event_post_ptr orig = (fn_event_post_ptr)ask_once(H_POST_PSN);
    if (orig) orig(psn, event);
}

static void hook_tap_post(void *proxy, CGEventRef event) {
    fn_event_post_ptr orig = (fn_event_post_ptr)ask_once(H_TAP_POST);
    if (orig) orig(proxy, event);
}

static atomic_int g_installed;

void np_hooks_access_install(void) {
    if (atomic_exchange(&g_installed, 1)) return;

    int ax = g_ax.granted(), post = g_post.granted();
    NP_LOG("[access] Accessibility %s, PostEvent %s", ax ? "granted" : "missing",
           post ? "granted" : "missing");
    atomic_store(&g_ax.settled, ax);
    atomic_store(&g_post.settled, post);
    if (ax && post) return;

    if (!g_ask_queue) g_ask_queue = dispatch_queue_create("notproton.access", DISPATCH_QUEUE_SERIAL);
    for (int h = 0; h < H_COUNT; h++) {
        if (atomic_load(&g_hooks[h].perm->settled) || g_hooks[h].orig) continue;
        void *image = dlopen(g_hooks[h].image, RTLD_LAZY);
        // DobbySymbolResolver gives an unslid address for CGEventPost and patching it kills Steam.
        void *addr = image ? dlsym(image, g_hooks[h].sym) : NULL;
        if (!addr) {
            NP_LOG("[access] %s: not on this macOS, left alone", g_hooks[h].sym);
            continue;
        }
        if (DobbyHook(addr, g_hooks[h].repl, &g_hooks[h].orig) != 0) {
            NP_WARN("[access] %s: not hooked @ %p", g_hooks[h].sym, addr);
            continue;
        }
        NP_LOG("[access] %s: hooked @ %p", g_hooks[h].sym, addr);
    }
}
