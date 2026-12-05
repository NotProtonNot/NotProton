#include "../hooks/hook_access.c"

#include <IOKit/hid/IOHIDKeys.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

int   np_log_level = 0;
FILE *np_log_file  = NULL;

static int failures, ax_asks, post_asks;

static void check(int ok, const char *what) {
    printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) failures++;
}

static int yes(void) { return 1; }
static int no(void) { return 0; }
static void count_ax(void) { ax_asks++; }
static void count_post(void) { post_asks++; }

static void install(int (*ax)(void), int (*post)(void)) {
    g_ax.granted = ax;
    g_post.granted = post;
    atomic_store(&g_installed, 0);
    np_hooks_access_install();
}

static int hooked(int from, int to) {
    for (int h = from; h <= to; h++)
        if (!g_hooks[h].orig) return 0;
    return 1;
}

static int none_hooked(void) {
    for (int h = 0; h < H_COUNT; h++)
        if (g_hooks[h].orig) return 0;
    return 1;
}

static void nothing(void *unused) { (void)unused; }

static void flush_asks(void) {
    if (g_ask_queue) dispatch_sync_f(g_ask_queue, NULL, nothing);
}

typedef void *(*fn_create)(CFAllocatorRef, CFDictionaryRef);
typedef void *(*fn_create_opts)(CFAllocatorRef, CFDictionaryRef, IOOptionBits);

static void create_devices(void) {
    static const uint8_t desc[] = { 0x05, 0x01, 0x09, 0x05, 0xa1, 0x01, 0x05, 0x09, 0x19, 0x01,
                                    0x29, 0x08, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08,
                                    0x81, 0x02, 0xc0 };
    CFDataRef d = CFDataCreate(NULL, desc, sizeof desc);
    const void *k[] = { CFSTR(kIOHIDReportDescriptorKey) }, *v[] = { d };
    CFDictionaryRef props = CFDictionaryCreate(NULL, k, v, 1, &kCFTypeDictionaryKeyCallBacks,
                                               &kCFTypeDictionaryValueCallBacks);
    // These return NULL without the HID entitlement.
    void *a = ((fn_create)dlsym(RTLD_DEFAULT, "IOHIDUserDeviceCreate"))(NULL, props);
    void *b = ((fn_create_opts)dlsym(RTLD_DEFAULT, "IOHIDUserDeviceCreateWithProperties"))(NULL, props, 0);
    void *c = ((fn_create_opts)dlsym(RTLD_DEFAULT, "IOHIDUserDeviceCreateWithOptions"))(NULL, props, 0);
    if (a) CFRelease(a);
    if (b) CFRelease(b);
    if (c) CFRelease(c);
    CFRelease(props);
    CFRelease(d);
}

static void post_events(void) {
    // A null event doesn't reach any other app.
    CGEventRef e = CGEventCreate(NULL);
    CGEventPostToPid(getpid(), e);
    CGEventPost(kCGSessionEventTap, e);
    CFRelease(e);
}

int main(void) {
    g_ax.ask = count_ax;
    g_post.ask = count_post;

    puts("== both granted: nothing is hooked ==");
    install(yes, yes);
    check(none_hooked(), "no hook goes in");

    puts("== Accessibility granted: only the event posts are hooked ==");
    install(yes, no);
    check(hooked(H_POST, H_TAP_POST), "the four event posts");
    check(!g_hooks[H_CREATE].orig && !g_hooks[H_CREATE_PROPS].orig && !g_hooks[H_CREATE_OPTS].orig,
          "not the virtual controller calls");

    puts("== nothing granted: the rest go in, none twice ==");
    void *post_orig = g_hooks[H_POST].orig;
    install(no, no);
    check(hooked(H_CREATE, H_CREATE_OPTS), "the three IOHIDUserDevice creators");
    check(g_hooks[H_POST].orig == post_orig, "CGEventPost keeps its first original");

    puts("== each permission is asked for once, by the call that needs it ==");
    flush_asks();
    check(ax_asks == 0 && post_asks == 0, "nothing is asked at start");
    create_devices();
    flush_asks();
    check(ax_asks == 1 && post_asks == 0, "a virtual controller asks for Accessibility");
    create_devices();
    flush_asks();
    check(ax_asks == 1, "and only the first time");
    post_events();
    post_events();
    flush_asks();
    check(post_asks == 1 && ax_asks == 1, "CGEventPost and CGEventPostToPid ask for PostEvent once");

    if (failures) return 1;
    puts("\n==> access-check: the hooks install only where needed, pass calls through and ask once");
    return 0;
}
