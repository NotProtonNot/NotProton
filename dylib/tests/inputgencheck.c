#define np_patch_code test_patch_code
#include "../hooks/hook_inputgen.c"
#undef np_patch_code

#include <dlfcn.h>
#include <libkern/OSCacheControl.h>
#include <mach-o/dyld.h>
#include <mach/mach.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

static int g_really_patch;
static int g_fail_at = -1;
static int g_writes;

int np_patch_code(uintptr_t at, const uint32_t *words, size_t n);

int test_patch_code(uintptr_t at, const uint32_t *words, size_t n) {
    if (g_writes++ == g_fail_at) return 0;
    if (g_really_patch) return np_patch_code(at, words, n);
    memcpy((void *)at, words, 4 * n);
    return 1;
}

static int failures, cases;

static void ok(const char *label, long got, long want) {
    cases++;
    if (got == want) return;
    failures++;
    printf("FAIL %s: want %ld, got %ld\n", label, want, got);
}

static const uint32_t kSetter[] = {
    0xD10143FF, 0xA90257F6, 0xA9034FF4, 0xA9047BFD, 0x910103FD, 0xAA0203F4, 0xAA0103F5, 0xAA0003F3,
    0xD00084A8, 0xF9431909, 0xEB00013F, 0x54000200, 0xF9031913, 0xD00084A8, 0x9118E508, 0x52800209,
    0x5280028A, 0xF81FF11F, 0xF800711F, 0xB800F11F, 0x3801450A, 0xF1000529, 0x54FFFF61, 0xD00084A8,
    0xF903C11F, 0xD00084A8, 0xB907791F, 0xF9400268, 0xF9409D08, 0xAA1303E0, 0x52800021, 0x52800002,
    0xD63F0100, 0xB9400A68, 0x52800289, 0xD00084AA, 0x9118E14A, 0x9BA92908, RET};
static const uint32_t kDtor[] = {
    0xA9BE4FF4, 0xA9017BFD, 0x910043FD, 0xAA0003F3, 0xB0007DA8, 0x91006108, 0xF9000008, 0xD00084A8,
    0xF9431909, 0xEB00013F, 0x54000201, 0xF903191F, 0xD00084A8, 0x9118E508, 0x52800209, 0x5280028A,
    0xF81FF11F, 0xF800711F, 0xB800F11F, 0x3801450A, 0xF1000529, 0x54FFFF61, 0xD00084A8, 0xF903C11F,
    0xD00084A8, 0xB907791F, 0xD00084A0, 0x91176000, 0x942CC144, 0xD00084B4, 0xB9462A88, 0x71000508,
    0xB9062A88, 0x540000CC, 0x52800000, 0x940DAE71, 0x52800000, 0x940DAE40, 0xB9062A9F, 0xD00084A0,
    0x91176000, 0x942CC13D, 0xAA1303E0, 0xA9417BFD, 0xA8C24FF4, RET};

#define FN_WORDS 64
enum { F_SETTER, F_SETTER2, F_DTOR, F_JUMP, F_OTHER, F_COUNT };
static _Alignas(4096) uint32_t text[F_COUNT][FN_WORDS];
static uintptr_t g_page;
#define SETTER_BEQ 11
#define DTOR_LDR   8

static void place(int f, const uint32_t *words, size_t n) {
    memset(text[f], 0, sizeof text[f]);
    memcpy(text[f], words, n);
    for (size_t i = 0; i < n / 4; i++)
        if (ADRP(text[f][i])) text[f][i] = enc_adrp(rd(text[f][i]), (uintptr_t)&text[f][i], g_page);
}

static void build_text(void) {
    g_page = ((uintptr_t)text & ~(uintptr_t)0xFFF) + 0x100000;
    place(F_SETTER, kSetter, sizeof kSetter);
    place(F_SETTER2, kSetter, sizeof kSetter);
    place(F_DTOR, kDtor, sizeof kDtor);
    memset(text[F_JUMP], 0, sizeof text[F_JUMP]);
    text[F_JUMP][0] = 0x14000000u | (uint32_t)(((int64_t)((uintptr_t)text[F_DTOR] - (uintptr_t)text[F_JUMP]) / 4) & 0x3FFFFFF);
    text[F_JUMP][1] = RET;
    memset(text[F_OTHER], 0, sizeof text[F_OTHER]);
    text[F_OTHER][0] = RET;
}

static int plan_of(np_plan_t *plan) {
    uintptr_t vt[] = {(uintptr_t)text[F_JUMP], (uintptr_t)text[F_SETTER], (uintptr_t)text[F_SETTER2],
                      (uintptr_t)text[F_SETTER], 0};
    return plan_patches(vt, (uintptr_t)text, sizeof text, plan);
}

static void encodings(void) {
    ok("adrp is encoded the way Steam's is", enc_adrp(8, 0x7e8368, 0x187e000), 0xD00084A8);
    ok("for another register too", enc_adrp(10, 0x7e83d4, 0x187e000), 0xD00084AA);
    ok("one branch becomes CBNZ", beq_to_cbnz(0x540001E0, 9), 0xB50001E9);
}

static void shapes(void) {
    np_site_t site;
    np_wipe_t w;
    uintptr_t s = (uintptr_t)text[F_SETTER], d = (uintptr_t)text[F_DTOR];
    ok("setter has the check", find_owner_check(text[F_SETTER], s, 0, &site), 1);
    ok("it is the B.EQ", site.at, SETTER_BEQ);
    ok("compared with this", site.self, 0);
    ok("owner pointer", (long)site.owner, (long)(g_page + 0x630));
    ok("a setter is not a release", find_owner_check(text[F_SETTER], s, 1, &site), 0);
    ok("its loop empties the reports", find_wipe(text[F_SETTER], s, SETTER_BEQ + 2, &w), 1);
    ok("16 of them", w.count, 16);
    ok("starting at the table", (long)w.table, (long)(g_page + 0x638));
    ok("with the size byte second", w.size_at, 1);
    ok("set to 20", w.value, 20);
    uintptr_t table;
    uint32_t slot_at;
    ok("it finds its own report", find_lookup(text[F_SETTER], s, w.end, 0, &table, &slot_at), 1);
    ok("in the same table", (long)table, (long)(g_page + 0x638));
    ok("by the slot at this+8", slot_at, 8);
    ok("destructor has the release", find_owner_check(text[F_DTOR], d, 1, &site), 1);
    ok("its LDR", site.ldr, DTOR_LDR);
    text[F_SETTER][10] = 0xEB09001F;  // cmp x0, x9
    ok("a setter comparing the other way round", find_owner_check(text[F_SETTER], s, 0, &site), 1);
    ok("still compared with this", site.self, 0);
    ok("and still holding the owner in x9", site.reg, 9);
    np_plan_t plan;
    text[F_SETTER2][10] = 0xEB09001F;
    ok("is planned", plan_of(&plan), 1);
    text[F_SETTER][10] = 0xEB1F013F;  // cmp x9, xzr
    ok("a compare with zero is not the owner check", find_owner_check(text[F_SETTER], s, 0, &site), 0);
    build_text();
}

static void planned(void) {
    np_plan_t plan;
    ok("Steam as built is planned", plan_of(&plan), 1);
    ok("two setters, the repeated slot once", plan.setters, 2);
    ok("one destructor, reached through the jump", plan.dtors, 1);
    ok("at its B.EQ", (long)(plan.addr[0] - (uintptr_t)text[F_SETTER]), SETTER_BEQ * 4);
    ok("as a CBNZ x9", plan.word[0] & 0xFF00001F, 0xB5000009);
    const np_region_t *r = &plan.dtor[0];
    ok("the destructor from its LDR", (long)(r->addr - (uintptr_t)text[F_DTOR]), DTOR_LDR * 4);
    ok("up to where it empties the mouse and keyboard", r->n, 14);
    static const uint32_t want[] = {
        0xB9400809,  // ldr w9, [x0, #8]
        0x71003D3F,  // cmp w9, #15
        0x54000188,  // b.hi +12
        0,           // adrp x8, table
        0x9118E108,  // add x8, x8, #0x638
        0x5280028A,  // mov w10, #20
        0x9BAA2128,  // umaddl x8, w9, w10, x8
        0xA9007D1F,  // stp xzr, xzr, [x8]
        0xB900111F,  // str wzr, [x8, #16]
        0x5280028A,  // mov w10, #20
        0x3900050A,  // strb w10, [x8, #1]
        NOP, NOP, NOP};
    for (int i = 0; i < 14; i++)
        if (i != 3) ok("destructor word", r->now[i], want[i]);
    ok("adrp of the table", (long)adrp_page(r->addr + 12, r->now[3]), (long)g_page);
    ok("the old words are kept", r->was[0], text[F_DTOR][DTOR_LDR]);
}

static void refused(const char *label, const char *why) {
    np_plan_t plan;
    ok(label, plan_of(&plan), 0);
    if (!plan.why || strcmp(plan.why, why)) {
        failures++;
        printf("FAIL %s: refused for \"%s\", want \"%s\"\n", label, plan.why ? plan.why : "(nothing)", why);
    }
    build_text();
}

static void refusals(void) {
    text[F_DTOR][14] = 0x52800229;  // 17 reports
    refused("a destructor emptying a different number of reports", "the destructor is not the shape this was written for");
    text[F_DTOR][19] = 0x3801850A;  // 24 bytes a report
    refused("a report that isn't 20 bytes", "the destructor is not the shape this was written for");
    text[F_DTOR][23] = 0xF903C101;  // stores x1, not zero
    refused("a destructor doing more after the loop", "the destructor does more than empty the reports");
    text[F_DTOR][9] = 0xEB01013F;   // cmp x9, x1
    text[F_DTOR][11] = 0xD503201F;
    refused("a destructor without the release", "no destructor with the owner check");
    text[F_SETTER][36] = 0x9118F14A;  // add x10, x10, #0x63c
    text[F_SETTER2][36] = 0x9118F14A;
    refused("a report somewhere other than the table", "a pad's report is not in the table the setters empty");
    text[F_SETTER2][33] = 0xB9400E68;  // ldr w8, [x19, #12]
    refused("setters reading the slot from two places", "setters disagree on where a pad's report is");
    text[F_SETTER2][8] = enc_adrp(8, (uintptr_t)&text[F_SETTER2][8], g_page + 0x1000);
    refused("setters with the owner in two places", "setters disagree on where the owner is");
    text[F_OTHER][0] = enc_adrp(8, (uintptr_t)&text[F_OTHER][0], g_page);
    text[F_OTHER][1] = 0xF9431901;  // ldr x1, [x8, #0x630]
    text[F_OTHER][2] = RET;
    refused("something outside the vtable reading the owner", "something else in Steam uses the owner");
    text[F_OTHER][0] = enc_adrp(8, (uintptr_t)&text[F_OTHER][0], g_page);
    text[F_OTHER][1] = 0x9118C100;  // add x0, x8, #0x630
    text[F_OTHER][2] = RET;
    refused("or taking its address", "something else in Steam uses the owner");
    text[F_OTHER][0] = enc_adrp(8, (uintptr_t)&text[F_OTHER][0], g_page);
    text[F_OTHER][1] = 0xF9431D01;  // ldr x1, [x8, #0x638]
    text[F_OTHER][2] = RET;
    np_plan_t plan;
    ok("a neighbour of the owner is fine", plan_of(&plan), 1);
    build_text();
}

static void rollback(void) {
    np_plan_t plan;
    uint32_t before[F_COUNT][FN_WORDS];
    for (int at = 0; at < 3; at++) {
        build_text();
        memcpy(before, text, sizeof text);
        plan_of(&plan);
        g_writes = 0;
        g_fail_at = at;
        ok("a failed write fails the patch", apply(&plan), 0);
        ok("and leaves Steam as it was", memcmp(before, text, sizeof text), 0);
    }
    g_fail_at = -1;
    build_text();
    plan_of(&plan);
    ok("otherwise it's applied", apply(&plan), 1);
    ok("setter patched", text[F_SETTER][SETTER_BEQ] & 0xFF00001F, 0xB5000009);
    ok("destructor patched", text[F_DTOR][DTOR_LDR], 0xB9400809);
    build_text();
}

typedef void (*setter_fn)(void *self, int what, int value);
typedef void (*dtor_fn)(void *self);
#define VT_AXIS 16
enum { LT = 0, RT = 1, LX = 2, LY = 3 };

// A report: 00 14, buttons (2), LT, RT, LX, LY, RX, RY (int16 LE).
typedef struct { uintptr_t vptr, owner, table; setter_fn axis; dtor_fn dtor; int *count; } live_t;
static const uint8_t *report(const live_t *l, int slot) { return (const uint8_t *)(l->table + 20 * (uintptr_t)slot); }
static int i16(const uint8_t *r, int off) { return (int16_t)(r[off] | r[off + 1] << 8); }

static uintptr_t *pad(const live_t *l, uint32_t slot) {
    uintptr_t *p = calloc(1, 0x80);
    p[0] = l->vptr;
    ((uint32_t *)p)[2] = slot;
    return p;
}

static void two_controllers(const live_t *l) {
    uintptr_t *a = pad(l, 0), *b = pad(l, 1);
    l->axis(a, LY, 3000);
    l->axis(b, LX, 5000);
    l->axis(a, LX, 2000);
    ok("A keeps its LY while B reports", i16(report(l, 0), 8), -3000);
    ok("A's LX", i16(report(l, 0), 6), 2000);
    ok("B keeps its LX while A reports", i16(report(l, 1), 6), 5000);
    free(a);
    free(b);
}

// High enough that no dtor here hits 0 and tears down Valve's virtual devices.
static void departing(const live_t *l) {
    uintptr_t *a = pad(l, 2), *b = pad(l, 3);
    *l->count = 5;
    l->axis(a, LT, 50);
    l->axis(b, LX, 5000);
    l->dtor(b);
    ok("the destructor ran", *l->count, 4);
    ok("B's report is empty", i16(report(l, 3), 6), 0);
    ok("with its size byte", report(l, 3)[1], 20);
    l->axis(a, LY, 1000);
    ok("A still holds its trigger after B goes", report(l, 2)[4], 50);
    ok("and moves its stick", i16(report(l, 2), 8), -1000);
    uintptr_t *b2 = pad(l, 3);
    l->axis(b2, LY, 1000);
    ok("a new pad in B's slot has only its own movement", i16(report(l, 3), 8), -1000);
    ok("nothing of B's", i16(report(l, 3), 6), 0);

    uint8_t table[16 * 20];
    memcpy(table, report(l, 0), sizeof table);
    uintptr_t *odd = pad(l, 40);
    l->dtor(odd);
    ok("a pad with a slot past the table touches nothing", memcmp(table, report(l, 0), sizeof table), 0);
    free(a);
    free(b);
    free(b2);
    free(odd);
}

static int live(const char *path) {
    if (access(path, R_OK) != 0) { printf("==> inputgencheck --live: no %s, skipped\n", path); return 0; }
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
    uintptr_t text_at = 0;
    size_t text_sz = 0;
    if (!mh || np_find_segment(mh, slide, "__TEXT", &text_at, &text_sz) != 0) {
        printf("FAIL %s has no __TEXT\n", path);
        return 1;
    }
    uintptr_t vptr = np_rtti_vptr(mh, slide, text_at, text_sz, INPUTGEN_TYPE);
    if (!vptr) { printf("FAIL no %s vtable\n", INPUTGEN_TYPE); return 1; }
    static np_plan_t plan;
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    int planned = plan_patches((const uintptr_t *)vptr, text_at, text_sz, &plan);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    if (!planned) { printf("FAIL the installed Steam is refused: %s\n", plan.why); return 1; }
    printf("==> inputgencheck --live: %d setters and %d destructor, owner at %p, planned in %.1f ms over %zu KB of code\n",
           plan.setters, plan.dtors, (void *)plan.owner,
           (double)(t1.tv_sec - t0.tv_sec) * 1e3 + (double)(t1.tv_nsec - t0.tv_nsec) / 1e6, text_sz / 1024);
    for (int i = 0; i < plan.setters; i++)
        ok("each setter site is a B.EQ", BEQ(*(const uint32_t *)plan.addr[i]), 1);
    g_really_patch = 1;
    if (!apply(&plan)) { printf("FAIL cannot patch the installed Steam in this process\n"); return 1; }
    const np_region_t *r = &plan.dtor[0];
    live_t l = {vptr, plan.owner, adrp_page(r->addr + 12, r->now[3]) + imm12(r->now[4]),
                (setter_fn)((const uintptr_t *)vptr)[VT_AXIS], (dtor_fn)((const uintptr_t *)vptr)[0],
                (int *)(plan.owner - 8)};
    two_controllers(&l);
    departing(&l);
    printf("==> inputgencheck --live: %d cases, %d failed\n", cases, failures);
    return failures ? 1 : 0;
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc >= 2 && !strcmp(argv[1], "--live")) {
        const char *home = getenv("HOME");
        char steam[1024];
        snprintf(steam, sizeof steam, "%s/Library/Application Support/Steam/Steam.AppBundle/Steam/Contents/MacOS/steamclient.dylib",
                 home ? home : "");
        return live(argc >= 3 ? argv[2] : steam);
    }
    build_text();
    encodings();
    shapes();
    planned();
    refusals();
    rollback();
    printf("==> inputgencheck: %d cases, %d failed\n", cases, failures);
    return failures ? 1 : 0;
}
