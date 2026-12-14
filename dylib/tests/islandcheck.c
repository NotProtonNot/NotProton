// Island tests. --live checks the stubs of the installed steamclient.dylib.
#include "core/island.h"
#include "core/macho.h"
#include "util/a64.h"
#include "util/log.h"

#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

extern int DobbyCodePatch(void *address, uint8_t *buffer, uint32_t buffer_size);

static int failures;

static void check(int ok, const char *what) {
    printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) failures++;
}

#define NOP 0xD503201Fu
#define BR_X16 0xD61F0200u

static uint32_t adrp(uint32_t rd, uintptr_t pc, uintptr_t to) {
    int64_t imm = (int64_t)(to >> 12) - (int64_t)(pc >> 12);
    return 0x90000000u | ((uint32_t)(imm & 3) << 29) | ((uint32_t)((imm >> 2) & 0x7FFFF) << 5) | rd;
}
static uint32_t ldr_x(uint32_t rt, uint32_t rn, uint32_t off) {
    return 0xF9400000u | ((off / 8) << 10) | (rn << 5) | rt;
}
static uint32_t add_imm(uint32_t rd, uint32_t rn, uint32_t imm) {
    return 0x91000000u | (imm << 10) | (rn << 5) | rd;
}
static uint32_t ldr_lit(uint32_t rt, uintptr_t pc, uintptr_t to) {
    return 0x58000000u | ((uint32_t)((((intptr_t)to - (intptr_t)pc) / 4) & 0x7FFFF) << 5) | rt;
}

static void stub_cases(void) {
    static uint32_t s[4];
    uintptr_t pc = (uintptr_t)s;
    uintptr_t up = (pc & ~(uintptr_t)0xFFF) + ((uintptr_t)0x5123 << 12);
    s[0] = adrp(16, pc, up); s[1] = ldr_x(16, 16, 0x18); s[2] = BR_X16;
    check(np_stub_slot(s, pc) == up + 0x18, "a stub loading a later page gives its slot");
    uintptr_t down = (pc & ~(uintptr_t)0xFFF) - ((uintptr_t)0x777 << 12);
    s[0] = adrp(16, pc, down); s[1] = ldr_x(16, 16, 0xFF8);
    check(np_stub_slot(s, pc) == down + 0xFF8, "and one loading an earlier page");
    s[0] = adrp(17, pc, up); s[1] = add_imm(17, 17, 0x18); s[2] = ldr_x(16, 17, 0);
    s[3] = 0xD71F0A11u;  // braa x16, x17
    check(np_stub_slot(s, pc) == 0, "an arm64e auth stub is refused");
    s[0] = adrp(17, pc, up); s[1] = ldr_x(16, 17, 0x18); s[2] = BR_X16;
    check(np_stub_slot(s, pc) == 0, "a stub through another register is refused");
}

static void branch_cases(void) {
    uintptr_t pc = 0x100000000u, got = 0;
    uintptr_t far = pc + ((uintptr_t)1 << 27) - 4, back = pc - ((uintptr_t)1 << 27);
    check(a64_b(pc, a64_enc_b(pc, far), &got) && got == far, "a branch reaches 128 MB less 4 ahead");
    check(a64_b(pc, a64_enc_b(pc, back), &got) && got == back, "and 128 MB back");
}

#define WORDS 256
static _Alignas(16384) uint32_t code[WORDS];
static struct {
    struct mach_header_64 mh;
    struct segment_command_64 seg;
    struct section_64 sect;
} image;

static size_t scan(uintptr_t slot) {
    return np_direct_slot_loads(&image.mh, 0, slot);
}

static void load_cases(void) {
    image.mh.magic = MH_MAGIC_64;
    image.mh.ncmds = 1;
    image.mh.sizeofcmds = sizeof image.seg + sizeof image.sect;
    image.seg.cmd = LC_SEGMENT_64;
    image.seg.cmdsize = sizeof image.seg + sizeof image.sect;
    strcpy(image.seg.segname, "__TEXT");
    image.seg.nsects = 1;
    strcpy(image.sect.segname, "__TEXT");
    strcpy(image.sect.sectname, "__text");
    image.sect.addr = (uintptr_t)code;
    image.sect.size = sizeof code;

    uintptr_t at = (uintptr_t)code, slot = at + 0x8000 + 0x7F8, page = slot & ~(uintptr_t)0xFFF;
    uint32_t lo = (uint32_t)(slot & 0xFFF);
#define RESET() for (int i = 0; i < WORDS; i++) code[i] = NOP
#define PC(i) (at + 4 * (i))
    RESET();
    check(scan(slot) == 0, "no code, no loads");
    code[0] = adrp(8, PC(0), page); code[2] = ldr_x(9, 8, lo);
    check(scan(slot) == 1, "adrp then ldr counts");
    RESET(); code[0] = adrp(8, PC(0), page); code[21] = ldr_x(9, 8, lo);
    check(scan(slot) == 1, "with the adrp hoisted 20 instructions earlier");
    RESET(); code[0] = adrp(8, PC(0), page); code[1] = add_imm(10, 8, lo); code[3] = ldr_x(9, 10, 0);
    check(scan(slot) == 1, "adrp, add, then ldr counts");
    RESET(); code[5] = ldr_lit(9, PC(5), slot);
    check(scan(slot) == 1, "an ldr literal counts");
    RESET(); code[0] = adrp(8, PC(0), page); code[1] = adrp(8, PC(1), page + 0x1000); code[2] = ldr_x(9, 8, lo);
    check(scan(slot) == 0, "not once the register holds another page");
    RESET(); code[0] = adrp(8, PC(0), page); code[1] = ldr_x(9, 11, lo);
    check(scan(slot) == 0, "nor an ldr through another register");
    RESET(); code[0] = adrp(8, PC(0), page); code[1] = ldr_x(9, 8, lo + 8);
    check(scan(slot) == 0, "nor another slot on the page");
    RESET(); code[0] = adrp(8, PC(0), page); code[40] = ldr_x(9, 8, lo);
    check(scan(slot) == 0, "nor an ldr past the window");
    RESET(); code[0] = adrp(8, PC(0), page); code[2] = ldr_x(9, 8, lo); code[9] = ldr_lit(3, PC(9), slot);
    check(scan(slot) == 2, "each load counts once");
#undef PC
#undef RESET
}

static vm_prot_t max_prot(uintptr_t addr, vm_prot_t *cur) {
    mach_vm_address_t at = addr;
    mach_vm_size_t size = 0;
    vm_region_basic_info_data_64_t info;
    mach_msg_type_number_t count = VM_REGION_BASIC_INFO_COUNT_64;
    mach_port_t object = MACH_PORT_NULL;
    if (mach_vm_region(mach_task_self(), &at, &size, VM_REGION_BASIC_INFO_64, (vm_region_info_t)&info,
                       &count, &object) != KERN_SUCCESS || at > addr)
        return 0;
    if (cur) *cur = info.protection;
    return info.max_protection;
}

__attribute__((noinline)) int island_one(void) { return 1; }
__attribute__((noinline)) int island_neighbour(void) { return 3; }
static int island_two(void) { return 2; }
static int (*volatile call_one)(void) = island_one;
static int (*volatile call_neighbour)(void) = island_neighbour;

static pid_t fake_getppid(void) { return 424242; }

static void live_patch_cases(void) {
    uintptr_t site = (uintptr_t)island_one;
    check(np_redirect_code(site, (void *)island_two, "island_one") && call_one() == 2,
          "a redirected function lands in the replacement");
    uintptr_t island = 0;
    vm_prot_t cur = 0;
    check(a64_b(site, *(const uint32_t *)site, &island) && max_prot(island, &cur) == (VM_PROT_READ | VM_PROT_EXECUTE)
          && cur == (VM_PROT_READ | VM_PROT_EXECUTE), "the forwarder page is r-x, and can't be made writable");
    check(max_prot(site, &cur) == (VM_PROT_READ | VM_PROT_EXECUTE) && cur == (VM_PROT_READ | VM_PROT_EXECUTE),
          "the patched page is r-x as it was");
    check(!np_redirect_code(site, (void *)island_two, "again") || call_one() == 2,
          "a second redirect of the same site still works or refuses");

    size_t page = (size_t)getpagesize();
    uintptr_t n = (uintptr_t)island_neighbour;
    if ((n & ~(uintptr_t)(page - 1)) == (site & ~(uintptr_t)(page - 1))) {
        uint32_t seven[2] = { 0x528000E0u, 0xD65F03C0u };  // mov w0,#7 ; ret
        check(DobbyCodePatch((void *)n, (uint8_t *)seven, sizeof seven) == 0 && call_neighbour() == 7
              && call_one() == 2, "Dobby still patches a page the island swapped");
    } else {
        printf("  skip  the two functions landed on different pages\n");
    }

    uint32_t eight[2] = { 0x52800100u, 0xD65F03C0u };  // mov w0,#8 ; ret
    check(np_patch_code(n, eight, 2) && call_neighbour() == 8 && call_one() == 2,
          "a multi-word patch lands and leaves the redirect alone");
    check(max_prot(n, &cur) == (VM_PROT_READ | VM_PROT_EXECUTE) && cur == (VM_PROT_READ | VM_PROT_EXECUTE),
          "and the page is r-x as it was");

    void *two = mmap(NULL, 2 * page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (two != MAP_FAILED && mprotect(two, 2 * page, PROT_READ | PROT_EXEC) == 0) {
        uintptr_t edge = (uintptr_t)two + page - 8;
        uint32_t words[4] = { 0x11111111u, 0x22222222u, 0x33333333u, 0x44444444u };
        check(np_patch_code(edge, words, 4) && !memcmp((const void *)edge, words, sizeof words),
              "a patch across two pages writes both");
    } else {
        printf("  skip  no r-x anonymous pages here\n");
    }
    if (two != MAP_FAILED) munmap(two, 2 * page);

    const struct mach_header_64 *mh = (const struct mach_header_64 *)_dyld_get_image_header(0);
    intptr_t slide = _dyld_get_image_vmaddr_slide(0);
    void *orig = NULL;
    pid_t real = getppid();
    check(np_redirect_import(mh, slide, "getppid", (void *)fake_getppid, &orig, 0) && getppid() == 424242,
          "an import redirect takes every call through the stub");
    check(orig == dlsym(RTLD_DEFAULT, "getppid") && ((pid_t (*)(void))orig)() == real,
          "and hands back what the image was bound to");
}

static int live(const char *path) {
    if (access(path, R_OK) != 0) { printf("==> islandcheck --live: no %s, skipped\n", path); return 0; }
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
    if (!mh) { printf("FAIL %s is not among the loaded images\n", path); return 1; }
    static const struct { const char *sym; int direct_ok; } imports[] = {
        { "_Z28V_ParseShellCommandLinePOSIXPKcR10CUtlVectorI10CUtlString10CUtlMemoryIS2_EEiPS0_", 1 },
        { "_ZN16SteamThreadTools7CThreadD2Ev", 0 },
        { "_ZN16SteamThreadTools7CThread7SetNameEPKc", 1 },
    };
    int bad = 0;
    for (size_t i = 0; i < sizeof imports / sizeof imports[0]; i++) {
        char name[256];
        snprintf(name, sizeof name, "_%s", imports[i].sym);
        uintptr_t stub = np_import_stub_for_symbol(mh, slide, name);
        uintptr_t slot = stub ? np_stub_slot((const uint32_t *)stub, stub) : 0;
        size_t direct = slot ? np_direct_slot_loads(mh, slide, slot) : 0;
        int ok = slot && *(void *const *)slot && (imports[i].direct_ok || !direct);
        printf("  %s  %s: stub 0x%lx, slot 0x%lx, %zu direct load(s)\n", ok ? "ok  " : "FAIL", imports[i].sym,
               (unsigned long)stub, (unsigned long)slot, direct);
        bad += !ok;
    }
    if (bad) { printf("==> islandcheck --live: %d import(s) the installed Steam would leave unhooked\n", bad); return 1; }
    printf("==> islandcheck --live: the installed Steam's stubs take the redirect\n");
    return 0;
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    np_log_level = 0;
    if (argc >= 2 && !strcmp(argv[1], "--live")) {
        char steam[1024];
        const char *home = getenv("HOME");
        snprintf(steam, sizeof steam,
                 "%s/Library/Application Support/Steam/Steam.AppBundle/Steam/Contents/MacOS/steamclient.dylib",
                 home ? home : "");
        return live(argc >= 3 ? argv[2] : steam);
    }
    stub_cases();
    branch_cases();
    load_cases();
    live_patch_cases();
    if (failures) { printf("==> islandcheck: %d failed\n", failures); return 1; }
    printf("==> islandcheck: stubs and loads decode, redirects land, patched pages stay r-x\n");
    return 0;
}
