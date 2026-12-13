#include "island.h"
#include "macho.h"
#include "../util/a64.h"
#include "../util/log.h"

#include <dlfcn.h>
#include <libkern/OSCacheControl.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#if __has_feature(ptrauth_calls)
#include <ptrauth.h>
#endif

#define B_REACH ((intptr_t)1 << 27)
#define LOAD_WINDOW 32
#define RX (VM_PROT_READ | VM_PROT_EXECUTE)

static int in_reach(uintptr_t from, uintptr_t to) {
    intptr_t d = (intptr_t)to - (intptr_t)from;
    return d >= -B_REACH && d < B_REACH && !(d & 3);
}

static int region_at(mach_vm_address_t *at, mach_vm_size_t *size, vm_prot_t *prot) {
    vm_region_basic_info_data_64_t info;
    mach_msg_type_number_t count = VM_REGION_BASIC_INFO_COUNT_64;
    mach_port_t object = MACH_PORT_NULL;
    if (mach_vm_region(mach_task_self(), at, size, VM_REGION_BASIC_INFO_64, (vm_region_info_t)&info,
                       &count, &object) != KERN_SUCCESS)
        return 0;
    if (prot) *prot = info.protection;
    return 1;
}

// First free page a branch at `site` can reach.
static void *map_near(uintptr_t site, size_t size) {
    mach_port_t self = mach_task_self();
    mach_vm_address_t at = site > (uintptr_t)B_REACH ? site - (uintptr_t)B_REACH : 0;
    at = (at + size - 1) & ~(mach_vm_address_t)(size - 1);
    mach_vm_address_t last = site + (uintptr_t)B_REACH - size;
    while (at <= last) {
        mach_vm_address_t next = at;
        mach_vm_size_t next_size = 0;
        int more = region_at(&next, &next_size, NULL);
        mach_vm_address_t end = more ? next : last + size;
        if (end > at && end - at >= size) {
            mach_vm_address_t p = at;
            if (mach_vm_allocate(self, &p, size, VM_FLAGS_FIXED) == KERN_SUCCESS) {
                if (in_reach(site, (uintptr_t)p) && in_reach(site, (uintptr_t)p + size - 4))
                    return (void *)(uintptr_t)p;
                mach_vm_deallocate(self, p, size);
            }
        }
        if (!more) break;
        at = next + next_size;
    }
    return NULL;
}

// Sets both current and max protection to r-x.
static int seal_rx(mach_vm_address_t at, mach_vm_size_t size) {
    mach_port_t self = mach_task_self();
    return mach_vm_protect(self, at, size, TRUE, RX) == KERN_SUCCESS &&
           mach_vm_protect(self, at, size, FALSE, RX) == KERN_SUCCESS;
}

// Patches instructions on one page while the page stays executable.
static int remap_words(uintptr_t site, const uint32_t *words, size_t n) {
    mach_port_t self = mach_task_self();
    mach_vm_size_t size = (mach_vm_size_t)getpagesize();
    mach_vm_address_t base = site & ~(uintptr_t)(size - 1), at = base, copy = 0;
    if (site + 4 * n > base + size) return 0;
    mach_vm_size_t region = 0;
    vm_prot_t prot = 0;
    if (!region_at(&at, &region, &prot) || at > base || prot != RX) return 0;
    if (mach_vm_allocate(self, &copy, size, VM_FLAGS_ANYWHERE) != KERN_SUCCESS) return 0;
    if (mach_vm_copy(self, base, size, copy) != KERN_SUCCESS) {
        mach_vm_deallocate(self, copy, size);
        return 0;
    }
    memcpy((void *)(uintptr_t)(copy + (site - base)), words, 4 * n);
    sys_icache_invalidate((void *)(uintptr_t)copy, (size_t)size);
    vm_prot_t cur = 0, max = 0;
    mach_vm_address_t dst = base;
    int ok = seal_rx(copy, size) &&
             mach_vm_remap(self, &dst, size, 0, VM_FLAGS_FIXED | VM_FLAGS_OVERWRITE, self, copy, FALSE,
                           &cur, &max, VM_INHERIT_COPY) == KERN_SUCCESS &&
             dst == base;
    mach_vm_deallocate(self, copy, size);
    return ok;
}

int np_patch_code(uintptr_t at, const uint32_t *words, size_t n) {
    if (!at || (at & 3) || !words || !n) return 0;
    size_t page = (size_t)getpagesize();
    while (n) {
        size_t fit = (page - (at & (page - 1))) / 4;
        size_t take = n < fit ? n : fit;
        if (!remap_words(at, words, take) || memcmp((const void *)at, words, 4 * take)) return 0;
        sys_icache_invalidate((void *)at, 4 * take);
        at += 4 * take;
        words += take;
        n -= take;
    }
    return 1;
}

int np_redirect_code(uintptr_t site, void *target, const char *what) {
    if (!site || (site & 3) || !target) return 0;
#if __has_feature(ptrauth_calls)
    target = ptrauth_strip(target, ptrauth_key_function_pointer);
#endif
    size_t size = (size_t)getpagesize();
    uint32_t *island = map_near(site, size);
    if (!island) {
        NP_WARN("[island] %s: no free page within branch range of 0x%lx", what, (unsigned long)site);
        return 0;
    }
    island[0] = 0x58000050u;  // ldr x16, #8
    island[1] = 0xD61F0200u;  // br x16
    uint64_t to = (uint64_t)(uintptr_t)target;
    memcpy(&island[2], &to, sizeof to);
    if (!seal_rx((mach_vm_address_t)(uintptr_t)island, size)) {
        NP_WARN("[island] %s: the forwarder page cannot be made executable", what);
        mach_vm_deallocate(mach_task_self(), (mach_vm_address_t)(uintptr_t)island, size);
        return 0;
    }
    sys_icache_invalidate(island, 16);

    uint32_t b = a64_enc_b(site, (uintptr_t)island);
    if (!remap_words(site, &b, 1)) {
        NP_WARN("[island] %s: the instruction at 0x%lx cannot be swapped in", what, (unsigned long)site);
        mach_vm_deallocate(mach_task_self(), (mach_vm_address_t)(uintptr_t)island, size);
        return 0;
    }
    if (*(volatile uint32_t *)site != b) {
        // Kept mapped in case the site still branches to it.
        NP_WARN("[island] %s: 0x%lx reads 0x%x after the swap", what, (unsigned long)site,
                *(volatile uint32_t *)site);
        return 0;
    }
    sys_icache_invalidate((void *)site, sizeof b);
    NP_LOG("[island] %s: 0x%lx goes to 0x%lx through 0x%lx", what, (unsigned long)site,
           (unsigned long)(uintptr_t)target, (unsigned long)(uintptr_t)island);
    return 1;
}

uintptr_t np_stub_slot(const uint32_t *stub, uintptr_t pc) {
    uint32_t rd, rn, rt, off;
    uintptr_t page;
    if (!a64_adrp(pc, stub[0], &rd, &page) || rd != 16) return 0;
    if (!a64_ldr_uimm(stub[1], 1, &rn, &rt, &off) || rn != 16 || rt != 16) return 0;
    if (stub[2] != 0xD61F0200u) return 0;
    return page + off;
}

// Whether an ldr, or an add then ldr, after an adrp at `i` reads the slot.
static int loads_page_slot(const uint32_t *c, size_t i, size_t n, uint32_t base, uint32_t lo) {
    uint32_t via = 32;
    for (size_t k = i + 1; k < n && k <= i + LOAD_WINDOW; k++) {
        uint32_t rd, rn, rt, off, imm;
        uintptr_t page;
        if (a64_ldr_uimm(c[k], 1, &rn, &rt, &off)) {
            if ((rn == base && off == lo) || (rn == via && off == 0)) return 1;
            continue;
        }
        if (a64_add_imm(c[k], &rd, &rn, &imm) && rn == base && imm == lo) via = rd;
        else if (a64_adrp(0, c[k], &rd, &page) && rd == base) return 0;
    }
    return 0;
}

size_t np_direct_slot_loads(const struct mach_header_64 *mh, intptr_t slide, uintptr_t slot) {
    uintptr_t text = 0;
    size_t size = 0;
    if ((slot & 7) || np_find_section(mh, slide, "__TEXT", "__text", &text, &size) != 0) return 0;
    const uint32_t *c = (const uint32_t *)text;
    size_t n = size / 4, found = 0;
    uintptr_t want = slot & ~(uintptr_t)0xFFF;
    uint32_t lo = (uint32_t)(slot & 0xFFF);
    for (size_t i = 0; i < n; i++) {
        uint32_t rd;
        uintptr_t at;
        if (a64_ldr_lit(text + 4 * i, c[i], &rd, &at)) {
            found += at == slot;
            continue;
        }
        if (a64_adrp(text + 4 * i, c[i], &rd, &at) && at == want && loads_page_slot(c, i, n, rd, lo))
            found++;
    }
    return found;
}

static void *strip(void *p) {
#if __has_feature(ptrauth_calls)
    return p ? ptrauth_strip(p, ptrauth_key_function_pointer) : p;
#else
    return p;
#endif
}

int np_redirect_import(const struct mach_header_64 *mh, intptr_t slide, const char *symbol,
                       void *target, void **original, int direct_ok) {
    char name[256];
    snprintf(name, sizeof name, "_%s", symbol);
    uintptr_t stub = np_import_stub_for_symbol(mh, slide, name);
    if (!stub) {
        NP_WARN("[island] %s: no stub for it", symbol);
        return 0;
    }
    uintptr_t slot = np_stub_slot((const uint32_t *)stub, stub);
    if (!slot) {
        NP_WARN("[island] %s: the stub at 0x%lx is not adrp/ldr/br x16", symbol, (unsigned long)stub);
        return 0;
    }
    // dlsym can grab the wrong image's copy.
    void *bound = *(void *const *)slot;
    if (!bound) {
        NP_WARN("[island] %s: the import at 0x%lx is not bound", symbol, (unsigned long)slot);
        return 0;
    }
    void *named = dlsym(RTLD_DEFAULT, symbol);
    if (strip(named) != strip(bound))
        NP_WARN("[island] %s: bound to 0x%lx, dlsym gives 0x%lx, keeping the binding", symbol,
                (unsigned long)(uintptr_t)strip(bound), (unsigned long)(uintptr_t)strip(named));
    size_t direct = np_direct_slot_loads(mh, slide, slot);
    if (direct && !direct_ok) {
        NP_WARN("[island] %s: %zu call(s) load the import themselves and would miss the hook, "
                "leaving it alone", symbol, direct);
        return 0;
    }
    if (direct)
        NP_WARN("[island] %s: %zu call(s) load the import themselves and still reach the original",
                symbol, direct);
    // Must be set before patching or the first call jumps to garbage.
    *original = bound;
    return np_redirect_code(stub, target, symbol);
}
