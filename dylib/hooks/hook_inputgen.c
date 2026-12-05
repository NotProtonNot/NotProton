// Stops Steam's virtual Xbox pads (GamePad-N) wiping each other's reports when several controllers are connected.
#include "hooks.h"
#include "../core/macho.h"
#include "../resolver/anchor.h"
#include "../util/log.h"

#include <stdint.h>
#include <string.h>

extern int DobbyCodePatch(void *address, uint8_t *buffer, uint32_t buffer_size);

#define INPUTGEN_TYPE "15CInputGenerator"
#define VTABLE_MAX    96
#define SITES_MAX     16
#define PRELUDE_MAX   48

#define LDR_X(w)  (((w) & 0xFFC00000) == 0xF9400000)
#define STR_X(w)  (((w) & 0xFFC00000) == 0xF9000000)
#define BEQ(w)    (((w) & 0xFF00001F) == 0x54000000)
#define BNE(w)    (((w) & 0xFF00001F) == 0x54000001)
#define CMP_X(w)  (((w) & 0xFFE0FC1F) == 0xEB00001F)
#define ADRP(w)   (((w) & 0x9F000000) == 0x90000000)
#define RET       0xD65F03C0u
#define NOP       0xD503201Fu

static unsigned rd(uint32_t w) { return w & 31; }
static unsigned rn(uint32_t w) { return (w >> 5) & 31; }
static unsigned rm(uint32_t w) { return (w >> 16) & 31; }
static uint32_t imm12(uint32_t w) { return (w >> 10) & 0xfff; }

typedef struct {
    int       at;     // index of the B.EQ
    unsigned  reg;    // the register it compares, the one holding the owner
    uintptr_t owner;  // the owner pointer's address
} np_site_t;

static uintptr_t adrp_page(uintptr_t pc, uint32_t w) {
    int64_t imm = (int64_t)((w >> 5 & 0x7FFFF) << 2 | (w >> 29 & 3));
    if (imm & 0x100000) imm -= 0x200000;
    return (pc & ~(uintptr_t)0xFFF) + (uintptr_t)(imm * 4096);
}

// A setter starts with: ldr xt,[xb,#o] ; cmp xt,xv ; b.eq skip ; str xw,[xb,#o]
// The destructor has: ldr xt,[xb,#o] ; cmp xt,xv ; b.ne skip ; str xzr,[xb,#o]
static int find_owner_check(const uint32_t *c, uintptr_t pc, int release, np_site_t *site) {
    int len = 0;
    while (len < PRELUDE_MAX && c[len] != RET) len++;
    for (int i = 0; i < len; i++) {
        if (!LDR_X(c[i])) continue;
        unsigned t = rd(c[i]), b = rn(c[i]);
        for (int k = i + 1; k + 2 < len && k <= i + 4; k++) {
            if (!CMP_X(c[k]) || rn(c[k]) != t || rm(c[k]) == t) continue;
            if (!(release ? BNE(c[k + 1]) : BEQ(c[k + 1]))) continue;
            if (!STR_X(c[k + 2]) || rn(c[k + 2]) != b || imm12(c[k + 2]) != imm12(c[i])) continue;
            if (release != (rd(c[k + 2]) == 31)) continue;
            for (int p = i - 1; p >= 0 && p >= i - 8; p--) {
                if (!ADRP(c[p]) || rd(c[p]) != b) continue;
                *site = (np_site_t){k + 1, t, adrp_page(pc + 4 * (uintptr_t)p, c[p]) + imm12(c[i]) * 8};
                return 1;
            }
            return 0;
        }
    }
    return 0;
}

// Stores to the owner pointer in a shape find_owner_check doesn't know
static int writes_owner(const uint32_t *c, uintptr_t pc, uintptr_t owner) {
    int len = 0;
    while (len < PRELUDE_MAX && c[len] != RET) len++;
    for (int i = 0; i < len; i++) {
        if (!STR_X(c[i])) continue;
        for (int p = i - 1; p >= 0 && p >= i - 8; p--) {
            if (!ADRP(c[p]) || rd(c[p]) != rn(c[i])) continue;
            if (adrp_page(pc + 4 * (uintptr_t)p, c[p]) + imm12(c[i]) * 8 == owner) return 1;
            break;
        }
    }
    return 0;
}

// B.EQ L  ->  CBNZ xt, L
static uint32_t beq_to_cbnz(uint32_t beq, unsigned t) { return 0xB5000000u | (beq & 0x00FFFFE0u) | t; }

static int in_text(uintptr_t p, uintptr_t text, size_t text_sz) {
    return p >= text && p - text < text_sz && !(p & 3);
}

// Steam's complete destructor is a slot that just jumps to the real one
static uintptr_t through_branch(uintptr_t fn, uintptr_t text, size_t text_sz) {
    uint32_t w = *(const uint32_t *)fn;
    if ((w & 0xFC000000) != 0x14000000) return fn;
    uintptr_t to = fn + (uintptr_t)((int64_t)((int32_t)(w << 6) >> 6) * 4);
    return in_text(to, text, text_sz) ? to : fn;
}

typedef struct {
    uintptr_t addr[SITES_MAX];
    uint32_t  word[SITES_MAX];
    int       count;    // setters first, then destructors
    int       setters;
    int       dtors;
    int       missed;   // other functions writing the owner, left alone
    uintptr_t owner;
} np_plan_t;

static int repeated(const uintptr_t *vtable, int s) {
    for (int q = 0; q < s; q++)
        if (vtable[q] == vtable[s]) return 1;
    return 0;
}

// Setters get B.EQ -> CBNZ so the table is only wiped while nobody owns it. Destructors get their B.NE removed
// so a pad that goes away doesn't leave its report in the table. Returns 0 if the setters disagree on the owner.
static int plan_patches(const uintptr_t *vtable, uintptr_t text, size_t text_sz, np_plan_t *plan) {
    memset(plan, 0, sizeof *plan);
    for (int s = 0; s < VTABLE_MAX && in_text(vtable[s], text, text_sz); s++) {
        if (repeated(vtable, s)) continue;
        const uint32_t *code = (const uint32_t *)vtable[s];
        np_site_t site;
        if (!find_owner_check(code, vtable[s], 0, &site)) continue;
        if (plan->owner && plan->owner != site.owner) {
            NP_WARN("[inputgen] setters disagree on where the owner pointer is, left alone");
            return 0;
        }
        if (plan->count == SITES_MAX) return 0;
        plan->owner = site.owner;
        plan->addr[plan->count] = vtable[s] + 4 * (uintptr_t)site.at;
        plan->word[plan->count++] = beq_to_cbnz(code[site.at], site.reg);
    }
    plan->setters = plan->count;
    if (!plan->setters) return 0;
    for (int s = 0; s < VTABLE_MAX && in_text(vtable[s], text, text_sz); s++) {
        if (repeated(vtable, s)) continue;
        uintptr_t fn = through_branch(vtable[s], text, text_sz);
        const uint32_t *code = (const uint32_t *)fn;
        np_site_t site;
        if (find_owner_check(code, fn, 0, &site)) continue;
        if (find_owner_check(code, fn, 1, &site)) {
            uintptr_t at = fn + 4 * (uintptr_t)site.at;
            int known = 0;
            for (int i = plan->setters; i < plan->count; i++) known |= plan->addr[i] == at;
            if (known || site.owner != plan->owner || plan->count == SITES_MAX) continue;
            plan->addr[plan->count] = at;
            plan->word[plan->count++] = NOP;
            plan->dtors++;
        } else if (writes_owner(code, fn, plan->owner)) {
            plan->missed++;
        }
    }
    return plan->count;
}

static int apply(const np_plan_t *plan, int from) {
    for (int i = from; i < plan->count; i++) {
        uint32_t w = plan->word[i];
        if (DobbyCodePatch((void *)plan->addr[i], (uint8_t *)&w, sizeof w) != 0) {
            NP_WARN("[inputgen] patching %p failed", (void *)plan->addr[i]);
            return 0;
        }
    }
    return 1;
}

void np_hooks_inputgen_install(const struct mach_header_64 *mh, intptr_t slide) {
    static int done;
    if (done) return;
    done = 1;
    uintptr_t text = 0;
    size_t text_sz = 0;
    if (np_find_segment(mh, slide, "__TEXT", &text, &text_sz) != 0) return;
    uintptr_t vptr = np_rtti_vptr(mh, slide, text, text_sz, INPUTGEN_TYPE);
    if (!vptr) {
        NP_WARN("[inputgen] no %s vtable, virtual pads are left as Steam makes them", INPUTGEN_TYPE);
        return;
    }
    np_plan_t plan;
    if (!plan_patches((const uintptr_t *)vptr, text, text_sz, &plan)) {
        NP_WARN("[inputgen] no setter with the owner check was found, virtual pads are left as Steam makes them");
        return;
    }
    if (!apply(&plan, 0)) return;
    NP_LOG("[inputgen] %d setters no longer wipe the pad reports when another controller reports (owner at %p)",
           plan.setters, (void *)plan.owner);
    if (plan.dtors)
        NP_LOG("[inputgen] %d destructor now clears the pad reports whichever controller goes away", plan.dtors);
    else
        NP_WARN("[inputgen] no destructor found, a controller that goes away may leave its last report behind");
    if (plan.missed)
        NP_WARN("[inputgen] %d more functions write the owner pointer and were left alone, the fix may be incomplete",
                plan.missed);
}
