// Rumble tests. --live uses the installed steamclient.dylib
#include "../hooks/hook_rumble.c"

#include <mach-o/dyld.h>
#include <stdio.h>

int DobbyHook(void *address, void *replace_call, void **origin_call) { return -1; }
int np_redirect_import(const struct mach_header_64 *mh, intptr_t slide, const char *symbol,
                       void *target, void **original, int direct_ok) { return 0; }

#define TEXT_MAX 0x8000
#define TVN      20
#define XVN      10
#define NO_VPAD  17

static int failures, cases;
static uint8_t *text;
static uintptr_t pc, tv[VTABLE_MAX], xv[VTABLE_MAX], reserve, filler;
static struct { uintptr_t br, umaddl, cmp, store, strb, caller; } at;

static void ok(const char *label, long got, long want) {
    cases++;
    if (got == want) return;
    failures++;
    printf("FAIL %s: want %ld, got %ld\n", label, want, got);
}

typedef struct {
    uint32_t cthread, stride, active, base, owner, appid, map, vpad;
    unsigned self, idx, k, b, f, c, o;
    int trig, set_active;
} layout_t;

static const layout_t steam = {8, 816, 544, 432, 744, 592, 16, 464, 19, 22, 8, 9, 10, 11, 12, 12, 6};
static const layout_t grown = {16, 832, 552, 440, 760, 600, 20, 480, 20, 23, 10, 13, 14, 15, 16, 14, 7};

static uint32_t add_imm(unsigned d, unsigned n, uint32_t imm) { return 0x91000000 | imm << 10 | n << 5 | d; }
static uint32_t add_lsl2(unsigned d, unsigned n, unsigned m) { return 0x8B000800 | m << 16 | n << 5 | d; }
static uint32_t ldr_x(unsigned t, unsigned n, uint32_t off) { return 0xF9400000 | (off / 8) << 10 | n << 5 | t; }
static uint32_t ldr_w(unsigned t, unsigned n, uint32_t off) { return 0xB9400000 | (off / 4) << 10 | n << 5 | t; }
static uint32_t str_w(unsigned t, unsigned n, uint32_t off) { return 0xB9000000 | (off / 4) << 10 | n << 5 | t; }
static uint32_t ldrb(unsigned t, unsigned n, uint32_t off) { return 0x39400000 | off << 10 | n << 5 | t; }
static uint32_t strb(unsigned t, unsigned n, uint32_t off) { return 0x39000000 | off << 10 | n << 5 | t; }
static uint32_t movz_w(unsigned d, uint32_t imm) { return 0x52800000 | imm << 5 | d; }
static uint32_t umaddl(unsigned d, unsigned n, unsigned m, unsigned a) { return 0x9BA00000 | m << 16 | a << 10 | n << 5 | d; }
static uint32_t cmp_w(unsigned n, uint32_t imm) { return 0x7100001F | imm << 10 | n << 5; }
static uint32_t cbz_x(unsigned t) { return 0xB4000040 | t; }
static uint32_t mov_x(unsigned d, unsigned m) { return 0xAA0003E0 | m << 16 | d; }
#define NOP  0xD503201Fu
#define BNE  0x54000081u

static uint32_t *word(uintptr_t a) { return (uint32_t *)a; }
static uintptr_t emit(uint32_t w) { uintptr_t a = (uintptr_t)text + pc; *word(a) = w; pc += 4; return a; }
static uint32_t bl(uintptr_t to) { return 0x94000000 | (uint32_t)(((intptr_t)to - (intptr_t)((uintptr_t)text + pc)) / 4 & 0x3FFFFFF); }
static uintptr_t here(void) { return (uintptr_t)text + pc; }
static void nops(int n) { while (n--) emit(NOP); }

static void build(const layout_t *L) {
    memset(text, 0, TEXT_MAX);
    pc = 0x100;
    filler = here(); nops(6); emit(RET);
    reserve = here(); emit(NOP); emit(RET);

    for (int i = 0; i < TVN; i++) tv[i] = filler;
    tv[TVN] = 0;
    tv[L->trig] = here();
    emit(ldr_x(8, 0, 0));
    emit(ldr_x(7, 8, (uint32_t)(L->trig + 1) * 8));
    emit(0x52800005);
    emit(0x52800006);
    at.br = emit(0xD61F0000u | 7u << 5);

    tv[L->trig + 1] = here();
    nops(4);
    emit(add_imm(0, 0, L->cthread));
    emit(bl(filler));
    nops(3);
    emit(movz_w(L->k, L->stride));
    at.umaddl = emit(umaddl(L->b, L->idx, L->k, L->self));
    emit(ldrb(L->f, L->b, L->active));
    at.cmp = emit(cmp_w(L->f, 1));
    emit(BNE);
    emit(add_imm(L->c, L->b, L->base));
    emit(ldr_w(17, L->c, 4));
    emit(ldr_x(L->o, L->c, L->owner - L->base));
    emit(cbz_x(L->o));
    emit(ldr_w(17, L->o, L->appid));
    nops(2);
    emit(RET);

    for (int i = 0; i < XVN; i++) xv[i] = filler;
    xv[XVN] = 0;
    xv[L->set_active - 1] = here();
    emit(add_lsl2(8, L->self, 20));
    emit(ldr_w(8, 8, L->map));
    emit(RET);
    xv[L->set_active] = here();
    emit(add_lsl2(9, L->self, 20));
    emit(ldr_w(8, 9, L->map));
    nops(2);
    emit(add_lsl2(11, L->self, 8));
    at.store = emit(str_w(8, 11, 0x50));
    emit(RET);

    pc = 0x1000;
    at.caller = here();
    emit(add_imm(21, L->self, L->base));
    nops(5);
    emit(bl(reserve));
    emit(mov_x(22, 0));
    at.strb = emit(strb(22, 21, L->vpad - L->base));
    emit(RET);
    emit(bl(reserve));
    emit(cmp_w(0, 17));
    emit(RET);

    g_text = (uintptr_t)text;
    g_text_sz = TEXT_MAX;
    g_thread_vptr = (uintptr_t)tv;
    g_xinput_vptr = (uintptr_t)xv;
    memset(&g_off, 0, sizeof g_off);
    g_vibrate = NULL;
    orig_set_active = NULL;
}

static int vpad_found(void) {
    return vpad_scan((const uint32_t *)text, TEXT_MAX / 4, (uintptr_t)text, reserve);
}

static int decodes(void) { return find_offsets() && vpad_found(); }

static int with_word(uintptr_t a, uint32_t w, int (*run)(void)) {
    uint32_t keep = *word(a);
    *word(a) = w;
    int r = run();
    *word(a) = keep;
    return r;
}

static void layout_cases(const char *name, const layout_t *L) {
    char label[128];
#define OK(what, got, want) (snprintf(label, sizeof label, "%s: %s", name, what), ok(label, got, want))
    build(L);
    OK("decodes", decodes(), 1);
    OK("TriggerVibration", (long)(uintptr_t)g_vibrate, (long)tv[L->trig]);
    OK("SetActive, not IsActive before it", (long)(uintptr_t)orig_set_active, (long)xv[L->set_active]);
    OK("the CThread offset", g_off.cthread, L->cthread);
    OK("the controller stride", g_off.stride, L->stride);
    OK("the connected flag", g_off.active, L->active);
    OK("the owner pointer", g_off.owner, L->owner);
    OK("the owner's app ID", g_off.appid, L->appid);
    OK("the controller block", g_off.base, L->base);
    OK("the slot map", g_off.slot_map, L->map);
    OK("the virtual pad byte", g_off.vpad, L->vpad);
#undef OK
}

static void decoder_cases(void) {
    layout_cases("Steam", &steam);
    layout_cases("a client with every field moved", &grown);

    build(&steam);
    tv[18] = tv[steam.trig];
    ok("a second TriggerVibration", find_offsets(), 0);

    build(&steam);
    ok("TriggerVibration jumps elsewhere", with_word(at.br, NOP, find_offsets), 0);
    ok("TriggerVibrationExtended without its multiply", with_word(at.umaddl, NOP, find_offsets), 0);
    ok("a connected flag that isn't compared with 1", with_word(at.cmp, cmp_w(steam.f, 2), find_offsets), 0);

    build(&steam);
    xv[steam.set_active] = filler;
    ok("IsActive alone is not SetActive", find_offsets(), 0);

    build(&steam);
    xv[9] = xv[steam.set_active];
    ok("a second SetActive", find_offsets(), 0);

    build(&steam);
    ok("SetActive that stores nothing", with_word(at.store, NOP, find_offsets), 0);

    build(&steam);
    tv[3] = (uintptr_t)-8;
    ok("a vtable that ends in the next one's offset-to-top", find_offsets(), 0);

    build(&steam);
    find_offsets();
    ok("a store that isn't a byte store", with_word(at.strb, NOP, vpad_found), 0);
    ok("a pad byte past the controller", with_word(at.strb, strb(22, 21, steam.stride), vpad_found), 0);
    g_off.base = 0;
    ok("a block other than TriggerVibrationExtended's", vpad_found(), 0);
    g_off.base = steam.base;
    reserve += 4;
    ok("a reservation nothing calls", vpad_found(), 0);
    reserve -= 4;
    pc = 0x2000;
    emit(add_imm(21, steam.self, steam.base));
    emit(bl(reserve));
    emit(mov_x(22, 0));
    emit(strb(22, 21, 40));
    emit(RET);
    ok("two places that disagree on the pad byte", vpad_found(), 0);
}

static CFTypeRef fake_property(np_hid_user_device_t dev, CFStringRef key) {
    CFTypeRef v = dev ? CFDictionaryGetValue((CFDictionaryRef)dev, key) : NULL;
    return v ? CFRetain(v) : NULL;
}

static CFDictionaryRef pad(const char *product, int vid, int pid) {
    CFMutableDictionaryRef d = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks,
                                                         &kCFTypeDictionaryValueCallBacks);
    CFStringRef name = CFStringCreateWithCString(NULL, product, kCFStringEncodingUTF8);
    CFNumberRef v = CFNumberCreate(NULL, kCFNumberIntType, &vid);
    CFNumberRef p = CFNumberCreate(NULL, kCFNumberIntType, &pid);
    CFDictionarySetValue(d, CFSTR("Product"), name);
    CFDictionarySetValue(d, CFSTR("VendorID"), v);
    CFDictionarySetValue(d, CFSTR("ProductID"), p);
    CFRelease(name);
    CFRelease(v);
    CFRelease(p);
    return d;
}

static int slot_of(const char *product, int vid, int pid) {
    CFDictionaryRef d = pad(product, vid, pid);
    int s = gamepad_slot((void *)d);
    CFRelease(d);
    return s;
}

static np_set_report_block_t registered;
static void fake_register(np_hid_user_device_t dev, np_set_report_block_t block) { registered = block; }

static void device_cases(void) {
    copy_property = fake_property;
    ok("GamePad-1", slot_of("GamePad-1", 0x045e, 0x028e), 0);
    ok("GamePad-16", slot_of("GamePad-16", 0x045e, 0x028e), 15);
    ok("GamePad-17", slot_of("GamePad-17", 0x045e, 0x028e), -1);
    ok("GamePad-0", slot_of("GamePad-0", 0x045e, 0x028e), -1);
    ok("GamePad-1x", slot_of("GamePad-1x", 0x045e, 0x028e), -1);
    ok("a GamePad-1 with other ids", slot_of("GamePad-1", 0x28de, 0x1147), -1);
    ok("Keyboard-1", slot_of("Keyboard-1", 0x045e, 0x028e), -1);

    ok("a device with no properties", gamepad_slot(NULL), -1);

    orig_register_set = fake_register;
    CFDictionaryRef one = pad("GamePad-1", 0x045e, 0x028e), keys = pad("Keyboard-1", 0x28de, 0x1147);
    np_set_report_block_t ours = ^int(uint32_t t, uint32_t i, const uint8_t *r, CFIndex l) { return 5; };
    ok("a handler outside libsteaminput is not the stub", is_stub(ours), 0);
    hook_register_set((void *)one, ours);
    ok("and is registered untouched", registered == ours, 1);
    registered = NULL;
    hook_register_set((void *)keys, ours);
    ok("a keyboard keeps its handler", registered == ours, 1);
    CFRelease(one);
    CFRelease(keys);
}

static struct { int calls; uint32_t appid, left, right; uint64_t pad; } seen;
static void fake_vibrate(uintptr_t thread, uint32_t appid, uint64_t pad, uint32_t left, uint32_t right) {
    seen.calls++;
    seen.appid = appid;
    seen.pad = pad;
    seen.left = left;
    seen.right = right;
}
static uint64_t fake_set_active(uintptr_t xinput, uint32_t pad, uint32_t on) { return 7; }

static int dtors;
static void fake_dtor(void *cthread) { dtors++; }

static uint8_t *state(uint8_t *thread, int c) { return thread + (size_t)g_off.stride * (size_t)c; }

static void mapping_cases(void) {
    build(&steam);
    decodes();
    orig_set_active = fake_set_active;
    for (int s = 0; s < PADS; s++) g_slot_vpad[s] = -1;

    uint8_t *xinput = calloc(1, 256);
    *(uintptr_t *)xinput = g_xinput_vptr;
    uint32_t *map = (uint32_t *)(xinput + g_off.slot_map);
    map[0] = 0;
    map[2] = 1;
    ok("SetActive returns what Steam's does", (long)hook_set_active((uintptr_t)xinput, 0, 1), 7);
    ok("virtual pad 0 is GamePad-1", g_slot_vpad[0], 0);
    hook_set_active((uintptr_t)xinput, 2, 1);
    ok("virtual pad 2 is GamePad-2", g_slot_vpad[1], 2);
    hook_set_active((uintptr_t)xinput, 2, 0);
    ok("switched off, GamePad-2 has no virtual pad", g_slot_vpad[1], -1);
    *(uintptr_t *)xinput = 0;
    hook_set_active((uintptr_t)xinput, 2, 1);
    ok("an object that isn't Steam's XInput pad changes nothing", g_slot_vpad[1], -1);
    free(xinput);

    uint8_t *thread = calloc(1, (size_t)g_off.stride * PADS + 64);
    uint8_t *owner = calloc(1, g_off.appid + 4);
    *(uintptr_t *)thread = g_thread_vptr;
    *(uint32_t *)(owner + g_off.appid) = 2231770;
    for (int c = 0; c < PADS; c++) state(thread, c)[g_off.vpad] = NO_VPAD;
    state(thread, 3)[g_off.active] = 1;
    state(thread, 3)[g_off.vpad] = 0;
    *(uintptr_t *)(state(thread, 3) + g_off.owner) = (uintptr_t)owner;
    state(thread, 1)[g_off.vpad] = 0;
    g_vibrate = fake_vibrate;

    g_thread = 0;
    forward(0, 255, 128);
    ok("no controller thread, no call", seen.calls, 0);

    g_thread = (uintptr_t)thread;
    forward(0, 255, 128);
    ok("GamePad-1 reaches Steam", seen.calls, 1);
    ok("through the connected controller holding virtual pad 0, not controller 0", (long)seen.pad, 3);
    ok("with the owning game's app ID", seen.appid, 2231770);
    ok("a full motor is Steam's full", seen.left, 65535);
    ok("and half is half", seen.right, 128 * 257);

    *(uintptr_t *)(state(thread, 3) + g_off.owner) = 0;
    forward(0, 1, 1);
    ok("no owner is app 0", seen.appid, 0);

    seen.calls = 0;
    forward(5, 255, 255);
    ok("a GamePad Steam never made live", seen.calls, 0);

    state(thread, 1)[g_off.active] = 1;
    forward(0, 255, 255);
    ok("two connected controllers on one virtual pad", seen.calls, 0);
    state(thread, 1)[g_off.active] = 0;

    state(thread, 3)[g_off.active] = 0;
    forward(0, 255, 255);
    ok("a disconnected controller", seen.calls, 0);

    orig_thread_dtor = fake_dtor;
    state(thread, 3)[g_off.active] = 1;
    hook_thread_dtor(thread + g_off.cthread + 64);
    ok("another thread going away leaves it alone", (long)g_thread, (long)thread);
    hook_thread_dtor(thread + g_off.cthread);
    forward(0, 255, 255);
    ok("a controller thread that is gone", seen.calls, 0);
    ok("and both went through Steam's destructor", dtors, 2);

    g_thread = (uintptr_t)thread;
    *(uintptr_t *)thread = 0;
    forward(0, 255, 255);
    ok("a thread that is no longer a CHIDIOThread", seen.calls, 0);
    g_thread = 0;
    free(thread);
    free(owner);
}

static int live(const char *path) {
    if (access(path, R_OK) != 0) { printf("==> rumblecheck --live: no %s, skipped\n", path); return 0; }
    if (!dlopen(path, RTLD_LAZY | RTLD_LOCAL)) { printf("FAIL cannot load %s: %s\n", path, dlerror()); return 1; }
    const struct mach_header_64 *mh = NULL;
    intptr_t slide = 0;
    for (uint32_t i = 0; i < _dyld_image_count(); i++) {
        const char *name = _dyld_get_image_name(i);
        const char *base = name ? strrchr(name, '/') : NULL;
        if (base && !strcmp(base, "/steamclient.dylib")) {
            mh = (const struct mach_header_64 *)_dyld_get_image_header(i);
            slide = _dyld_get_image_vmaddr_slide(i);
        }
    }
    if (!mh || np_find_segment(mh, slide, "__TEXT", &g_text, &g_text_sz) != 0) {
        printf("FAIL %s has no __TEXT\n", path);
        return 1;
    }
    g_thread_vptr = np_rtti_vptr(mh, slide, g_text, g_text_sz, THREAD_TYPE);
    g_xinput_vptr = np_rtti_vptr(mh, slide, g_text, g_text_sz, XINPUT_TYPE);
    if (!g_thread_vptr || !g_xinput_vptr || !find_offsets() || !decode_vpad(mh, slide)) {
        printf("FAIL the installed Steam doesn't decode, so rumble would stay off:\n");
        char log[1200], line[512];
        snprintf(log, sizeof log, "%s/Library/Application Support/notproton/notproton.log", getenv("HOME"));
        FILE *f = fopen(log, "r");
        while (f && fgets(line, sizeof line, f)) if (strstr(line, "rumble") || strstr(line, "rtti")) fputs(line, stdout);
        if (f) fclose(f);
        return 1;
    }
    printf("==> rumblecheck --live: the installed Steam decodes: CThread at %u, controllers %u apart, active %u, owner %u, "
           "app %u, pad byte %u, slot map %u\n", g_off.cthread, g_off.stride, g_off.active,
           g_off.owner, g_off.appid, g_off.vpad, g_off.slot_map);
    return 0;
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    char steam[1024];
    const char *real = getenv("HOME");
    snprintf(steam, sizeof steam, "%s/Library/Application Support/Steam/Steam.AppBundle/Steam/Contents/MacOS/steamclient.dylib", real ? real : "");
    const char *tmp = getenv("TMPDIR");
    char home[1024];
    snprintf(home, sizeof home, "%s/rumblecheck.XXXXXX", tmp && *tmp ? tmp : "/tmp");
    if (!mkdtemp(home)) return 1;
    setenv("HOME", home, 1);
    if (argc >= 2 && !strcmp(argv[1], "--live")) return live(argc >= 3 ? argv[2] : steam);

    text = aligned_alloc(16, TEXT_MAX);
    if (!text) return 1;
    decoder_cases();
    device_cases();
    mapping_cases();

    if (failures) {
        printf("%d of %d rumble cases failed\n", failures, cases);
        return 1;
    }
    printf("==> rumblecheck: %d cases, the decoders follow Steam's controller code wherever it moves and rumble reaches the right controller\n", cases);
    return 0;
}
