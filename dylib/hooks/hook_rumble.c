// Implements rumble/haptics support for Steam Input, which Valve did not fully implement on macOS.
#include "hooks.h"
#include "../core/island.h"
#include "../core/macho.h"
#include "../resolver/anchor.h"
#include "../util/log.h"

#include <Block.h>
#include <CoreFoundation/CoreFoundation.h>
#include <dlfcn.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern int DobbyHook(void *address, void *replace_call, void **origin_call);

#define THREAD_TYPE   "N16CSteamController12CHIDIOThreadE"
#define XINPUT_TYPE   "25CSteamControllerXInputOSX"
#define THREAD_NAME   "CSteamController::CHIDIO Thread"
#define SETNAME_SYM   "_ZN16SteamThreadTools7CThread7SetNameEPKc"
#define DTOR_SYM      "_ZN16SteamThreadTools7CThreadD2Ev"
#define RESERVE_STR   "Steam Controller reserving XInput slot %d\n"
#define PADS          16
#define VTABLE_MAX    96
#define BODY_MAX      64

typedef void *np_hid_user_device_t;
typedef int (^np_set_report_block_t)(uint32_t type, uint32_t id, const uint8_t *report, CFIndex len);
typedef void (*np_vibrate_fn)(uintptr_t thread, uint32_t appid, uint64_t pad, uint32_t left, uint32_t right);
typedef uint64_t (*np_set_active_fn)(uintptr_t xinput, uint32_t pad, uint32_t on);

static CFTypeRef (*copy_property)(np_hid_user_device_t, CFStringRef);
static void (*orig_register_set)(np_hid_user_device_t, np_set_report_block_t);
static void (*orig_set_name)(void *thread, const char *name);
static void (*orig_thread_dtor)(void *thread);
static np_set_active_fn orig_set_active;

static uintptr_t g_thread_vptr, g_xinput_vptr;
static np_vibrate_fn g_vibrate;
static struct {
    uint32_t cthread;
    uint32_t stride;    // sizeof one controller's state
    uint32_t active;    // uint8
    uint32_t owner;     // pointer, can be NULL
    uint32_t appid;     // in owner
    uint32_t base;
    uint32_t vpad;      // uint8
    uint32_t slot_map;  // uint32[16] in CSteamControllerXInputOSX
} g_off;

static _Atomic uintptr_t g_thread;
static _Atomic int g_slot_vpad[PADS];  // GamePad slot -> virtual pad, or -1

// A64 fields
static unsigned rd(uint32_t w) { return w & 31; }
static unsigned rn(uint32_t w) { return (w >> 5) & 31; }
static unsigned rm(uint32_t w) { return (w >> 16) & 31; }
static uint32_t imm12(uint32_t w) { return (w >> 10) & 0xfff; }
#define LDR_X(w)    (((w) & 0xFFC00000) == 0xF9400000)
#define LDR_W(w)    (((w) & 0xFFC00000) == 0xB9400000)
#define STR_W(w)    (((w) & 0xFFC00000) == 0xB9000000)
#define LDRB(w)     (((w) & 0xFFC00000) == 0x39400000)
#define ADD_IMM(w)  (((w) & 0xFFC00000) == 0x91000000)
#define ADD_LSL2(w) (((w) & 0xFFE0FC00) == 0x8B000800)
#define MOVZ_W(w)   (((w) & 0xFFE00000) == 0x52800000)
#define UMADDL(w)   (((w) & 0xFFE08000) == 0x9BA00000)
#define BL(w)       (((w) & 0xFC000000) == 0x94000000)
#define RET         0xD65F03C0u

static int body_len(const uint32_t *c) {
    int n = 0;
    while (n < BODY_MAX && c[n] != RET) n++;
    return n;
}

static uintptr_t g_text;
static size_t g_text_sz;

static int in_text(uintptr_t p, size_t len) {
    // p + len overflows on a vtable's offset-to-top (-8).
    return p >= g_text && p - g_text < g_text_sz && len <= g_text_sz - (p - g_text) && !(p & 3);
}

static int vtable_len(uintptr_t vptr) {
    const uintptr_t *v = (const uintptr_t *)vptr;
    int n = 0;
    while (n < VTABLE_MAX && in_text(v[n], BODY_MAX * 4)) n++;
    return n;
}

// TriggerVibrationExtended(appid, pad, left, right, 0, 0)
static int trigger_shape(const uint32_t *c) {
    if (!LDR_X(c[0]) || rn(c[0]) != 0 || imm12(c[0]) != 0) return -1;
    unsigned v = rd(c[0]), t = rd(c[1]);
    if (!LDR_X(c[1]) || rn(c[1]) != v || c[2] != 0x52800005 || c[3] != 0x52800006
        || c[4] != (0xD61F0000u | t << 5))
        return -1;
    return (int)imm12(c[1]);
}

static int decode_extended(const uint32_t *c) {
    int len = body_len(c), have_cthread = 0;
    // CThread::IsAlive()
    for (int i = 0; i + 1 < len && i < 24; i++) {
        if (ADD_IMM(c[i]) && rn(c[i]) == 0 && rd(c[i]) == 0 && BL(c[i + 1])) {
            g_off.cthread = imm12(c[i]);
            have_cthread = 1;
            break;
        }
    }
    if (!have_cthread) return 0;
    for (int i = 0; i + 9 < len && i < 40; i++) {
        const uint32_t *w = c + i;
        // state[pad].active != 1
        if (!MOVZ_W(w[0]) || !UMADDL(w[1]) || rm(w[1]) != rd(w[0])) continue;
        unsigned b = rd(w[1]), f = rd(w[2]), cc = rd(w[5]), o = rd(w[7]);
        if (!LDRB(w[2]) || rn(w[2]) != b
            || (w[3] & 0xFFFFFC1F) != 0x7100041F || rn(w[3]) != f
            || (w[4] & 0xFF00001F) != 0x54000001)
            return 0;
        // owner ? owner->appid : 0
        if (!ADD_IMM(w[5]) || rn(w[5]) != b
            || !LDR_W(w[6]) || rn(w[6]) != cc
            || !LDR_X(w[7]) || rn(w[7]) != cc
            || (w[8] & 0xFF00001F) != (0xB4000000u | o)
            || !LDR_W(w[9]) || rn(w[9]) != o)
            return 0;
        g_off.stride = (w[0] >> 5) & 0xffff;
        g_off.base = imm12(w[5]);
        g_off.active = imm12(w[2]);
        g_off.owner = imm12(w[5]) + imm12(w[7]) * 8;
        g_off.appid = imm12(w[9]) * 4;
        return g_off.stride != 0;
    }
    return 0;
}

static int set_active_shape(const uint32_t *c, uint32_t *map) {
    int len = body_len(c);
    for (int i = 0; i + 1 < len && i < 48; i++) {
        // slot = slot_map[pad]
        if (!ADD_LSL2(c[i]) || !LDR_W(c[i + 1]) || rn(c[i + 1]) != rd(c[i])) continue;
        unsigned self = rn(c[i]), t = rd(c[i + 1]);
        for (int k = i + 2; k + 1 < len; k++) {
            // live[slot] = slot
            if (ADD_LSL2(c[k]) && rn(c[k]) == self && rm(c[k]) == t
                && STR_W(c[k + 1]) && rn(c[k + 1]) == rd(c[k]) && rd(c[k + 1]) == t) {
                *map = imm12(c[i + 1]) * 4;
                return 1;
            }
        }
    }
    return 0;
}

static uint64_t hook_set_active(uintptr_t xinput, uint32_t pad, uint32_t on) {
    uint64_t r = orig_set_active(xinput, pad, on);
    if (pad >= PADS || *(const uintptr_t *)xinput != g_xinput_vptr) return r;
    uint32_t slot = on ? *(const uint32_t *)(xinput + g_off.slot_map + 4 * pad) : PADS;
    for (int s = 0; s < PADS; s++)
        if (g_slot_vpad[s] == (int)pad) g_slot_vpad[s] = -1;
    if (slot < PADS) {
        g_slot_vpad[slot] = (int)pad;
        NP_LOG("[rumble] virtual pad %u is GamePad-%u", pad, slot + 1);
    }
    return r;
}

static void hook_set_name(void *cthread, const char *name) {
    orig_set_name(cthread, name);
    if (!name || strcmp(name, THREAD_NAME) != 0) return;
    uintptr_t obj = (uintptr_t)cthread - g_off.cthread;
    if (*(const uintptr_t *)obj != g_thread_vptr) {
        NP_WARN("[rumble] \"%s\" is not a CHIDIOThread, rumble stays off", name);
        return;
    }
    g_thread = obj;
    NP_LOG("[rumble] Steam's controller thread is %p", (void *)obj);
}

static void hook_thread_dtor(void *cthread) {
    uintptr_t obj = (uintptr_t)cthread - g_off.cthread;
    if (atomic_compare_exchange_strong(&g_thread, &obj, 0)) NP_LOG("[rumble] Steam's controller thread is gone");
    orig_thread_dtor(cthread);
}

static int device_num(np_hid_user_device_t dev, CFStringRef key) {
    CFTypeRef v = copy_property(dev, key);
    int n = -1;
    if (v && CFGetTypeID(v) == CFNumberGetTypeID()) CFNumberGetValue(v, kCFNumberIntType, &n);
    if (v) CFRelease(v);
    return n;
}

// Steam's GamePad-N is an Xbox 360 pad.
static int gamepad_slot(np_hid_user_device_t dev) {
    if (device_num(dev, CFSTR("VendorID")) != 0x045e || device_num(dev, CFSTR("ProductID")) != 0x028e) return -1;
    CFTypeRef product = copy_property(dev, CFSTR("Product"));
    char name[32] = "", *end;
    if (product && CFGetTypeID(product) == CFStringGetTypeID())
        CFStringGetCString(product, name, sizeof name, kCFStringEncodingUTF8);
    if (product) CFRelease(product);
    if (strncmp(name, "GamePad-", 8) != 0) return -1;
    long n = strtol(name + 8, &end, 10);
    return *end || n < 1 || n > PADS ? -1 : (int)n - 1;
}

static void once(_Atomic int *flag, const char *what, int slot) {
    if (!atomic_exchange(flag, 1)) NP_WARN("[rumble] GamePad-%d rumble dropped: %s", slot + 1, what);
}

static void forward(int slot, uint8_t left, uint8_t right) {
    static _Atomic unsigned long sent;
    static _Atomic int no_thread, no_pad, no_ctrl, two_ctrl;
    uintptr_t thread = g_thread;
    if (!thread || *(const uintptr_t *)thread != g_thread_vptr) {
        once(&no_thread, "Steam's controller thread isn't running", slot);
        return;
    }
    int vpad = g_slot_vpad[slot];
    if (vpad < 0) {
        once(&no_pad, "Steam never made it live", slot);
        return;
    }
    int pad = -1;
    uintptr_t state = 0;
    for (int c = 0; c < PADS; c++) {
        uintptr_t s = thread + (uintptr_t)g_off.stride * (uintptr_t)c;
        if (*(const uint8_t *)(s + g_off.active) != 1 || *(const uint8_t *)(s + g_off.vpad) != vpad) continue;
        if (pad >= 0) { once(&two_ctrl, "two connected controllers claim its virtual pad", slot); return; }
        pad = c;
        state = s;
    }
    if (pad < 0) {
        once(&no_ctrl, "no connected controller drives its virtual pad", slot);
        return;
    }
    uintptr_t owner = *(const uintptr_t *)(state + g_off.owner);
    uint32_t appid = owner ? *(const uint32_t *)(owner + g_off.appid) : 0;

    g_vibrate(thread, appid, (uint64_t)pad, left * 257u, right * 257u);
    unsigned long n = ++sent;
    if (n <= 20 || n % 500 == 0)
        NP_LOG("[rumble] GamePad-%d (virtual pad %d) -> controller %d app %u: %u/%u (#%lu)",
               slot + 1, vpad, pad, appid, left, right, n);
}

// Valve's handler is mov w0, #0; ret
static int is_stub(np_set_report_block_t block) {
    const uint32_t *code = *(const uint32_t *const *)((const uint8_t *)(void *)block + 16);
    Dl_info info;
    if (!code || !dladdr(code, &info) || !info.dli_fname) return 0;
    const char *base = strrchr(info.dli_fname, '/');
    if (strcmp(base ? base + 1 : info.dli_fname, "libsteaminput.dylib") != 0) return 0;
    return code[0] == 0x52800000 && code[1] == RET;
}

static void hook_register_set(np_hid_user_device_t dev, np_set_report_block_t block) {
    int slot = block ? gamepad_slot(dev) : -1;
    if (slot < 0) { orig_register_set(dev, block); return; }
    if (!is_stub(block)) {
        NP_LOG("[rumble] GamePad-%d has a set-report handler of Steam's own, leaving it", slot + 1);
        orig_register_set(dev, block);
        return;
    }
    NP_LOG("[rumble] GamePad-%d rumble reports are forwarded", slot + 1);
    np_set_report_block_t wrap = Block_copy(^int(uint32_t type, uint32_t id, const uint8_t *report, CFIndex len) {
        // Xbox 360 rumble report, 08 00 <left> <right>
        if (type == 1 && report && len >= 4 && len <= 8 && report[0] == 0x08 && report[1] == 0x00)
            forward(slot, report[2], report[3]);
        return block(type, id, report, len);
    });
    orig_register_set(dev, wrap);
}

static int redirect(const struct mach_header_64 *mh, intptr_t slide, const char *sym, void *replace,
                    void **orig, int direct_ok) {
    if (np_redirect_import(mh, slide, sym, replace, orig, direct_ok)) return 1;
    NP_WARN("[rumble] %s not redirected, rumble stays off", sym);
    return 0;
}

static int vpad_scan(const uint32_t *c, size_t n, uintptr_t text, uintptr_t reserve) {
    int found = 0;
    uint32_t off = 0;
    for (size_t i = 128; i + 2 < n; i++) {
        // vpad = reserve()
        if (!BL(c[i])) continue;
        int64_t d = (int64_t)((int32_t)(c[i] << 6) >> 6) * 4;
        if ((uintptr_t)((intptr_t)(text + i * 4) + d) != reserve) continue;
        if ((c[i + 1] & 0xFFFFFFE0) != 0xAA0003E0) continue;
        unsigned r = rd(c[i + 1]);
        uint32_t st = c[i + 2];
        if ((st & 0xFFC00000) != 0x39000000 || rd(st) != r) continue;
        unsigned b = rn(st);
        int base = -1;
        // add xb, xs, #base
        for (size_t k = i; k-- > i - 128;) {
            if (c[k] == RET) break;
            if (ADD_IMM(c[k]) && rd(c[k]) == b) { base = (int)imm12(c[k]); break; }
        }
        if (base < 0 || (uint32_t)base != g_off.base) continue;
        uint32_t here = (uint32_t)base + imm12(st);
        if (found && here != off) { NP_WARN("[rumble] the virtual pad byte is stored at two places"); return 0; }
        found = 1;
        off = here;
    }
    if (!found) { NP_WARN("[rumble] where Steam keeps a controller's virtual pad wasn't found"); return 0; }
    if (off >= g_off.stride) return 0;
    g_off.vpad = off;
    return 1;
}

static int decode_vpad(const struct mach_header_64 *mh, intptr_t slide) {
    np_anchor_t a = {.kind = NP_MATCH_STRING};
    strncpy(a.str, RESERVE_STR, sizeof a.str - 1);
    uintptr_t reserve = np_locate_anchor(mh, slide, g_text, g_text_sz, &a);
    if (!reserve) { NP_WARN("[rumble] Steam's XInput slot reservation wasn't found"); return 0; }
    return vpad_scan((const uint32_t *)g_text, g_text_sz / 4, g_text, reserve);
}

static int find_offsets(void) {
    const uintptr_t *tv = (const uintptr_t *)g_thread_vptr;
    int tn = vtable_len(g_thread_vptr), trig = -1, ext = -1;
    for (int i = 0; i < tn; i++) {
        int e = trigger_shape((const uint32_t *)tv[i]);
        if (e < 0) continue;
        if (trig >= 0) { NP_WARN("[rumble] more than one TriggerVibration in CHIDIOThread"); return 0; }
        trig = i;
        ext = e;
    }
    if (trig < 0 || ext >= tn) { NP_WARN("[rumble] no TriggerVibration in CHIDIOThread"); return 0; }
    if (!decode_extended((const uint32_t *)tv[ext])) {
        NP_WARN("[rumble] TriggerVibrationExtended is not the shape this was written for");
        return 0;
    }
    g_vibrate = (np_vibrate_fn)tv[trig];

    const uintptr_t *xv = (const uintptr_t *)g_xinput_vptr;
    int xn = vtable_len(g_xinput_vptr), set_active = -1;
    for (int i = 0; i < xn; i++) {
        uint32_t map;
        if (!set_active_shape((const uint32_t *)xv[i], &map)) continue;
        if (set_active >= 0) { NP_WARN("[rumble] more than one SetActive in CSteamControllerXInputOSX"); return 0; }
        set_active = i;
        g_off.slot_map = map;
    }
    if (set_active < 0) { NP_WARN("[rumble] no SetActive in CSteamControllerXInputOSX"); return 0; }
    orig_set_active = (np_set_active_fn)xv[set_active];

    NP_LOG("[rumble] TriggerVibration slot %d, SetActive slot %d, CThread at %u, controllers %u apart "
           "(active %u, owner %u, app %u), slot map %u",
           trig, set_active, g_off.cthread, g_off.stride, g_off.active, g_off.owner,
           g_off.appid, g_off.slot_map);
    return 1;
}

void np_hooks_rumble_install(const struct mach_header_64 *mh, intptr_t slide) {
    static int done;
    if (done) return;
    done = 1;
    if (np_find_segment(mh, slide, "__TEXT", &g_text, &g_text_sz) != 0) return;
    g_thread_vptr = np_rtti_vptr(mh, slide, g_text, g_text_sz, THREAD_TYPE);
    g_xinput_vptr = np_rtti_vptr(mh, slide, g_text, g_text_sz, XINPUT_TYPE);
    if (!g_thread_vptr || !g_xinput_vptr) {
        NP_WARN("[rumble] no %s vtable, rumble stays off", !g_thread_vptr ? THREAD_TYPE : XINPUT_TYPE);
        return;
    }
    if (!find_offsets() || !decode_vpad(mh, slide)) { NP_WARN("[rumble] rumble stays off"); return; }
    NP_LOG("[rumble] a controller's virtual pad is the byte at %u", g_off.vpad);
    for (int s = 0; s < PADS; s++) g_slot_vpad[s] = -1;

    void *iokit = dlopen("/System/Library/Frameworks/IOKit.framework/IOKit", RTLD_LAZY);
    void *register_set = iokit ? dlsym(iokit, "IOHIDUserDeviceRegisterSetReportBlock") : NULL;
    copy_property = iokit ? (CFTypeRef (*)(np_hid_user_device_t, CFStringRef))dlsym(iokit, "IOHIDUserDeviceCopyProperty") : NULL;
    if (!register_set || !copy_property) {
        NP_WARN("[rumble] IOKit has no virtual device calls, rumble stays off");
        return;
    }
    // Missing even one destructor call leaves g_thread dangling.
    if (!redirect(mh, slide, DTOR_SYM, (void *)hook_thread_dtor, (void **)&orig_thread_dtor, 0)
        || !redirect(mh, slide, SETNAME_SYM, (void *)hook_set_name, (void **)&orig_set_name, 1))
        return;
    if (DobbyHook((void *)orig_set_active, (void *)hook_set_active, (void **)&orig_set_active) != 0) {
        NP_WARN("[rumble] SetActive not hooked, rumble stays off");
        return;
    }
    // Must be last
    if (DobbyHook(register_set, (void *)hook_register_set, (void **)&orig_register_set) != 0) {
        NP_WARN("[rumble] IOHIDUserDeviceRegisterSetReportBlock not hooked, rumble stays off");
        return;
    }
    NP_LOG("[rumble] virtual pad rumble goes to CHIDIOThread::TriggerVibration");
}
