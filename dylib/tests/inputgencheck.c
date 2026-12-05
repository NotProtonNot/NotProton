// Input generator fix tests. --live uses the installed steamclient.dylib
#include "../hooks/hook_inputgen.c"

#include <dlfcn.h>
#include <libkern/OSCacheControl.h>
#include <mach-o/dyld.h>
#include <mach/mach.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static struct { uintptr_t addr[SITES_MAX * 2]; uint32_t word[SITES_MAX * 2]; int n; } patched;

static int g_really_patch;

int DobbyCodePatch(void *address, uint8_t *buffer, uint32_t buffer_size) {
    if (g_really_patch) {
        uintptr_t page = (uintptr_t)address & ~(uintptr_t)(vm_page_size - 1);
        if (vm_protect(mach_task_self(), page, vm_page_size, 0, VM_PROT_READ | VM_PROT_WRITE | VM_PROT_COPY) != KERN_SUCCESS)
            return -1;
        memcpy(address, buffer, buffer_size);
        vm_protect(mach_task_self(), page, vm_page_size, 0, VM_PROT_READ | VM_PROT_EXECUTE);
        sys_icache_invalidate(address, buffer_size);
        return 0;
    }
    patched.addr[patched.n] = (uintptr_t)address;
    memcpy(&patched.word[patched.n++], buffer, buffer_size);
    return 0;
}

static int failures, cases;

static void ok(const char *label, long got, long want) {
    cases++;
    if (got == want) return;
    failures++;
    printf("FAIL %s: want %ld, got %ld\n", label, want, got);
}

// Words from Steam's CInputGenerator setters, the prelude of the third one and the start of the destructor.
// Each is followed by a return so the scan has an end.
static const uint32_t setter[] = {
    0xD10103FF, 0xA90157F6, 0xA9024FF4, 0xA9037BFD, 0x9100C3FD, 0xAA0203F3, 0xAA0103F4, 0xD00084A8,
    0xF9431909, 0xD00084B5, 0xEB00013F, 0x540001E0, 0xF9031900, 0xD00084A8, 0x9118E508, RET};
static const uint32_t axis[] = {
    0xD10143FF, 0xA90257F6, 0xA9034FF4, 0xA9047BFD, 0x910103FD, 0xAA0203F4, 0xAA0103F5, 0xAA0003F3,
    0xD00084A8, 0xF9431909, 0xEB00013F, 0x54000200, 0xF9031913, 0xD00084A8, 0x9118E508, RET};
static const uint32_t dtor[] = {
    0xA9BE4FF4, 0xA9017BFD, 0x910043FD, 0xAA0003F3, 0xB0007DA8, 0x91006108, 0xF9000008, 0xD00084A8,
    0xF9431909, 0xEB00013F, 0x54000201, 0xF903191F, 0xD00084A8, RET};

#define CBNZ_X9(beq) (0xB5000009u | ((beq) & 0x00FFFFE0u))

static void synthetic(void) {
    np_site_t site;
    uintptr_t pc = 0x7e8784;
    ok("setter has the check", find_owner_check(setter, pc, 0, &site), 1);
    ok("it is the B.EQ", site.at, 11);
    ok("compared register", site.reg, 9);
    ok("owner pointer, where Steam keeps it", (long)site.owner, 0x187e630);

    ok("axis setter has it, the value is a copy of this", find_owner_check(axis, 0x7e85e4, 0, &site), 1);
    ok("destructor's B.NE is not a setter's check", find_owner_check(dtor, 0x7e825c, 0, &site), 0);
    ok("it is the destructor's release", find_owner_check(dtor, 0x7e825c, 1, &site), 1);
    ok("at the B.NE", site.at, 10);
    ok("with the same owner pointer", (long)site.owner, 0x187e630);
    ok("a setter is not a release", find_owner_check(setter, pc, 1, &site), 0);
    ok("a setter's store isn't the owner", writes_owner(axis, 0x7e85e4, 0x187e630), 1);
    ok("or another address", writes_owner(axis, 0x7e85e4, 0x187e638), 0);

    uint32_t no_store[sizeof setter / 4];
    memcpy(no_store, setter, sizeof setter);
    no_store[12] = 0xF9031D00;  // a different offset
    ok("a store somewhere else", find_owner_check(no_store, pc, 0, &site), 0);
    memcpy(no_store, setter, sizeof setter);
    no_store[7] = 0xD503201F;  // no ADRP for the base
    ok("a base that isn't an ADRP", find_owner_check(no_store, pc, 0, &site), 0);

    ok("one branch becomes CBNZ", beq_to_cbnz(setter[11], 9), (long)CBNZ_X9(setter[11]));
    ok("with the same target", (long)(beq_to_cbnz(setter[11], 9) & 0x00FFFFE0u), (long)(setter[11] & 0x00FFFFE0u));
    ok("encoded as cbnz x9", (long)beq_to_cbnz(0x540001E0, 9), 0xB50001E9);
}

static uint32_t adrp_x8(const void *at, uintptr_t target_page) {
    int64_t imm = ((int64_t)target_page - (int64_t)((uintptr_t)at & ~(uintptr_t)0xFFF)) >> 12;
    return 0x90000008u | (uint32_t)(imm & 3) << 29 | (uint32_t)((imm >> 2) & 0x7FFFF) << 5;
}

static void plan_two(void) {
    static uint32_t code[4][16];
    uintptr_t text = (uintptr_t)code;
    uintptr_t page = ((uintptr_t)code & ~(uintptr_t)0xFFF) + 0x10000;
    memcpy(code[0], setter, sizeof setter);
    memcpy(code[1], axis, sizeof axis);
    memcpy(code[2], dtor, sizeof dtor);
    code[0][7] = adrp_x8(&code[0][7], page);
    code[1][8] = adrp_x8(&code[1][8], page);
    code[2][7] = adrp_x8(&code[2][7], page);
    uintptr_t vt[] = {(uintptr_t)code[2], (uintptr_t)code[0], (uintptr_t)code[1], 0};
    np_plan_t plan;
    ok("the two setters and the destructor are planned", plan_patches(vt, text, sizeof code, &plan), 3);
    ok("two of them setters", plan.setters, 2);
    ok("one destructor", plan.dtors, 1);
    ok("nothing else writes the owner", plan.missed, 0);
    ok("at their B.EQ", (long)(plan.addr[0] - (uintptr_t)code[0]), 44);
    ok("and the second", (long)(plan.addr[1] - (uintptr_t)code[1]), 44);
    ok("the destructor's B.NE", (long)(plan.addr[2] - (uintptr_t)code[2]), 40);
    ok("is removed", plan.word[2], NOP);
    ok("the owner is the same for both", (long)plan.owner, (long)(page + 0x630));
    ok("as a CBNZ x9", plan.word[0] & 0xFF00001F, 0xB5000009);

    code[3][1] = RET;
    code[3][0] = 0x14000000u | (uint32_t)(((int64_t)((uintptr_t)code[2] - (uintptr_t)code[3]) / 4) & 0x3FFFFFF);
    uintptr_t jumps[] = {(uintptr_t)code[3], (uintptr_t)code[0], (uintptr_t)code[1], 0};
    ok("a slot that jumps to the destructor reaches it", plan_patches(jumps, text, sizeof code, &plan), 3);
    ok("and its B.NE is the one patched", (long)(plan.addr[2] - (uintptr_t)code[2]), 40);

    uintptr_t twice[] = {(uintptr_t)code[2], (uintptr_t)code[0], (uintptr_t)code[0], (uintptr_t)code[2], 0};
    ok("a function in two slots counts once", plan_patches(twice, text, sizeof code, &plan), 2);

    uintptr_t no_setter[] = {(uintptr_t)code[2], 0};
    ok("a destructor alone is not a reason to patch", plan_patches(no_setter, text, sizeof code, &plan), 0);

    code[1][8] = adrp_x8(&code[1][8], page + 0x1000);
    ok("setters that keep the owner in two places are left alone", plan_patches(vt, text, sizeof code, &plan), 0);

    code[1][8] = adrp_x8(&code[1][8], page);
    code[1][10] = NOP;
    ok("a setter without the compare is skipped", plan_patches(vt, text, sizeof code, &plan), 2);
    ok("but noticed, it still writes the owner", plan.missed, 1);
}

typedef void (*setter_fn)(void *self, int what, int value);
#define VT_AXIS 16

// What two controllers do to each other's reports, with Steam's own setters on two stand-in instances.
// Report layout: 00 14, buttons (2), LT, RT, LX, LY, RX, RY (int16 LE).
static const uint8_t *report(uintptr_t owner, int slot) { return (const uint8_t *)(owner + 8 + 0x14 * (uintptr_t)slot); }
static int axis_of(const uint8_t *r, int off) { return (int16_t)(r[off] | r[off + 1] << 8); }

static int two_controllers(uintptr_t vptr, uintptr_t owner) {
    setter_fn axis = (setter_fn)((const uintptr_t *)vptr)[VT_AXIS];
    uintptr_t *a = calloc(1, 0x80), *b = calloc(1, 0x80);
    a[0] = b[0] = vptr;
    ((uint32_t *)a)[2] = 0;
    ((uint32_t *)b)[2] = 1;
    axis(a, 3, 20000);  // controller A pushes its left stick up: LY = -20000
    axis(b, 2, 5000);   // controller B moves its left stick sideways in the same tick
    axis(a, 2, 3000);   // and A's LX changes, which sends A's report again
    int ly = axis_of(report(owner, 0), 8), a_lx = axis_of(report(owner, 0), 6), b_lx = axis_of(report(owner, 1), 6);
    free(a);
    free(b);
    ok("A keeps its LY while B reports", ly, -20000);
    ok("A's LX", a_lx, 3000);
    ok("B keeps its LX while A reports", b_lx, 5000);
    return failures;
}

typedef void (*dtor_fn)(void *self);

// A controller goes away while another one owns the table, and a new one takes its slot.
// The instance counter before the owner pointer is set high so the destructor doesn't tear everything down.
static int departing(uintptr_t vptr, uintptr_t owner, int dtor_patched) {
    setter_fn axis = (setter_fn)((const uintptr_t *)vptr)[VT_AXIS];
    dtor_fn dtor = (dtor_fn)((const uintptr_t *)vptr)[0];
    int *count = (int *)(owner - 8);
    uintptr_t *a = calloc(1, 0x80), *b = calloc(1, 0x80), *b2 = calloc(1, 0x80);
    a[0] = b[0] = b2[0] = vptr;
    ((uint32_t *)a)[2] = 2;
    ((uint32_t *)b)[2] = 3;
    ((uint32_t *)b2)[2] = 3;
    *(uintptr_t *)owner = (uintptr_t)a;
    *count = 5;
    axis(b, 2, 5000);   // B's left stick is held sideways
    dtor(b);            // B disconnects while A owns the table
    ok("the destructor ran", *count, 4);
    axis(b2, 3, 1000);  // another controller takes B's slot and moves its LY
    int lx = axis_of(report(owner, 3), 6), ly = axis_of(report(owner, 3), 8);
    *(uintptr_t *)owner = 0;
    free(a);
    free(b);
    free(b2);
    ok("the new controller's own movement", ly, -1000);
    ok(dtor_patched ? "nothing is left of the one that went away" : "the one that went away is still held",
       lx, dtor_patched ? 0 : 5000);
    return failures;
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
    uintptr_t text = 0;
    size_t text_sz = 0;
    if (!mh || np_find_segment(mh, slide, "__TEXT", &text, &text_sz) != 0) {
        printf("FAIL %s has no __TEXT\n", path);
        return 1;
    }
    uintptr_t vptr = np_rtti_vptr(mh, slide, text, text_sz, INPUTGEN_TYPE);
    np_plan_t plan;
    if (!vptr || !plan_patches((const uintptr_t *)vptr, text, text_sz, &plan)) {
        printf("FAIL the installed Steam has no CInputGenerator owner check the fix can patch\n");
        return 1;
    }
    for (int i = 0; i < plan.setters; i++) {
        uint32_t was = *(const uint32_t *)plan.addr[i];
        if (!BEQ(was) || (plan.word[i] & 0xFF00001F) != 0xB5000009) {
            printf("FAIL site %p is not a B.EQ turned into CBNZ x9\n", (void *)plan.addr[i]);
            return 1;
        }
    }
    for (int i = plan.setters; i < plan.count; i++) {
        if (!BNE(*(const uint32_t *)plan.addr[i]) || plan.word[i] != NOP) {
            printf("FAIL site %p is not a B.NE turned into a NOP\n", (void *)plan.addr[i]);
            return 1;
        }
    }
    printf("==> inputgencheck --live: the installed Steam has %d setters and %d destructor to patch, the owner pointer is at %p\n",
           plan.setters, plan.dtors, (void *)plan.owner);
    if (plan.dtors != 1 || plan.missed) {
        printf("FAIL %d destructors, %d other writers of the owner pointer\n", plan.dtors, plan.missed);
        return 1;
    }
    g_really_patch = 1;
    np_plan_t setters = plan;
    setters.count = plan.setters;
    if (!apply(&setters, 0)) { printf("FAIL cannot patch the installed Steam in this process\n"); return 1; }
    if (two_controllers(vptr, plan.owner)) return 1;
    printf("==> inputgencheck --live: two controllers' reports no longer wipe each other\n");
    if (departing(vptr, plan.owner, 0)) return 1;
    if (!apply(&plan, plan.setters)) { printf("FAIL cannot patch the destructor\n"); return 1; }
    if (departing(vptr, plan.owner, 1)) return 1;
    printf("==> inputgencheck --live: a controller that goes away leaves nothing in its slot\n");
    return plan.setters >= 2 ? 0 : 1;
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
    synthetic();
    plan_two();
    printf("==> inputgencheck: %d cases, %d failed\n", cases, failures);
    return failures ? 1 : 0;
}
