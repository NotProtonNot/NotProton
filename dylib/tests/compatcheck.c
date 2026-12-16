// The layout probes read instruction words straight out of the client, and everything else
// reaches it through a function pointer an installer sets. Including the unit rather than
// linking points the probes at synthesised instructions and the pointers at stubs. No Steam.
#include <dlfcn.h>
#include <stdlib.h>

static void *checked_calloc(size_t count, size_t size);
static void checked_free(void *ptr);
static void *checked_dlsym(void *handle, const char *name);

#define np_home_dir test_home_dir
#define calloc checked_calloc
#define free checked_free
#define dlsym checked_dlsym
#include "../feats/compat.c"
#undef calloc
#undef free
#undef dlsym
#include "../feats/usershortcuts.c"

#include <stdio.h>
#include <pthread.h>
#include <stdatomic.h>
#include <sys/wait.h>

static atomic_int home_calls;
static atomic_int home_ready;

// Silent, because half of these checks drive paths whose whole job is to refuse and log.
int   np_log_level = -1;
FILE *np_log_file  = NULL;

int np_log_first_hit(const void *anchor, unsigned long tag) {
    (void)anchor; (void)tag;
    return 1;
}

static const char *home_override;

const char *np_home_dir(void) {
    if (atomic_fetch_add(&home_calls, 1) == 0) {
        usleep(50000);
        atomic_store(&home_ready, 1);
    }
    return home_override ? home_override : "/nonexistent";
}

static uintptr_t stub_text, stub_vptr;
static size_t    stub_text_size;

int np_get_section_containing(const struct mach_header_64 *mh, intptr_t slide,
                              uintptr_t addr, uintptr_t *out_base, size_t *out_size) {
    (void)mh; (void)slide; (void)addr;
    if (!stub_text) return -1;
    *out_base = stub_text;
    *out_size = stub_text_size;
    return 0;
}

uintptr_t np_rtti_vptr(const struct mach_header_64 *mh, intptr_t slide,
                       uintptr_t text_base, size_t text_size, const char *type_name) {
    (void)mh; (void)slide; (void)text_base; (void)text_size; (void)type_name;
    return stub_vptr;
}

static int failures;

static void check(int ok, const char *what) {
    if (!ok) {
        printf("FAIL %s\n", what);
        failures++;
    }
}

static int track_registration, fail_calloc, missing_allocator;
static int buffer_allocations, buffer_successes, buffer_frees, registration_calls, path_frees;
static void *registration_buffer;
static void *path_allocations[16];
static int path_count;

static void *checked_calloc(size_t count, size_t size) {
    if (!track_registration) return calloc(count, size);
    buffer_allocations++;
    if (fail_calloc) return NULL;
    registration_buffer = calloc(count, size);
    buffer_successes += registration_buffer != NULL;
    return registration_buffer;
}

static void checked_free(void *ptr) {
    if (track_registration && ptr && ptr == registration_buffer) {
        buffer_frees++;
        registration_buffer = NULL;
    }
    for (int i = 0; i < path_count; i++)
        check(!ptr || ptr != path_allocations[i], "Steam strings never reach libc free");
    free(ptr);
}

static void stub_plat_free(void *ptr) {
    for (int i = 0; i < path_count; i++) {
        if (ptr && path_allocations[i] == ptr) {
            path_allocations[i] = NULL;
            path_frees++;
            free(ptr);
            return;
        }
    }
    check(0, "Plat_Free receives only an owned path string, once");
}

static void *checked_dlsym(void *handle, const char *name) {
    check(handle == RTLD_DEFAULT && !strcmp(name, "Plat_Free"),
          "registration resolves Steam's exported deallocator");
    return missing_allocator ? NULL : (void *)stub_plat_free;
}

static void *first_fallback(void *arg) {
    int *ok = arg;
    const char *name = np_compat_fallback_tool_name();
    *ok = atomic_load(&home_ready) && strcmp(name, "notproton") == 0;
    return NULL;
}

static void concurrent_fallback_cases(void) {
    pthread_t threads[16];
    int results[16] = {0};
    size_t started = 0;
    for (; started < 16; started++) {
        if (pthread_create(&threads[started], NULL, first_fallback, &results[started]) != 0) {
            check(0, "the fallback reader thread starts");
            break;
        }
    }
    for (size_t i = 0; i < started; i++) {
        pthread_join(threads[i], NULL);
        check(results[i], "every first fallback read waits for initialization");
    }
    check(atomic_load(&home_calls) == 2, "the tool list is initialized once");
}

// A64 encodings the probes look for.
#define NOP 0xD503201Fu
static uint32_t ldr32_x0(uint32_t off, uint32_t rt) { return 0xB9400000u | ((off / 4u) << 10) | rt; }
static uint32_t ldr64(uint32_t base, uint32_t off, uint32_t rt) {
    return 0xF9400000u | ((off / 8u) << 10) | (base << 5) | rt;
}
static uint32_t ldrb(uint32_t base, uint32_t off, uint32_t rt) {
    return 0x39400000u | (off << 10) | (base << 5) | rt;
}
static uint32_t mov_x0(uint32_t rd) { return 0xAA0003E0u | rd; }
static uint32_t cbz(int32_t words, uint32_t rt) {
    return 0x34000000u | (((uint32_t)words & 0x7FFFFu) << 5) | rt;
}

// The gate the probe is handed: the appid load, a branch past it, and the install load
// the branch lands near. Laid out in a fresh buffer so one case cannot feed the next.
#define CODE_WORDS 64
#define GATE_IDX   32
static uint32_t code[CODE_WORDS];

static uintptr_t build_gate(uint32_t appid_off, uint32_t install_off) {
    for (int i = 0; i < CODE_WORDS; i++) code[i] = NOP;
    code[GATE_IDX]     = ldr32_x0(appid_off, 3);
    code[GATE_IDX + 1] = cbz(4, 3);                       // lands on GATE_IDX + 5
    code[GATE_IDX + 5] = ldr64(0, install_off, 4);
    return (uintptr_t)&code[GATE_IDX];
}

// The far-end corroboration: two loads through x21 inside the window the probe scans.
static uint32_t oslist_code[CODE_WORDS];

static uintptr_t build_oslist(uint32_t from_off, uint32_t to_off) {
    for (int i = 0; i < CODE_WORDS; i++) oslist_code[i] = NOP;
    oslist_code[GATE_IDX]     = ldr64(21, from_off, 1);
    oslist_code[GATE_IDX + 1] = ldr64(21, to_off, 2);
    return (uintptr_t)&oslist_code[GATE_IDX];
}

static void probe_cases(void) {
    g_tool_shift = 0;
    check(np_compat_probe_tool_layout(build_gate(0x60, 0x58), 0) == 1,
          "the reference layout probes clean");
    check(g_tool_shift == 0, "the reference layout reports no shift");
    check(np_compat_tool_stride() == COMPAT_TOOL_STRIDE, "an unshifted entry keeps its stride");

    g_tool_shift = 0;
    check(np_compat_probe_tool_layout(build_gate(0x58, 0x50), 0) == 0 && g_tool_shift == 0,
          "fields that moved down are refused");

    g_tool_shift = 0;
    check(np_compat_probe_tool_layout(build_gate(0x68, 0x60), 0) == 1,
          "a client that grew the entry by 8 probes clean");
    check(np_compat_tool_off(COMPAT_TOOL_APPID_OFF) == 0x68, "appid follows the shift");
    check(np_compat_tool_off(COMPAT_TOOL_INSTALL_OFF) == 0x60, "install follows the shift");
    check(np_compat_tool_off(COMPAT_TOOL_GATE_FLAGS_OFF) == COMPAT_TOOL_GATE_FLAGS_OFF,
          "a field ahead of the insertion point does not follow the shift");
    check(np_compat_tool_stride() == COMPAT_TOOL_STRIDE + 8, "the entry widens by what it moved");

    // A shift already established has to survive a probe that cannot agree with itself,
    // because a half-written layout is worse than the one being replaced.
    g_tool_shift = 8;
    check(np_compat_probe_tool_layout(build_gate(0x68, 0x58), 0) == 0,
          "appid and install disagreeing about the shift is refused");
    check(g_tool_shift == 8, "a refused probe leaves the shift alone");

    g_tool_shift = 0;
    check(np_compat_probe_tool_layout(0, 0) == 0, "no gate is refused");

    for (int i = 0; i < CODE_WORDS; i++) code[i] = NOP;
    check(np_compat_probe_tool_layout((uintptr_t)&code[GATE_IDX], 0) == 0,
          "a gate that is not the appid load is refused");

    uintptr_t gate = build_gate(0x60, 0x58);
    code[GATE_IDX + 1] = NOP;
    check(np_compat_probe_tool_layout(gate, 0) == 0, "an appid load with no branch after it is refused");

    gate = build_gate(0x60, 0x58);
    code[GATE_IDX + 5] = NOP;
    check(np_compat_probe_tool_layout(gate, 0) == 0, "a branch landing on no install load is refused");
}

static void oslist_cases(void) {
    g_tool_shift = 0;
    check(np_compat_probe_tool_layout(build_gate(0x68, 0x60), build_oslist(0x78, 0x80)) == 1,
          "the far end agreeing on the shift probes clean");
    check(g_tool_shift == 8, "agreement at both ends keeps the shift");

    g_tool_shift = 0;
    check(np_compat_probe_tool_layout(build_gate(0x68, 0x60), build_oslist(0x70, 0x78)) == 0,
          "the near fields moving and the oslist not is refused");
    check(g_tool_shift == 0, "a far-end disagreement writes no shift");

    // Whichever order the comparison loads them in, the higher offset is to_oslist.
    g_tool_shift = 0;
    check(np_compat_probe_tool_layout(build_gate(0x68, 0x60), build_oslist(0x80, 0x78)) == 1,
          "the oslist pair is read by offset rather than by load order");
}

static uint32_t valid_platforms[] = {
    0xd10103ff, 0xa90157f6, 0xa9024ff4, 0xa9037bfd, 0x9100c3fd, 0xaa0103f4, 0xaa0003f6, 0xf0008fa8,
    0x9132a108, 0xf9400113, 0x5282b915, 0x8b150260, 0x97fbe86a, 0x8b150260, 0xaa1403e1, 0x52800022,
    0x97fbda6b, 0xb4000640, 0xaa0003f5, 0x97fbe2d6, 0x340005e0, 0xaa0003f3, 0x371802a0, 0xf94182c8,
    0x52872d09, 0xf0007822, 0x9107d042, 0x8b090100, 0xaa1503e1, 0x97fc4a20, 0x340001a0, 0xf90003f4,
    0xb0007900, 0x91006400, 0x94316751, 0xb0007900, 0x9101f000, 0x9431674e, 0xf0007821, 0x9107d021,
    0xaa1503e0, 0x97fbe37e, 0x321d0273, 0x94316778, 0x34000300, 0x372802f3, 0xf94182c8, 0x52872d09,
    0xf0007822, 0x9107e842, 0x8b090100, 0xaa1503e1, 0x97fc4a09, 0x340001e0, 0xf90003f4, 0xb0007900,
    0x91035800, 0x9431673a, 0xb0007900, 0x9104f400, 0x94316737, 0xf0007821, 0x9107e821, 0xaa1503e0,
    0x97fbe367, 0x321b0273, 0x14000002, 0x12800013, 0xaa1303e0, 0xa9437bfd, 0xa9424ff4, 0xa94157f6,
    0x910103ff, 0xd65f03c0,
};
static const uint32_t valid_platforms_october[] = {
    0xd10103ff, 0xa90157f6, 0xa9024ff4, 0xa9037bfd, 0x9100c3fd, 0xaa0103f4, 0xaa0003f6, 0xf0008e88,
    0x9110e108, 0xf9400113, 0x5282a315, 0x8b150260, 0x97fbed46, 0x8b150260, 0xaa1403e1, 0x52800022,
    0x97fbdf5e, 0xb4000640, 0xaa0003f5, 0x97fbe7ac, 0x340005e0, 0xaa0003f3, 0x371802a0, 0xf94182c8,
    0x52871e09, 0xf0007702, 0x91268c42, 0x8b090100, 0xaa1503e1, 0x97fc4ed7, 0x340001a0, 0xf90003f4,
    0xb00077e0, 0x9118fc00, 0x9430edd0, 0xb00077e0, 0x911a8800, 0x9430edcd, 0xf0007701, 0x91268c21,
    0xaa1503e0, 0x97fbe854, 0x321d0273, 0x9430edf7, 0x34000300, 0x372802f3, 0xf94182c8, 0x52871e09,
    0xf0007702, 0x9126a442, 0x8b090100, 0xaa1503e1, 0x97fc4ec0, 0x340001e0, 0xf90003f4, 0xb00077e0,
    0x911bf000, 0x9430edb9, 0xb00077e0, 0x911d8c00, 0x9430edb6, 0xf0007701, 0x9126a421, 0xaa1503e0,
    0x97fbe83d, 0x321b0273, 0x14000002, 0x12800013, 0xaa1303e0, 0xa9437bfd, 0xa9424ff4, 0xa94157f6,
    0x910103ff, 0xd65f03c0,
};
#define VP_DEPOT_BL 29
#define VP_ADD_BL   41
#define VP_JOIN     43

static uint32_t depot_answer;
static void *depot_table, *depot_app, *added_app;
static char depot_os[16], added_os[16];

static uint32_t stub_has_depot(void *depots, void *app, const char *os) {
    depot_table = depots;
    depot_app = app;
    snprintf(depot_os, sizeof depot_os, "%s", os);
    return depot_answer;
}

static void stub_add_os(void *app, const char *os) {
    added_app = app;
    snprintf(added_os, sizeof added_os, "%s", os);
}

static uint32_t enc_bl(const uint32_t *at, const void *to) {
    return 0x94000000u | (uint32_t)((((intptr_t)to - (intptr_t)at) >> 2) & 0x03FFFFFF);
}

static void platform_join_cases(void) {
    valid_platforms[VP_DEPOT_BL] = enc_bl(&valid_platforms[VP_DEPOT_BL], (const void *)stub_has_depot);
    valid_platforms[VP_ADD_BL]   = enc_bl(&valid_platforms[VP_ADD_BL], (const void *)stub_add_os);
    uintptr_t join = np_compat_probe_platform_join((uintptr_t)valid_platforms);
    check(join == (uintptr_t)&valid_platforms[VP_JOIN], "the join is the instruction after the linux bit");

    static _Alignas(8) uint8_t mgr[0x400], depots[0x4000], app[64];
    *(uint64_t *)(mgr + 0x300) = (uint64_t)(uintptr_t)depots;
    uint64_t x[29] = {0};
    x[19] = COMPAT_PLATFORM_WINDOWS;
    x[20] = 3784030;
    x[21] = (uint64_t)(uintptr_t)app;
    x[22] = (uint64_t)(uintptr_t)mgr;

    depot_answer = 1;
    np_compat_platform_join(x);
    check(depot_table == depots + 0x3968 && depot_app == app && strcmp(depot_os, "macos") == 0,
          "the depot check gets the client's depot table, the app and macos");
    check(added_app == app && strcmp(added_os, "macos") == 0, "macos is added to the app's oslist");
    check(x[19] == (COMPAT_PLATFORM_WINDOWS | COMPAT_PLATFORM_MACOS), "the platform bits gain macos");

    added_app = NULL;
    x[19] = COMPAT_PLATFORM_WINDOWS;
    depot_answer = 0;
    np_compat_platform_join(x);
    check(added_app == NULL && x[19] == COMPAT_PLATFORM_WINDOWS, "no macos depot leaves the app alone");

    depot_app = NULL;
    x[19] = COMPAT_PLATFORM_WINDOWS | COMPAT_PLATFORM_MACOS;
    depot_answer = 1;
    np_compat_platform_join(x);
    check(depot_app == NULL, "an app that lists macos is not checked");

    uint32_t saved = valid_platforms[VP_ADD_BL - 1];
    valid_platforms[VP_ADD_BL - 1] = 0xaa1403e0;
    check(np_compat_probe_platform_join((uintptr_t)valid_platforms) == 0,
          "an oslist call on another register is refused");
    valid_platforms[VP_ADD_BL - 1] = saved;
    np_compat_probe_platform_join((uintptr_t)valid_platforms);

    valid_platforms[VP_DEPOT_BL - 1] = 0xaa1403e1;
    check(np_compat_probe_platform_join((uintptr_t)valid_platforms) == 0,
          "a depot call on another app register is refused");
    valid_platforms[VP_DEPOT_BL - 1] = 0xaa1503e1;
    x[19] = COMPAT_PLATFORM_WINDOWS;
    depot_app = NULL;
    np_compat_platform_join(x);
    check(depot_app == NULL, "a refused probe leaves the join inert");

    static const struct { int at; uint32_t word; const char *why; } refusals[] = {
        { VP_ADD_BL + 1,   0x321d03de, "platform bits outside the saved context are refused" },
        { VP_DEPOT_BL + 1, 0x34000180, "a depot check that does not fall through to the join is refused" },
        { 22,              0x372002a0, "a skip on another platform bit is refused" },
    };
    for (size_t r = 0; r < sizeof refusals / sizeof refusals[0]; r++) {
        int at = refusals[r].at;
        uint32_t kept = valid_platforms[at];
        valid_platforms[at] = refusals[r].word;
        check(np_compat_probe_platform_join((uintptr_t)valid_platforms) == 0, refusals[r].why);
        valid_platforms[at] = kept;
    }

    valid_platforms[VP_DEPOT_BL - 1] = 0xaa0903e1;
    valid_platforms[VP_ADD_BL - 1]   = 0xaa0903e0;
    check(np_compat_probe_platform_join((uintptr_t)valid_platforms) == 0,
          "an app held in a register a call clobbers is refused");
    valid_platforms[VP_DEPOT_BL - 1] = 0xaa1503e1;
    valid_platforms[VP_ADD_BL - 1]   = 0xaa1503e0;
    check(np_compat_probe_platform_join((uintptr_t)valid_platforms) == (uintptr_t)&valid_platforms[VP_JOIN],
          "the fixture is whole again after the refusals");

    enum { VP_LEN = sizeof valid_platforms / sizeof valid_platforms[0] };
    static uint32_t pair[2 * VP_LEN];
    memcpy(pair, valid_platforms, sizeof valid_platforms);
    memcpy(pair + VP_LEN, valid_platforms, sizeof valid_platforms);
    pair[VP_LEN + VP_DEPOT_BL] = enc_bl(&pair[VP_LEN + VP_DEPOT_BL], (const void *)stub_has_depot);
    pair[VP_LEN + VP_ADD_BL]   = enc_bl(&pair[VP_LEN + VP_ADD_BL], (const void *)stub_add_os);
    check(np_compat_probe_platform_join((uintptr_t)(pair + VP_LEN)) == (uintptr_t)&pair[VP_LEN + VP_JOIN],
          "the copy after the RET probes clean on its own");
    pair[VP_ADD_BL + 1] = 0xd503201f;
    check(np_compat_probe_platform_join((uintptr_t)pair) == 0,
          "the probe stops at the RET rather than reading into the next function");

    check(np_compat_probe_platform_join((uintptr_t)valid_platforms_october) ==
              (uintptr_t)&valid_platforms_october[VP_JOIN] && g_join.depots_off == 0x38f0 &&
              g_join.depots_ptr_off == 0x300 && g_join.mgr_reg == 22 && g_join.app_reg == 21 &&
              g_join.bits_reg == 19,
          "the october client probes to the same join with its own depot table offset");
    np_compat_probe_platform_join((uintptr_t)valid_platforms);
}

static const uint32_t yld_release[] = {
    0xd10243ff, 0xa9036ffc, 0xa90467fa, 0xa9055ff8, 0xa90657f6, 0xa9074ff4, 0xa9087bfd, 0x910203fd,
    0xaa0103f4, 0xaa0003f3, 0xf0007fe8, 0xf9401508, 0xb9400108, 0x340000e8, 0x900077c0, 0x91140c00,
    0x9100a3e2, 0x52800081, 0x9430d72a, 0x14000002, 0xd2800000, 0xaa1403f5, 0xf8440ea8, 0xf90017e0,
};
static const uint32_t yld_beta[] = {
    0xd10243ff, 0xa9036ffc, 0xa90467fa, 0xa9055ff8, 0xa90657f6, 0xa9074ff4, 0xa9087bfd, 0x910203fd,
    0xaa0103f4, 0xaa0003f3, 0xb0008208, 0xf9429d08, 0xb9400108, 0x340000e8, 0xd00079a0, 0x913b3400,
    0x9100a3e2, 0x52800081, 0x9431a16b, 0x14000002, 0xd2800000, 0xaa1403f5, 0xf8448ea8, 0xf90017e0,
};
static uint32_t yld_code[64];

static uintptr_t yld_from(const uint32_t *words, size_t n) {
    for (int i = 0; i < 64; i++) yld_code[i] = NOP;
    memcpy(yld_code, words, n * sizeof(*words));
    return (uintptr_t)yld_code;
}

static void head_shift_cases(void) {
    g_tool_shift = 8;
    g_head_shift = 0;
    check(np_compat_probe_head_shift(yld_from(yld_release, 24)) == 1 && g_head_shift == 0,
          "a client with the name at +0x40 keeps the head in place");
    check(np_compat_tool_off(COMPAT_TOOL_NAME_OFF) == 0x40, "the name stays at +0x40");

    g_tool_shift = 16;
    check(np_compat_probe_head_shift(yld_from(yld_beta, 24)) == 1 && g_head_shift == 8,
          "a client that loads the name from +0x48 moves the head by 8");
    check(np_compat_tool_off(COMPAT_TOOL_NAME_OFF) == 0x48, "the name follows the head");
    check(np_compat_tool_off(COMPAT_TOOL_GATE_FLAGS_OFF) == 0x2c, "the gate flags follow the head");
    check(np_compat_tool_off(COMPAT_TOOL_FLAGS_OFF) == 0x30, "the no-app flag follows the head");
    check(np_compat_tool_off(COMPAT_TOOL_PRIORITY_OFF) == 0x40, "the priority follows the head");
    check(np_compat_tool_off(COMPAT_TOOL_DISPLAY_OFF) == 0x58, "the display name follows the head");
    check(np_compat_tool_off(COMPAT_TOOL_INSTALL_OFF) == 0x68, "install keeps the tail shift");
    check(np_compat_tool_off(0x20) == 0x20, "a field ahead of the head stays");

    g_tool_shift = 0;
    g_head_shift = 0;
    check(np_compat_probe_head_shift(yld_from(yld_beta, 24)) == 0 && g_head_shift == 0,
          "a head that moved further than the tail is refused");

    g_tool_shift = 16;
    check(np_compat_probe_head_shift(yld_from(yld_beta, 21)) == 0 && g_head_shift == 0,
          "no name load is refused");
    check(np_compat_probe_head_shift(0) == 0, "no function is refused");
    g_tool_shift = 0;
}

static void unreadable_name_cases(void) {
    static uint8_t mgr[0x400];
    uint8_t *entries = calloc(2, np_compat_tool_stride());
    *(uint8_t **)(mgr + COMPAT_MANAGER_TOOL_ARRAY_OFF) = entries;
    *(uint32_t *)(mgr + COMPAT_MANAGER_TOOL_COUNT_OFF) = 2;
    *(const char **)(entries + np_compat_tool_off(COMPAT_TOOL_NAME_OFF)) = "notproton";
    *(uint64_t *)(entries + np_compat_tool_stride() + np_compat_tool_off(COMPAT_TOOL_NAME_OFF)) =
        0x7600000000ULL;
    g_layout_bad = 0;
    g_checked_array = NULL;
    check(find_tool(mgr, "notproton") == NULL, "a list with an unreadable name is not walked");
    check(np_compat_tool_name(entries) == NULL, "and no name is read from it afterwards");
    g_layout_bad = 0;
    g_checked_array = NULL;
    free(entries);
}

static void enabled_cases(void) {
    g_enabled_off = COMPAT_MANAGER_ENABLED_OFF;

    for (int i = 0; i < CODE_WORDS; i++) code[i] = NOP;
    code[0] = mov_x0(21);
    code[1] = ldrb(21, 0x7C0, 8);
    check(np_compat_probe_enabled_off((uintptr_t)code) == 1, "the enabled flag probes clean");
    check(np_compat_enabled_off() == 0x7C0, "the probed flag offset is what gets reported");

    g_enabled_off = COMPAT_MANAGER_ENABLED_OFF;
    for (int i = 0; i < CODE_WORDS; i++) code[i] = NOP;
    code[0] = mov_x0(21);
    code[1] = ldrb(21, 0x20, 8);
    check(np_compat_probe_enabled_off((uintptr_t)code) == 0,
          "a byte read too early in the object is not taken for the flag");
    check(np_compat_enabled_off() == COMPAT_MANAGER_ENABLED_OFF,
          "a refused flag probe leaves the baseline in place");

    for (int i = 0; i < CODE_WORDS; i++) code[i] = NOP;
    code[0] = ldrb(21, 0x7C0, 8);
    check(np_compat_probe_enabled_off((uintptr_t)code) == 0,
          "a body that never parks this in a register is refused");

    check(np_compat_probe_enabled_off(0) == 0, "no function is refused");
}

static uintptr_t redirected_site;
static void *redirected_to;

int np_redirect_code(uintptr_t site, void *target, const char *what) {
    (void)what;
    redirected_site = site;
    redirected_to = target;
    return 1;
}

static void getter_cases(void) {
    static uintptr_t vtable[2];
    static uint8_t manager[0x1000];
    struct mach_header_64 mh = {0};
    g_enabled_off = 0x7C0;
    stub_text = (uintptr_t)code;
    stub_text_size = sizeof code;
    stub_vptr = (uintptr_t)vtable;

    for (int i = 0; i < CODE_WORDS; i++) code[i] = NOP;
    code[0] = ldrb(0, 0x7C8, 0);
    code[1] = 0xD65F03C0u;
    vtable[0] = (uintptr_t)code;
    redirected_site = 0;
    check(np_compat_bind_manager(&mh, 0, (uintptr_t)code) == 0 && !redirected_site,
          "a first virtual reading some other byte is left alone");

    vtable[0] = (uintptr_t)code + sizeof code;
    check(np_compat_bind_manager(&mh, 0, (uintptr_t)code) == 0,
          "a first virtual outside the code is left alone");

    code[0] = ldrb(0, 0x7C0, 0);
    vtable[0] = (uintptr_t)code;
    check(np_compat_bind_manager(&mh, 0, (uintptr_t)code) == 1 && redirected_site == (uintptr_t)code
          && vtable[0] == (uintptr_t)code,
          "the bare flag read is redirected and the vtable is left as it is");
    memcpy(manager, &stub_vptr, sizeof stub_vptr);
    check(np_compat_is_manager(manager) && !np_compat_is_manager(code),
          "only an object with the manager's vtable counts as the manager");
    check(((uint64_t (*)(void *))redirected_to)(manager) == 1 && manager[0x7C0] == 1,
          "the replacement says yes and sets the flag");
    static uint8_t other[0x1000];
    other[0x7C0] = 0;
    check(((uint64_t (*)(void *))redirected_to)(other) == 0 && other[0x7C0] == 0,
          "another object reaching the same code reads its own byte and is not written");

    stub_text = stub_vptr = 0;
    g_enabled_off = COMPAT_MANAGER_ENABLED_OFF;
}

// A manager holding `count` entries, the one at `named_slot` carrying the tool name.
static uint8_t manager[0x400];
static uint8_t entries[(COMPAT_MANAGER_TOOLS_HEADROOM + 64) * (COMPAT_TOOL_STRIDE + 256)];

static void *build_manager(uint32_t count, int named_slot) {
    memset(manager, 0, sizeof manager);
    memset(entries, 0, sizeof entries);
    *(uint8_t **)(manager + COMPAT_MANAGER_TOOL_ARRAY_OFF) = entries;
    *(uint32_t *)(manager + COMPAT_MANAGER_TOOL_COUNT_OFF) = count;
    if (named_slot >= 0) {
        uint8_t *entry = entries + (size_t)named_slot * np_compat_tool_stride();
        *(const char **)(entry + COMPAT_TOOL_NAME_OFF) = TOOL_DIR_NAME;
    }
    return manager;
}

static void mac_tool_cases(void) {
    static const struct { const char *name, *from, *to; } tool[] = {
        { "fexmac", "macos", "macos" }, { "winwine", "windows", "macos" },
        { "both", "windows,macos", "macos" }, { "nolist", NULL, NULL },
        { "back", "macos", "windows" }, { NULL, "macos", "macos" }, { "native", "macos", "macos" },
    };
    const char *names[8];
    void *saved = g_manager;
    g_manager = NULL;
    check(np_compat_mac_tools(names, 8) == 0, "no manager has no tools");
    for (int shift = 0; shift <= 8; shift += 8) {
        g_tool_shift = shift;
        g_manager = build_manager(7, -1);
        for (size_t i = 0; i < 7; i++) {
            uint8_t *e = entries + i * np_compat_tool_stride();
            *(const char **)(e + np_compat_tool_off(COMPAT_TOOL_NAME_OFF)) = tool[i].name;
            *(const char **)(e + np_compat_tool_off(COMPAT_TOOL_FROM_OSLIST_OFF)) = tool[i].from;
            *(const char **)(e + np_compat_tool_off(COMPAT_TOOL_TO_OSLIST_OFF)) = tool[i].to;
        }
        check(np_compat_mac_tools(names, 8) == 2 && strcmp(names[0], "fexmac") == 0
              && strcmp(names[1], "native") == 0, "only tools with the expected OS lists are returned");
        check(np_compat_mac_tools(names, 1) == 1, "returns no more names than requested");
    }
    g_tool_shift = 0;
    g_manager = saved;
}

static void manager_cases(void) {
    g_tool_shift = 0;

    void *mgr = build_manager(3, 1);
    void *want = entries + np_compat_tool_stride();
    check(np_compat_registered_tool(mgr) == want, "the entry registered under the tool name is found");

    check(np_compat_registered_tool(build_manager(3, -1)) == NULL,
          "a manager holding no entry of ours reports none");
    check(np_compat_registered_tool(NULL) == NULL, "no manager reports no entry");

    // A count this large means the offset it was read from moved, so the array it
    // describes is not one to walk.
    uint32_t cap = np_compat_manager_tools_max();
    check(cap <= COMPAT_MANAGER_TOOLS_HEADROOM + 64, "the manager fixture holds the cap");
    check(np_compat_registered_tool(build_manager(cap + 1, 1)) == NULL,
          "a count past the cap is refused rather than walked");
    check(np_compat_registered_tool(build_manager(cap, -1)) == NULL,
          "a count at the cap is still walked");

    mgr = build_manager(3, 1);
    *(uint8_t **)((uint8_t *)mgr + COMPAT_MANAGER_TOOL_ARRAY_OFF) = NULL;
    check(np_compat_registered_tool(mgr) == NULL, "a manager with no array is refused");

    // The walk steps by the live stride, so an entry that grew is still found.
    g_tool_shift = 8;
    mgr = build_manager(3, 2);
    check(np_compat_registered_tool(mgr) == entries + 2 * np_compat_tool_stride(),
          "the walk steps by the live stride rather than the baseline");
    g_tool_shift = 0;
}

#define REGISTRATION_CLIENT_SHIFT 8
static const uint32_t registration_paths[] = {160, 168, 176, 216, 224, 232, 240, 288};
static const uint32_t registration_strings[] = {
    64, 80, 96, 120, 128, 160, 168, 176, 216, 224, 232, 240, 288
};
static int partial_paths;

static void stub_register_tool(void *mgr, void *source) {
    uint8_t *tool = source;
    uint32_t *count = (uint32_t *)((uint8_t *)mgr + COMPAT_MANAGER_TOOL_COUNT_OFF);
    uint8_t *copy = entries + (*count)++ * np_compat_tool_stride();
    registration_calls++;
    for (size_t i = 0; i < sizeof(registration_paths) / sizeof(*registration_paths); i++) {
        if (partial_paths && i % 2) continue;
        char *path = strdup("/pfx/drive_c/users/steamuser");
        path_allocations[path_count++] = path;
        *(char **)(tool + registration_paths[i] + g_tool_shift - REGISTRATION_CLIENT_SHIFT) = path;
    }
    memcpy(copy, tool, np_compat_tool_stride());
    for (size_t i = 0; i < sizeof(registration_strings) / sizeof(*registration_strings); i++) {
        uint32_t field = registration_strings[i];
        uint32_t off = field + (field >= 96 ? g_tool_shift - REGISTRATION_CLIENT_SHIFT : 0);
        const char *str = *(const char **)(tool + off);
        *(char **)(copy + off) = str ? strdup(str) : NULL;
    }
}

static void registration_case(int shift, int mode) {
    tool_entry_t tools[2] = {0};
    g_tool_shift = shift;
    g_tools = tools;
    g_tool_count = mode == 4 ? 0 : 2;
    int existing = mode == 1 ? 2 : mode == 2 ? 1 : 0;
    fail_calloc = mode == 3;
    missing_allocator = mode == 5;
    partial_paths = mode == 6;
    build_manager(existing, -1);
    for (int i = 0; i < g_tool_count; i++) {
        snprintf(tools[i].name, sizeof(tools[i].name), "notproton-%d", i);
        snprintf(tools[i].display, sizeof(tools[i].display), "Tool %d", i);
        snprintf(tools[i].dir, sizeof(tools[i].dir), "/tools/tool%d", i);
        if (i < existing)
            *(const char **)(entries + i * np_compat_tool_stride() + COMPAT_TOOL_NAME_OFF) = tools[i].name;
    }
    track_registration = 1;
    np_compat_register_crossover(NULL);
    np_compat_register_crossover(manager);
    check(buffer_allocations == 0, "registration waits for a manager and function");
    np_compat_set_register_fn((uintptr_t)stub_register_tool);
    np_compat_register_crossover(manager);
    int expected = fail_calloc ? 0 : g_tool_count - existing;
    check(registration_calls == expected, "only missing tools are registered");
    check(registration_buffer == NULL, "the temporary entry buffer is freed");
    check(buffer_frees == buffer_successes, "each successful allocation is freed once");
    check(path_frees == (missing_allocator ? 0 : path_count), "every owned path uses Plat_Free");
    for (int i = existing; i < existing + expected; i++) {
        uint8_t *copy = entries + i * np_compat_tool_stride();
        check(!strcmp(*(char **)(copy + COMPAT_TOOL_NAME_OFF), tools[i].name),
              "the manager's name survives temporary cleanup");
        for (size_t j = 0; j < sizeof(registration_strings) / sizeof(*registration_strings); j++) {
            uint32_t field = registration_strings[j];
            uint32_t off = field + (field >= 96 ? shift - REGISTRATION_CLIENT_SHIFT : 0);
            char *str = *(char **)(copy + off);
            if (field >= 160 && str)
                check(!strcmp(str, "/pfx/drive_c/users/steamuser"), "the manager owns its path copy");
            free(str);
        }
    }
    int attempts = buffer_allocations;
    np_compat_register_crossover(manager);
    check(buffer_allocations == attempts && registration_calls == expected,
          "repeated queries neither allocate nor register again");
    for (int i = 0; i < path_count; i++) free(path_allocations[i]);
    free(registration_buffer);
}

static void registration_cases(void) {
    const int shifts[] = {0, 8, 64, 128};
    for (size_t i = 0; i < sizeof(shifts) / sizeof(*shifts); i++) {
        for (int mode = 0; mode < 7; mode++) {
            fflush(NULL);
            pid_t child = fork();
            if (child == 0) {
                failures = 0;
                registration_case(shifts[i], mode);
                fflush(NULL);
                _exit(failures ? 1 : 0);
            }
            int status = 0;
            check(child > 0 && waitpid(child, &status, 0) == child &&
                  WIFEXITED(status) && WEXITSTATUS(status) == 0,
                  "registration ownership case passes");
        }
    }
}

static void tool_list_cases(void) {
    static const char path[] = "out/compatcheck-tools";
    FILE *f = fopen(path, "w");
    if (!f) {
        check(0, "the tool list fixture can be written");
        return;
    }
    fputs("notproton\t27.0.0.40921-fex\tfex\tCrossOver Preview (FEX)\n"
          "notproton-fex-41069\t27.0.0.41069-fex\tfex\tCrossOver Preview 41069 (FEX)\n"
          "notproton-fex-rosetta\t27.0.0.40921-fex\trosetta\tCrossOver Preview (Rosetta)\n"
          "notproton-26.3\t26.3.0.39832\trosetta\tCrossOver 26.3\n"
          "notproton\t26.3.0.39832\trosetta\tDuplicate\n"
          "proton-other\t1\trosetta\tForeign\n"
          "notproton-x\t1\tarm\tBad flavor\n"
          "notproton-q\t1\trosetta\tQuote\"d\n"
          "notproton-short\t1\trosetta\n"
          "\n", f);
    fclose(f);

    int kept = np_compat_load_tool_list(path, "/tools");
    unlink(path);

    check(kept == 4, "only well-formed, unique, notproton-named lines are kept");
    check(strcmp(g_tools[0].name, "notproton") == 0
          && strcmp(g_tools[0].flavor, "fex") == 0, "the first line stays first");
    check(strcmp(g_tools[3].build, "26.3.0.39832") == 0
          && strcmp(g_tools[3].dir, "/tools/notproton-26.3") == 0,
          "each tool carries its build and directory");

    uint8_t *mgr = build_manager(3, -1);
    *(const char **)(entries + np_compat_tool_stride() + COMPAT_TOOL_NAME_OFF) = "notproton-26.3";
    check(np_compat_registered_tool(mgr) == entries + np_compat_tool_stride(),
          "the most preferred tool the manager holds is the default");
    *(const char **)(entries + COMPAT_TOOL_NAME_OFF) = "notproton";
    check(np_compat_registered_tool(mgr) == entries,
          "the first listed tool wins when the manager holds it");

    const char *fex[3] = { NULL, NULL, NULL };
    check(np_compat_fex_tools(fex, 3) == 2 && strcmp(fex[0], "notproton") == 0
          && strcmp(fex[1], "notproton-fex-41069") == 0 && !fex[2],
          "only the fex flavor counts as FEX, not a FEX build's Rosetta tool");
    fex[0] = fex[1] = NULL;
    check(np_compat_fex_tools(fex, 1) == 1 && strcmp(fex[0], "notproton") == 0 && !fex[1],
          "the FEX list stops at its limit, keeping the first listed");

    f = fopen(path, "w");
    if (!f) {
        check(0, "the long tool list fixture can be written");
        return;
    }
    for (int i = 0; i < 40; i++)
        fprintf(f, "notproton-%d\t1\trosetta\tTool %d\n", i, i);
    fclose(f);
    kept = np_compat_load_tool_list(path, "/tools");
    unlink(path);
    check(kept == 40 && strcmp(g_tools[39].name, "notproton-39") == 0
          && strcmp(g_tools[0].dir, "/tools/notproton-0") == 0, "a long list keeps every tool");
    np_compat_tool_info_t info;
    check(np_compat_tool_by_name("notproton-39x", 12, &info) && strcmp(info.name, "notproton-39") == 0
          && strcmp(info.display, "Tool 39") == 0 && !info.fex, "the last of a long list is found by name");
    check(!np_compat_tool_by_name("notproton-3", 10, &info) && !np_compat_tool_by_name("notproton-40", 12, &info)
          && !np_compat_tool_by_name(NULL, 0, &info), "a name has to match a listed tool whole");
    check(strcmp(np_compat_fallback_tool_name(), "notproton-0") == 0,
          "the fallback is the first configured tool");
    check(np_compat_fex_tools(fex, 3) == 0, "a list with no FEX tool has no FEX names");

    check(np_compat_load_tool_list("out/compatcheck-missing", "/tools") == 0
          && !g_tool_list_present, "a missing list keeps no tools and says so");
}

static void put_file(const char *path, const char *text) {
    FILE *f = fopen(path, "w");
    if (!f) return;
    fputs(text, f);
    fclose(f);
}

static void register_port(void *mgr, void *source) {
    uint8_t *tool = source;
    uint32_t *count = (uint32_t *)((uint8_t *)mgr + COMPAT_MANAGER_TOOL_COUNT_OFF);
    check(!strcmp(*(char **)(tool + COMPAT_TOOL_FROM_OSLIST_OFF), "windows")
          && !strcmp(*(char **)(tool + COMPAT_TOOL_TO_OSLIST_OFF), "macos"),
          "a port keeps the Windows depot and runs on macOS");
    memcpy(entries + (*count)++ * np_compat_tool_stride(), tool, np_compat_tool_stride());
}

static void native_tool_cases(void) {
    static const char home[] = "out/compatcheck-native-home";

    if (system("rm -rf out/compatcheck-native-home && mkdir -p "
               "'out/compatcheck-native-home/Library/Application Support/Steam'") != 0) {
        check(0, "the native tool fixture can be made");
        return;
    }
    home_override = home;
    g_tool_list_present = 0;
    g_tool_count = 0;

    check(np_compat_ensure_tool_manifest() == 0, "the manifest pass succeeds with no tool list");

    char p[640];
    snprintf(p, sizeof(p), "%s/Library/Application Support/Steam/compatibilitytools.d/np-native/run", home);
    check(access(p, X_OK) == 0, "and installs the native tool's shim anyway, executable");

    snprintf(p, sizeof(p),
             "%s/Library/Application Support/Steam/compatibilitytools.d/np-native/compatibilitytool.vdf", home);
    FILE *f = fopen(p, "r");
    char vdf[1024] = "";
    if (f) { vdf[fread(vdf, 1, sizeof(vdf) - 1, f)] = 0; fclose(f); }
    check(strstr(vdf, "\"from_oslist\" \"macos\"") != NULL,
          "declaring macos, which is what puts it on a mac build's dropdown");

    snprintf(p, sizeof(p), "%s/Library/Application Support/Steam/compatibilitytools.d/np-native/build", home);
    check(access(p, F_OK) != 0, "and no build file, so it is never adopted as a runner");

    const char *plugins = "out/compatcheck-native-home/Library/Application Support/notproton/plugins";
    if (system("mkdir -p 'out/compatcheck-native-home/Library/Application Support/notproton/plugins'") != 0) {
        check(0, "the plugins folder can be made");
        return;
    }
    snprintf(p, sizeof p, "%s/port.conf", plugins);
    put_file(p, "[NOTPROTON_DEMO]\nlabel = Demo port\napps = 42\napps = 421\napps = 42\nnative_port = Game.app\n"
                "[NOTPROTON_SHARED]\nlabel = Shared\nnative_port = ~/Engine/launch.sh\n");
    check(!np_compat_ensure_tool_manifest() && g_port_count == 3, "one entry per AppID plus the shared tool");
    const char *name = "np-port-42-DEMO", *shared = "np-port-any-SHARED";
    check(np_compat_tool_allowed(name, 42) && !np_compat_tool_allowed(name, 421)
          && !np_compat_tool_allowed(name, 0) && !np_compat_tool_allowed("np-port-42-MISSING", 42),
          "only the configured app can select the port");
    check(np_compat_tool_allowed(shared, 43) && !np_compat_tool_allowed(shared, 0)
          && !np_compat_tool_allowed(shared, 0x80000001), "shared ports stay out of defaults and shortcuts");
    np_compat_set_register_fn((uintptr_t)register_port);
    np_compat_register_crossover(build_manager(0, -1));
    const char *names[4], *flavors[4];
    check(np_compat_mac_tools(names, 4) == 3 && !strcmp(names[0], name)
          && !strcmp(*(const char **)(entries + COMPAT_TOOL_DISPLAY_OFF), "Demo port"),
          "the manager and native plugin list include the ports");
    check(np_compat_tool_flavors(names, flavors, 4) == 4 && !strcmp(flavors[1], "native"),
          "ports accept native plugins");
    np_compat_tool_info_t runner;
    check(!np_compat_registered_tool(manager) && !np_compat_tools(&runner, 1),
          "a port cannot supply a runner or become the fallback");
    unlink(p);
    check(!np_compat_ensure_tool_manifest() && !np_compat_tool_allowed(name, 42),
          "removing the plugin retires the port");
    home_override = NULL;
}

static void adopted_tool_cases(void) {
    static const char list[] = "out/compatcheck-adopt-list";
    static const char root[] = "out/compatcheck-adopt";
    static const struct { const char *dir, *build, *flavor; int vdf; } fixture[] = {
        { "arc",            "26.3.0.39832\n",          NULL,        1 },
        { "arcfex",         " 27.0.0.40921-fex \n",    NULL,        1 },
        { "arcfexr",        "27.0.0.40921-fex\n",      "rosetta\n", 1 },
        { "fexmac",         NULL,                      NULL,        1 },
        { "stray",          "26.3.0.39832\n",          NULL,        0 },
        { "unknown",        "9.9.9\n",                 NULL,        1 },
        { "bad",            "26.3.0.39832;x\n",        NULL,        1 },
        { "notproton-26.3", "26.3.0.39832\n",          "rosetta\n", 1 },
        { "nonl",           "26.3.0.39832",            NULL,        1 },
        { "crlf",           "26.3.0.39832\r\n",        NULL,        1 },
        { "arcfexn",        "27.0.0.40921-fex\n",      "rosetta",   1 },
        { "np-native",      NULL,                      "native\n",  1 },
    };
    if (system("rm -rf out/compatcheck-adopt") != 0 || mkdir(root, 0755) != 0) {
        check(0, "the adopted tool fixture can be made");
        return;
    }
    char p[256];
    for (size_t i = 0; i < sizeof(fixture) / sizeof(fixture[0]); i++) {
        snprintf(p, sizeof(p), "%s/%s", root, fixture[i].dir);
        mkdir(p, 0755);
        if (fixture[i].vdf) {
            snprintf(p, sizeof(p), "%s/%s/compatibilitytool.vdf", root, fixture[i].dir);
            put_file(p, "\"compatibilitytools\" {}\n");
        }
        if (fixture[i].build) {
            snprintf(p, sizeof(p), "%s/%s/build", root, fixture[i].dir);
            put_file(p, fixture[i].build);
        }
        if (fixture[i].flavor) {
            snprintf(p, sizeof(p), "%s/%s/flavor", root, fixture[i].dir);
            put_file(p, fixture[i].flavor);
        }
    }
    put_file(list, "notproton\t27.0.0.40921-fex\tfex\tCrossOver Preview (FEX)\n"
                   "notproton-26.3\t26.3.0.39832\trosetta\tCrossOver 26.3\n");

    check(np_compat_load_tool_list(list, root) == 2, "the adopted tool list loads");
    check(np_compat_adopt_tools(root) == 4,
          "only a tool with a compatibilitytool.vdf and a build file naming a listed build is adopted");
    const char *names[8], *builds[8], *archs[8];
    size_t n = np_compat_tool_builds(names, builds, archs, 8);
    check(n == 6 && strcmp(names[0], "notproton") == 0 && strcmp(names[1], "notproton-26.3") == 0,
          "the panel gets our own tools first, then the adopted ones");
    int arc = 0, arcfex = 0, arcfexr = 0, arcfexn = 0, unread = 0;
    for (size_t i = 2; i < n; i++) {
        arcfexn |= strcmp(names[i], "arcfexn") == 0 && strcmp(archs[i], "aarch64") == 0;
        unread |= strcmp(names[i], "nonl") == 0 || strcmp(names[i], "crlf") == 0;
        arc |= strcmp(names[i], "arc") == 0 && strcmp(builds[i], "26.3.0.39832") == 0
               && strcmp(archs[i], "x86_64") == 0;
        arcfex |= strcmp(names[i], "arcfex") == 0 && strcmp(builds[i], "27.0.0.40921-fex") == 0
                  && strcmp(archs[i], "aarch64") == 0;
        arcfexr |= strcmp(names[i], "arcfexr") == 0 && strcmp(builds[i], "27.0.0.40921-fex") == 0
                   && strcmp(archs[i], "x86_64") == 0;
    }
    check(arc, "a tool on a Rosetta build runs Rosetta");
    check(arcfex, "a tool with no flavor file on a FEX build runs FEX, as the run script picks");
    check(arcfexr, "a flavor file is honoured the way the run script reads it");
    check(!unread, "a build file the run script's read would come up empty on is not adopted");
    check(arcfexn, "a flavor file the run script's read would come up empty on is ignored");

    const char *fnames[16], *flavors[16];
    size_t fn = np_compat_tool_flavors(fnames, flavors, 16);
    check(fn > 0 && strcmp(fnames[fn - 1], "np-native") == 0 && strcmp(flavors[fn - 1], "native") == 0,
          "the panel learns the native tool's flavor");

    const char *fex[4] = { NULL, NULL, NULL, NULL };
    check(np_compat_fex_tools(fex, 4) == 3 && strcmp(fex[0], "notproton") == 0
          && (strcmp(fex[1], "arcfex") == 0 || strcmp(fex[2], "arcfex") == 0),
          "an adopted FEX tool is a FEX tool to the panel");

    np_compat_tool_info_t info;
    check(!np_compat_tool_by_name("arc", 3, &info) && g_tool_count == 2,
          "an adopted tool is neither registered nor given the Settings page's per-tool defaults");

    check(np_compat_load_tool_list(list, root) == 2 && np_compat_tool_builds(names, builds, archs, 8) == 2,
          "reloading the list drops what was adopted from the old one");
    check(np_compat_adopt_tools("out/compatcheck-adopt-missing") == 0,
          "a missing folder adopts nothing");

    unlink(list);
    if (system("rm -rf out/compatcheck-adopt") != 0) check(0, "the adopted tool fixture is removed");
}

static void tool_launch_cases(void) {
    static const char *tool[] = {
        "'/tools/compatibilitytools.d/notproton/.'/run waitforexitandrun  '/g/game.exe'",
        "A=1 '/tools/compatibilitytools.d/notproton-26.3/.'/run waitforexitandrun  '/g/game.exe' -x",
        "'/tools/compatibilitytools.d/notproton-fex-rosetta/.'/run run ",
        "'/tools/compatibilitytools.d/notproton'/run waitforexitandrun  '/g/game.exe'",
        "'/Volumes/Ext/Steam/compatibilitytools.d/notproton/.'/run waitforexitandrun '/g/game.exe'",
        "'/tools/compatibilitytools.d/proton-other/.'/run waitforexitandrun '/g/game.exe'",
        "WINEMSYNC=1 '/tools/compatibilitytools.d/fexmac/.'/run waitforexitandrun '/g/hl2.sh' -game hl2",
        "'/tools/compatibilitytools.d/notproton'/other '/g/game.exe'",
        "'/tools/compatibilitytools.d/native/.'/native_run",
    };
    static const char *native[] = {
        "'/g/Game.app' -windowed",
        "'/g/Game.app/Contents/MacOS/Game'",
        "'/tools/compatibilitytools.d/notproton/Game' -x",
        "'/tools/compatibilitytools.d/notproton/sub/.'/run waitforexitandrun '/g/game.exe'",
        "'/tools/compatibilitytools.d/.'/run waitforexitandrun '/g/game.exe'",
        "'/tools/compatibilitytools.d/fexmac/.'/ '/g/game.exe'",
        "'/g/compatibilitytools.d/Game.app'",
        "",
    };
    for (size_t i = 0; i < sizeof(tool) / sizeof(tool[0]); i++)
        check(np_compat_runs_tool(tool[i]), tool[i]);
    for (size_t i = 0; i < sizeof(native) / sizeof(native[0]); i++)
        check(!np_compat_runs_tool(native[i]), native[i]);
    check(!np_compat_runs_tool(NULL), "no command line is no tool launch");
}

static uint8_t *g_app_tool;

static void *stub_tool_for_app(void *mgr, uint32_t appid) {
    (void)mgr;
    return appid == 7 ? g_app_tool : NULL;
}

static void app_tool_cases(void) {
    static const struct { const char *dir; int want; } dirs[] = {
        { "/t/compatibilitytools.d/notproton", 1 },
        { "/t/compatibilitytools.d/fexmac", 1 },
        { "/t/compatibilitytools.d/np-native/", 1 },
        { "/t/compatibilitytools.d/np-native/np-port-42-DEMO", 1 },
        { "/t/compatibilitytools.d/proton-other/.", 1 },
        { "/t/steamapps/common/Proton 9.0", 0 },
        { "/t/compatibilitytools.d/fexmac/sub", 0 },
        { "/t/compatibilitytools.d/", 0 },
        { NULL, 0 },
    };
    void *saved = g_manager;
    g_manager = build_manager(1, -1);
    g_app_tool = entries;
    np_compat_set_find_tool_fn((uintptr_t)stub_tool_for_app);
    for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
        *(const char **)(entries + np_compat_tool_off(COMPAT_TOOL_INSTALL_OFF)) = dirs[i].dir;
        check(np_compat_app_runs_any_tool(7) == dirs[i].want, dirs[i].dir ? dirs[i].dir : "no install folder");
        if (dirs[i].dir) {
            char cmd[256];
            size_t len = strlen(dirs[i].dir);
            while (len && (dirs[i].dir[len - 1] == '/' || dirs[i].dir[len - 1] == '.')) len--;
            snprintf(cmd, sizeof cmd, "'%.*s/.'/run waitforexitandrun '/g/game.exe'", (int)len, dirs[i].dir);
            check(np_compat_runs_tool(cmd) == dirs[i].want, "its launch gets the shell exactly when its arguments are doubled");
        }
    }
    check(!np_compat_app_runs_any_tool(8), "an app with no tool has nothing doubled");
    check(!np_compat_resolves_no_tool(g_manager, 7), "an app with a tool keeps compat on");
    check(np_compat_resolves_no_tool(g_manager, 8), "an app with no tool turns compat off");
    check(!np_compat_resolves_no_tool(g_manager, 0), "appid zero is left to the client");
    check(!np_compat_resolves_no_tool(NULL, 8), "no manager is left to the client");
    np_compat_set_find_tool_fn(0);
    check(!np_compat_resolves_no_tool(g_manager, 8), "no lookup is left to the client");
    g_manager = saved;
}

static int put(const char *dir, const char *name, const char *text) {
    char path[768];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    FILE *f = fopen(path, "w");
    if (!f) return -1;
    fputs(text, f);
    return fclose(f);
}

static int exists(const char *path) {
    return access(path, F_OK) == 0;
}

static void stale_tool_cases(void) {
    char root[] = "out/compatcheck-toolsd.XXXXXX";
    if (!mkdtemp(root)) {
        check(0, "the tools directory fixture can be made");
        return;
    }
    char current[700], legacy[700], user[700], lookalike[700];
    snprintf(current, sizeof(current), "%s/notproton-26.3", root);
    snprintf(legacy, sizeof(legacy), "%s/notproton", root);
    snprintf(user, sizeof(user), "%s/notproton-mine", root);
    snprintf(lookalike, sizeof(lookalike), "%s/notproton-copy", root);
    const char *dirs[] = { current, legacy, user, lookalike };
    for (size_t i = 0; i < 4; i++) mkdir(dirs[i], 0755);

    put(current, "flavor", "rosetta\n");
    put(current, "run", "#!/bin/sh\n# notproton CrossOver compatibility tool shim\n");
    put(legacy, "run", "#!/bin/sh\n# notproton CrossOver compatibility tool shim\nset -e\n");
    put(legacy, "toolmanifest.vdf", "\"manifest\" {}\n");
    put(legacy, "compatibilitytool.vdf", "\"compatibilitytools\" {}\n");
    put(user, "run", "#!/bin/sh\nexec my-wine \"$@\"\n");
    put(lookalike, "run", "#!/bin/sh\n# notproton CrossOver compatibility tool shim\n");
    put(lookalike, "notes.txt", "mine\n");

    g_tool_count = 0;
    remove_unlisted_tools(root);

    check(!exists(current), "an unlisted tool with a flavor file is removed");
    check(!exists(legacy), "the single-tool dylib's directory is removed");
    check(exists(user), "a notproton directory the user wrote stays");
    char notes[768];
    snprintf(notes, sizeof(notes), "%s/notes.txt", lookalike);
    check(exists(notes), "files this project did not write stay with their directory");

    remove(notes);
    char path[768];
    snprintf(path, sizeof(path), "%s/run", user);
    remove(path);
    rmdir(user);
    rmdir(lookalike);
    rmdir(root);
}

static uint32_t stub_platforms_value;
static uint32_t stub_platforms(void *mgr, uint32_t appid) {
    (void)mgr; (void)appid;
    return stub_platforms_value;
}

static const char *stub_mapping_entry[3];
static void *stub_find_mapping(void *mgr, uint32_t appid) {
    (void)mgr; (void)appid;
    return stub_mapping_entry;
}

static uint32_t last_priority;
static uint32_t last_appid;
static void stub_set_mapping(void *mgr, uint32_t appid, const char *tool_name,
                             const char *config, uint32_t priority) {
    (void)mgr; (void)tool_name; (void)config;
    last_appid = appid;
    last_priority = priority;
}

static void installed_fn_cases(void) {
    // Nothing installed is the state before the client has given the function up, and
    // every one of these reads as "cannot say" rather than as an answer.
    g_get_valid_platforms = NULL;
    g_find_mapping = NULL;
    check(np_compat_valid_platforms(manager, 7) == 0, "no platforms function reports no platform");
    check(np_compat_would_force(manager, 7) == false, "no platforms function forces nothing");
    check(np_compat_app_mapping(manager, 7) == NULL, "no mapping function reports no mapping");

    np_compat_set_valid_platforms_fn((uintptr_t)stub_platforms);
    stub_platforms_value = COMPAT_PLATFORM_WINDOWS;
    check(np_compat_would_force(manager, 7), "a windows-only app takes the default");

    stub_platforms_value = COMPAT_PLATFORM_WINDOWS | COMPAT_PLATFORM_MACOS;
    check(!np_compat_would_force(manager, 7), "an app with a macOS build is left alone");

    stub_platforms_value = COMPAT_PLATFORM_MACOS;
    check(!np_compat_would_force(manager, 7), "a macOS-only app is left alone");

    stub_platforms_value = COMPAT_PLATFORM_WINDOWS;
    check(!np_compat_would_force(manager, 0), "appid zero is not an app to force");
    check(np_compat_valid_platforms(NULL, 7) == 0, "no manager reports no platform");

    np_compat_set_app_mapping_fn((uintptr_t)stub_find_mapping);
    stub_mapping_entry[0] = "notproton";
    check(np_compat_app_mapping(manager, 7) != NULL, "a mapped app reports its entry");
    check(strcmp(np_compat_app_mapping(manager, 7), "notproton") == 0,
          "the name in the entry is what comes back");
    check(np_compat_app_mapping(manager, 0) == NULL,
          "appid zero is refused rather than reaching the global entry");

    // An entry naming nothing is how the client holds an app that was taken off tools.
    stub_mapping_entry[0] = "";
    check(np_compat_app_mapping(manager, 7) == NULL, "an empty name reports no mapping");
    stub_mapping_entry[0] = NULL;
    check(np_compat_app_mapping(manager, 7) == NULL, "an entry naming nothing reports no mapping");

    np_compat_set_mapping_fn((uintptr_t)stub_set_mapping);
    last_priority = 0;
    np_compat_map_tool(manager, 7, "notproton");
    check(last_appid == 7 && last_priority == COMPAT_MAPPING_PRIORITY_APP,
          "an app mapping outranks the global one");

    last_priority = 0;
    np_compat_map_tool(manager, 0, "notproton");
    check(last_appid == 0 && last_priority == COMPAT_MAPPING_PRIORITY_GLOBAL,
          "the global mapping stays under the threshold that skips the platform check");

    last_priority = 0;
    np_compat_map_tool(manager, 7, NULL);
    check(last_priority == 0, "mapping an app to no tool at all reaches the client as nothing");
}

static const uint32_t SET_SHORTCUT_EXE[] = {
    0xD10103FF, 0xA90157F6, 0xA9024FF4, 0xA9037BFD, 0x9100C3FD, 0xAA0303F3, 0xB940380A,
    0x3100055F, 0x54000200, 0xAA0003F4, 0xF9402808, 0x91001109, 0x93407D4A, 0x8B0A150B,
    0xB940116D, 0xAA0803EC, 0x6B0101BF, 0x54000068, 0xAA0903EC, 0x54000222, 0xD37BE94A,
    0xB86A698A, 0x3100055F, 0x54FFFEA1, 0xB40000D3, 0xF90003E1, 0x900056E1, 0x912B9021,
    0xAA1303E0, 0x94167236, 0x52800000, 0xA9437BFD, 0xA9424FF4, 0xA94157F6, 0x910103FF,
    0xD65F03C0, 0xF9400D75, 0x910042A0, 0xAA0203E1, 0x9416718C, 0xAA1503E0, 0xAA1303E1,
    0x9400000B, 0xB40000B3, 0xF9400268, 0xB4000068, 0x39400108, 0x35FFFDE8, 0xAA1403E0,
    0xAA1503E1, 0x97FFFDB6, 0x52800020, 0x17FFFFEB,
};
#define SET_EXE_NOTIFY_BL 50

static const uint32_t SHORTCUT_NOTIFY[] = {
    0xD100C3FF, 0xA9014FF4, 0xA9027BFD, 0x910083FD, 0xAA0003F3, 0xB9400028, 0xB9000BE8,
    0xF9403428, 0xF100011F, 0x1A9F07E8, 0x390033E8, 0xF9400414,
};

static const uint32_t GET_WILDCARD_MAPPING[0x100 / sizeof(uint32_t)] = {
    0xD10143FF, 0xA90257F6, 0xA9034FF4, 0xA9047BFD, 0x910103FD, 0x34000541, 0xAA0103F4,
    0xAA0003F5, 0xB90017FF, 0x910FE000, 0x910053E1, 0x97FFFF0B, 0xAA0003F3, 0xB4000180,
    0xF9400268, 0xB9401108, 0x7103E91F, 0x5400010B, 0xF90003F4, 0xF0008E20, 0x912A6000,
    0x900077E1, 0x91024C21, 0x97E8D865, 0x14000023, 0xB9001FF4, 0x39006FFF, 0x911A62A0,
    0x910073E1, 0x91006FE2, 0x97FF0A8C, 0x340003C0,
};
#define WILDCARD_LOOKUP_BL 30

#define NOTIFY_AT 64

static uintptr_t bl_dest(const uint32_t *at) {
    uintptr_t target = 0;
    a64_bl((uintptr_t)at, *at, &target);
    return target;
}

static void shortcut_probe_cases(void) {
    static uint32_t code[NOTIFY_AT + 16];
    memcpy(code, SET_SHORTCUT_EXE, sizeof(SET_SHORTCUT_EXE));
    memcpy(code + NOTIFY_AT, SHORTCUT_NOTIFY, sizeof(SHORTCUT_NOTIFY));
    code[SET_EXE_NOTIFY_BL] = 0x94000000u | (uint32_t)(NOTIFY_AT - SET_EXE_NOTIFY_BL);

    check(probe_layout((uintptr_t)code, (uintptr_t)code, sizeof(code)) == 1,
          "SetShortcutExe gives up the table layout");
    check(g_layout.root == 0x38 && g_layout.nodes == 0x50 && g_layout.stride == 32,
          "the tree root, node array and stride come from the walk");
    check(g_layout.key == 0x10 && g_layout.value == 0x18,
          "a node keys on the appid and points at the shortcut");
    check(g_layout.exe == 0x10 && g_layout.remote == 0x68,
          "the exe string and the remote id come from the setter and its notify");

    layout_t kept = g_layout;
    code[SET_EXE_NOTIFY_BL] = 0xD503201Fu;
    check(probe_layout((uintptr_t)code, (uintptr_t)code, sizeof(code)) == 0,
          "a setter that never notifies is refused");
    check(memcmp(&g_layout, &kept, sizeof(kept)) == 0, "a refused walk keeps the last layout");
    check(probe_layout(0, 0, 0) == 0, "an unresolved setter is refused");
    code[SET_EXE_NOTIFY_BL] = 0x94000000u | (uint32_t)(NOTIFY_AT - SET_EXE_NOTIFY_BL);
    check(probe_layout((uintptr_t)code, (uintptr_t)code, NOTIFY_AT * 4) == 0,
          "a notify outside the text section is refused");

    const uint32_t *call = &GET_WILDCARD_MAPPING[WILDCARD_LOOKUP_BL];
    check(np_compat_probe_windows_only_off((uintptr_t)GET_WILDCARD_MAPPING,
                                           bl_dest(call)) == 1,
          "the lookup call in GetWildcardMapping gives up its table");
    check(g_windows_only_off == 0x698, "the table is the call's first argument");

    g_windows_only_off = 0;
    check(np_compat_probe_windows_only_off((uintptr_t)GET_WILDCARD_MAPPING,
                                           bl_dest(call) + 4) == 0,
          "a lookup GetWildcardMapping never calls is refused");
    check(g_windows_only_off == 0, "a refused probe leaves no table");
}

#define TEST_USER_SIZE       0x10000
#define TEST_SHORTCUTS_OFF   0x5CC8
#define TEST_GATE_OFF        0x698
#define TEST_MANAGER_SIZE    0x800

typedef struct {
    uint8_t *mgr;
    uint8_t *user;
    uint8_t  nodes[3][32];
    uint8_t *shortcut[3];
} shortcut_world_t;

static const uint32_t world_appid[3] = { 0x80000002u, 0x80000001u, 0x80000003u };

static void put_node(shortcut_world_t *w, int i, int32_t left, int32_t right) {
    memcpy(w->nodes[i] + NODE_LEFT_OFF, &left, sizeof(left));
    memcpy(w->nodes[i] + NODE_RIGHT_OFF, &right, sizeof(right));
    memcpy(w->nodes[i] + 0x10, &world_appid[i], sizeof(uint32_t));
    memcpy(w->nodes[i] + 0x18, &w->shortcut[i], sizeof(uint8_t *));
}

static void set_exe(shortcut_world_t *w, int i, const char *exe) {
    memcpy(w->shortcut[i] + 0x10, &exe, sizeof(exe));
}

static void build_world(shortcut_world_t *w) {
    w->mgr  = calloc(1, TEST_MANAGER_SIZE);
    w->user = calloc(1, TEST_USER_SIZE);
    memcpy(w->mgr + COMPAT_MANAGER_USER_OFF, &w->user, sizeof(w->user));

    uint8_t *shortcuts = w->user + TEST_SHORTCUTS_OFF;
    memcpy(shortcuts, &g_vptr, sizeof(g_vptr));
    int32_t root = 0;
    memcpy(shortcuts + 0x38, &root, sizeof(root));
    uint8_t *nodes = &w->nodes[0][0];
    memcpy(shortcuts + 0x50, &nodes, sizeof(nodes));

    for (int i = 0; i < 3; i++) w->shortcut[i] = calloc(1, 0x80);
    put_node(w, 0, 1, 2);
    put_node(w, 1, NODE_NONE, NODE_NONE);
    put_node(w, 2, NODE_NONE, NODE_NONE);
}

static void free_world(shortcut_world_t *w) {
    for (int i = 0; i < 3; i++) free(w->shortcut[i]);
    free(w->user);
    free(w->mgr);
}

static void shortcut_exe_cases(void) {
    static const char vptr_target = 0;
    g_vptr = (uintptr_t)&vptr_target;
    atomic_store(&g_shortcuts_off, 0);
    atomic_store(&g_scan_missed, 0);

    shortcut_world_t w = {0};
    build_world(&w);

    set_exe(&w, 0, "\"C:\\Games\\Game.EXE\"");
    set_exe(&w, 1, "/Applications/Game/run.exe");
    set_exe(&w, 2, "\"/Applications/Game.app\"");

    check(np_usershortcuts_runs_exe(w.user, world_appid[0]), "a quoted browsed exe takes the default");
    check(atomic_load(&g_shortcuts_off) == TEST_SHORTCUTS_OFF,
          "the table is found inside CUser by its vptr");
    check(np_usershortcuts_runs_exe(w.user, world_appid[1]), "a typed unquoted exe takes the default");
    check(!np_usershortcuts_runs_exe(w.user, world_appid[2]), "a Mac app is left alone");
    check(!np_usershortcuts_runs_exe(w.user, 0x80000004u), "an appid with no shortcut is left alone");
    check(!np_usershortcuts_runs_exe(w.user, 0x00000002u), "a Steam appid is never a shortcut");
    check(!np_usershortcuts_runs_exe(NULL, world_appid[0]), "no user answers no");

    set_exe(&w, 2, "C:\\Games\\setup.Exe");
    check(np_usershortcuts_runs_exe(w.user, world_appid[2]), "the extension matches in any case");
    set_exe(&w, 2, "C:\\Games\\launch.exe.bat");
    check(!np_usershortcuts_runs_exe(w.user, world_appid[2]), "only the last extension counts");
    set_exe(&w, 2, "C:\\Games.exe\\launcher");
    check(!np_usershortcuts_runs_exe(w.user, world_appid[2]), "a dot in a folder name is no extension");
    set_exe(&w, 2, "");
    check(!np_usershortcuts_runs_exe(w.user, world_appid[2]), "an empty exe is left alone");
    set_exe(&w, 2, NULL);
    check(!np_usershortcuts_runs_exe(w.user, world_appid[2]), "a shortcut with no exe is left alone");
    set_exe(&w, 2, (const char *)(uintptr_t)0x10);
    check(!np_usershortcuts_runs_exe(w.user, world_appid[2]), "an exe pointer below 4 GB is not read");
    set_exe(&w, 2, &"C:\\Games\\setup.exe"[1]);
    check(np_usershortcuts_runs_exe(w.user, world_appid[2]), "an unaligned exe string is still read");

    put_node(&w, 2, NODE_NONE, 0);
    check(!np_usershortcuts_runs_exe(w.user, 0x80000004u), "a looping tree stops at the depth cap");
    put_node(&w, 2, NODE_NONE, -2);
    check(!np_usershortcuts_runs_exe(w.user, 0x80000004u), "a corrupt node index stops the walk");
    put_node(&w, 2, NODE_NONE, NODE_NONE);

    uint64_t remote = 0x1234;
    memcpy(w.shortcut[1] + 0x68, &remote, sizeof(remote));
    check(!np_usershortcuts_runs_exe(w.user, world_appid[1]), "a remote client's shortcut is left alone");
    remote = 0;
    memcpy(w.shortcut[1] + 0x68, &remote, sizeof(remote));

    check(np_compat_user(w.mgr) == w.user, "the manager hands over its CUser");
    g_windows_only_off = TEST_GATE_OFF;
    check(np_compat_is_windows_only_table(w.mgr, w.mgr + TEST_GATE_OFF),
          "the probed table is the windows-only one");
    check(!np_compat_is_windows_only_table(w.mgr, w.mgr + TEST_GATE_OFF - 0x60),
          "any other table is not");
    check(!np_compat_is_windows_only_table(NULL, w.mgr + TEST_GATE_OFF),
          "no manager has no table");
    g_windows_only_off = 0;
    check(!np_compat_is_windows_only_table(w.mgr, w.mgr),
          "without a probed table nothing matches");

    memset(w.user + TEST_SHORTCUTS_OFF, 0, sizeof(uintptr_t));
    atomic_store(&g_shortcuts_off, 0);
    check(!np_usershortcuts_runs_exe(w.user, world_appid[0]), "a CUser with no table answers no");
    check(atomic_load(&g_scan_missed) == (uintptr_t)w.user, "the failed search is remembered");

    uint8_t *other = calloc(1, TEST_USER_SIZE);
    memcpy(other + TEST_SHORTCUTS_OFF, w.user + TEST_SHORTCUTS_OFF, 0x60);
    memcpy(other + TEST_SHORTCUTS_OFF, &g_vptr, sizeof(g_vptr));
    check(np_usershortcuts_runs_exe(other, world_appid[0]), "a new CUser is searched again");

    int32_t empty = NODE_NONE;
    memcpy(other + TEST_SHORTCUTS_OFF + 0x38, &empty, sizeof(empty));
    check(!np_usershortcuts_runs_exe(other, world_appid[0]), "an empty tree has no shortcuts");
    free(other);

    free_world(&w);
}

int main(int argc, char **argv) {
    unsetenv("XDG_CONFIG_HOME");
    if (argc == 2 && !strcmp(argv[1], "--native-ports")) {
        home_override = "out/nativecheck/home";
        return np_compat_ensure_tool_manifest() != 0;
    }
    concurrent_fallback_cases();
    probe_cases();
    oslist_cases();
    platform_join_cases();
    head_shift_cases();
    unreadable_name_cases();
    enabled_cases();
    getter_cases();
    manager_cases();
    mac_tool_cases();
    registration_cases();
    tool_list_cases();
    adopted_tool_cases();
    native_tool_cases();
    tool_launch_cases();
    app_tool_cases();
    stale_tool_cases();
    installed_fn_cases();
    shortcut_probe_cases();
    shortcut_exe_cases();

    if (failures) {
        printf("==> compat: %d check(s) failed\n", failures);
        return 1;
    }
    printf("==> compat: layout probes hold, the tool array walk is bounded, "
           "installed functions answer\n");
    return 0;
}
