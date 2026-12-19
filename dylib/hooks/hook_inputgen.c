// Fix for Steam Input's virtual Xbox controllers (GamePad-N) clearing each other's input.
#include "hooks.h"
#include "../core/island.h"
#include "../core/macho.h"
#include "../resolver/anchor.h"
#include "../util/log.h"

#include <stdint.h>
#include <string.h>

#define INPUTGEN_TYPE "15CInputGenerator"
#define VTABLE_MAX    96
#define SITES_MAX     16
#define DTORS_MAX     2
#define PRELUDE_MAX   48
#define LOOKUP_SPAN   64
#define REGION_MAX    32
#define REPORT_SIZE   20

#define LDR_X(w)    (((w) & 0xFFC00000) == 0xF9400000)
#define STR_X(w)    (((w) & 0xFFC00000) == 0xF9000000)
#define LDR_W(w)    (((w) & 0xFFC00000) == 0xB9400000)
#define BEQ(w)      (((w) & 0xFF00001F) == 0x54000000)
#define BNE(w)      (((w) & 0xFF00001F) == 0x54000001)
#define CMP_X(w)    (((w) & 0xFFE0FC1F) == 0xEB00001F)
#define ADRP(w)     (((w) & 0x9F000000) == 0x90000000)
#define ADD_X(w)    (((w) & 0xFFC00000) == 0x91000000)
#define MOVZ_W(w)   (((w) & 0xFFE00000) == 0x52800000)
#define MOV_X(w)    (((w) & 0xFFE0FFE0) == 0xAA0003E0)
#define UMADDL(w)   (((w) & 0xFFE08000) == 0x9BA00000)
#define STUR_ZR(w)  (((w) & 0xBFE00C1F) == 0xB800001F)
#define STRB_POST(w) (((w) & 0xFFE00C00) == 0x38000400)
#define SUBS_X1(w)  (((w) & 0xFFFFFC00) == 0xF1000400)
#define STR_ZR(w)   (((w) & 0xBFC0001F) == 0xB900001F)
#define LDST_UIMM(w) (((w) & 0x3B000000) == 0x39000000)
#define LDST_PAIR(w) (((w) & 0x3A000000) == 0x28000000)
#define RET         0xD65F03C0u
#define NOP         0xD503201Fu

static unsigned rd(uint32_t w) { return w & 31; }
static unsigned rn(uint32_t w) { return (w >> 5) & 31; }
static unsigned rm(uint32_t w) { return (w >> 16) & 31; }
static unsigned ra(uint32_t w) { return (w >> 10) & 31; }
static uint32_t imm12(uint32_t w) { return (w >> 10) & 0xfff; }
static uint32_t imm16(uint32_t w) { return (w >> 5) & 0xffff; }
static int32_t simm9(uint32_t w) { return (int32_t)(w << 11) >> 23; }

static uintptr_t adrp_page(uintptr_t pc, uint32_t w) {
    int64_t imm = (int64_t)((w >> 5 & 0x7FFFF) << 2 | (w >> 29 & 3));
    if (imm & 0x100000) imm -= 0x200000;
    return (pc & ~(uintptr_t)0xFFF) + (uintptr_t)(imm * 4096);
}

static int func_len(const uint32_t *c) {
    int len = 0;
    while (len < PRELUDE_MAX && c[len] != RET) len++;
    return len;
}

// adrp b,page ; add x,b,#lo
static uintptr_t adrp_add(const uint32_t *c, uintptr_t pc, int at, unsigned *reg) {
    if (!ADRP(c[at]) || !ADD_X(c[at + 1]) || rn(c[at + 1]) != rd(c[at]) || (c[at + 1] >> 22 & 1)) return 0;
    *reg = rd(c[at + 1]);
    return adrp_page(pc + 4 * (uintptr_t)at, c[at]) + imm12(c[at + 1]);
}

typedef struct {
    int       ldr;    // index of the LDR of the owner
    int       at;     // index of the B.EQ or B.NE
    unsigned  reg;    // the register holding the owner
    unsigned  self;   // the register it's compared with, this
    uintptr_t owner;  // the owner pointer's address
} np_site_t;

// ldr xt,[xb,#o] ; cmp xt,xv ; b.eq (b.ne in the destructor) ; str xv (xzr),[xb,#o]
// The compare can have either operand order, and the store can use a copy of this.
static int find_owner_check(const uint32_t *c, uintptr_t pc, int release, np_site_t *site) {
    int len = func_len(c);
    for (int i = 0; i < len; i++) {
        if (!LDR_X(c[i])) continue;
        unsigned t = rd(c[i]), b = rn(c[i]);
        for (int k = i + 1; k + 2 < len && k <= i + 4; k++) {
            if (!CMP_X(c[k]) || (rn(c[k]) == t) == (rm(c[k]) == t)) continue;
            unsigned self = rn(c[k]) == t ? rm(c[k]) : rn(c[k]);
            if (!(release ? BNE(c[k + 1]) : BEQ(c[k + 1]))) continue;
            if (!STR_X(c[k + 2]) || rn(c[k + 2]) != b || imm12(c[k + 2]) != imm12(c[i])) continue;
            if (release ? rd(c[k + 2]) != 31 : rd(c[k + 2]) == 31) continue;
            for (int p = i - 1; p >= 0 && p >= i - 8; p--) {
                if (!ADRP(c[p]) || rd(c[p]) != b) continue;
                *site = (np_site_t){i, k + 1, t, self, adrp_page(pc + 4 * (uintptr_t)p, c[p]) + imm12(c[i]) * 8};
                return 1;
            }
            return 0;
        }
    }
    return 0;
}

// Steam runs this loop when input comes from a controller other than the last one used, and clears every controller's input.
typedef struct {
    uintptr_t table;    // the first report
    uint32_t  count;
    uint32_t  value;    // what Steam puts in each report's size byte
    uint32_t  size_at;  // where that byte is in a report
    unsigned  ptr, ctr, val;
    int       end;      // index after the loop
} np_wipe_t;

static int find_wipe(const uint32_t *c, uintptr_t pc, int at, np_wipe_t *w) {
    unsigned p;
    uintptr_t base = adrp_add(c, pc, at, &p);
    const uint32_t *l = c + at + 2;
    if (!base || !MOVZ_W(l[0]) || !MOVZ_W(l[1])) return 0;
    unsigned ctr = rd(l[0]), val = rd(l[1]);
    if (ctr == p || val == p || ctr == val) return 0;
    if (!STUR_ZR(l[2]) || !STUR_ZR(l[3]) || !STUR_ZR(l[4])) return 0;
    if (!(l[2] >> 30 & 1) || !(l[3] >> 30 & 1) || (l[4] >> 30 & 1)) return 0;
    if (rn(l[2]) != p || rn(l[3]) != p || rn(l[4]) != p) return 0;
    int32_t from = simm9(l[2]);
    if (simm9(l[3]) != from + 8 || simm9(l[4]) != from + 16 || from > 0 || from <= -REPORT_SIZE) return 0;
    if (!STRB_POST(l[5]) || rn(l[5]) != p || rd(l[5]) != val || simm9(l[5]) != REPORT_SIZE) return 0;
    if (!SUBS_X1(l[6]) || rd(l[6]) != ctr || rn(l[6]) != ctr) return 0;
    if ((l[7] & 0xFF00001F) != 0x54000001 || (int32_t)(l[7] << 8) >> 13 != -5) return 0;
    if (!imm16(l[0]) || imm16(l[0]) > 64) return 0;
    *w = (np_wipe_t){base + (uintptr_t)(intptr_t)from, imm16(l[0]), imm16(l[1]), (uint32_t)-from, p, ctr, val, at + 10};
    return 1;
}

static int same_wipe(const np_wipe_t *a, const np_wipe_t *b) {
    return a->table == b->table && a->count == b->count && a->value == b->value && a->size_at == b->size_at;
}

// ldr wi,[xthis,#o] ; mov ws,#size ; adrp/add xt,table ; umaddl xd,wi,ws,xt
static int find_lookup(const uint32_t *c, uintptr_t pc, int from, unsigned self, uintptr_t *table, uint32_t *slot_at) {
    unsigned saved = 32;
    for (int i = 0; i < from; i++)
        if (MOV_X(c[i]) && rm(c[i]) == self) saved = rd(c[i]);
    for (int u = from; u < from + LOOKUP_SPAN; u++) {
        if (c[u] == RET) return 0;
        if (!UMADDL(c[u])) continue;
        int idx = 0, size = 0;
        uintptr_t base = 0;
        for (int q = u - 1; q >= from && q >= u - 6; q--) {
            if (!idx && LDR_W(c[q]) && rd(c[q]) == rn(c[u]) && (rn(c[q]) == self || rn(c[q]) == saved)) {
                idx = 1;
                *slot_at = imm12(c[q]) * 4;
            } else if (!size && MOVZ_W(c[q]) && rd(c[q]) == rm(c[u]) && imm16(c[q]) == REPORT_SIZE) {
                size = 1;
            } else if (!base && q + 1 < u) {
                unsigned r;
                uintptr_t at = adrp_add(c, pc, q, &r);
                if (at && r == ra(c[u])) base = at;
            }
        }
        if (!idx || !size || !base) return 0;
        *table = base;
        return 1;
    }
    return 0;
}

static uint32_t beq_to_cbnz(uint32_t beq, unsigned t) { return 0xB5000000u | (beq & 0x00FFFFE0u) | t; }

static uint32_t enc_adrp(unsigned d, uintptr_t pc, uintptr_t target) {
    int64_t imm = ((int64_t)(target & ~(uintptr_t)0xFFF) - (int64_t)(pc & ~(uintptr_t)0xFFF)) >> 12;
    return 0x90000000u | (uint32_t)(imm & 3) << 29 | (uint32_t)((imm >> 2) & 0x7FFFF) << 5 | d;
}

typedef struct {
    uintptr_t addr;
    int       n;
    uint32_t  was[REGION_MAX];
    uint32_t  now[REGION_MAX];
} np_region_t;

static int build_slot_clear(uintptr_t fn, const np_site_t *site, const np_wipe_t *wipe, uint32_t slot_at,
                            np_region_t *r) {
    const uint32_t *c = (const uint32_t *)fn;
    int from = site->ldr, to = wipe->end;
    unsigned i = site->reg, p = wipe->ptr, v = wipe->val;
    if (to - from > REGION_MAX || i == p || i == v || p == v || site->self == i || site->self == p || site->self == v)
        return 0;
    if (i > 15 || p > 15 || v > 15 || slot_at % 4 || slot_at / 4 > 0xfff || wipe->size_at >= REPORT_SIZE) return 0;
    uintptr_t at = fn + 4 * (uintptr_t)from;
    uint32_t w[REGION_MAX];
    int n = 0;
    w[n++] = 0xB9400000u | (slot_at / 4) << 10 | site->self << 5 | i;
    w[n++] = 0x7100001Fu | (wipe->count - 1) << 10 | i << 5;
    int hi = n++;
    w[n] = enc_adrp(p, at + 4 * (uintptr_t)n, wipe->table);
    n++;
    w[n++] = 0x91000000u | (uint32_t)(wipe->table & 0xFFF) << 10 | p << 5 | p;
    w[n++] = 0x52800000u | REPORT_SIZE << 5 | v;
    w[n++] = 0x9BA00000u | v << 16 | p << 10 | i << 5 | p;
    w[n++] = 0xA9007C1Fu | p << 5;
    w[n++] = 0xB900001Fu | 4 << 10 | p << 5;
    w[n++] = 0x52800000u | (wipe->value & 0xFFFF) << 5 | v;
    w[n++] = 0x39000000u | wipe->size_at << 10 | p << 5 | v;
    if (n > to - from) return 0;
    while (n < to - from) w[n++] = NOP;
    w[hi] = 0x54000008u | (uint32_t)((n - hi) & 0x7FFFF) << 5;
    r->addr = at;
    r->n = n;
    memcpy(r->was, c + from, sizeof(uint32_t) * (size_t)n);
    memcpy(r->now, w, sizeof(uint32_t) * (size_t)n);
    return 1;
}

static int in_text(uintptr_t p, uintptr_t text, size_t text_sz) {
    return p >= text && p - text < text_sz && !(p & 3);
}

// The destructor's vtable entry is just a b to the real code.
static uintptr_t through_branch(uintptr_t fn, uintptr_t text, size_t text_sz) {
    uint32_t w = *(const uint32_t *)fn;
    if ((w & 0xFC000000) != 0x14000000) return fn;
    uintptr_t to = fn + (uintptr_t)((int64_t)((int32_t)(w << 6) >> 6) * 4);
    return in_text(to, text, text_sz) ? to : fn;
}

static int repeated(const uintptr_t *vtable, int s) {
    for (int q = 0; q < s; q++)
        if (vtable[q] == vtable[s]) return 1;
    return 0;
}

typedef struct {
    uintptr_t   addr[SITES_MAX];
    uint32_t    was[SITES_MAX];
    uint32_t    word[SITES_MAX];
    int         setters;
    np_region_t dtor[DTORS_MAX];
    int         dtors;
    uintptr_t   owner;
    uintptr_t   known[SITES_MAX * 2 + DTORS_MAX * 2];
    int         nknown;
    const char *why;    // why nothing is patched
} np_plan_t;

static int refuse(np_plan_t *plan, const char *why) {
    plan->why = why;
    return 0;
}

static int owner_uses_known(const np_plan_t *plan, uintptr_t text, size_t text_sz) {
    const uint32_t *c = (const uint32_t *)text;
    size_t n = text_sz / 4;
    uintptr_t page = plan->owner & ~(uintptr_t)0xFFF;
    uint32_t lo = (uint32_t)(plan->owner & 0xFFF);
    for (size_t i = 0; i < n; i++) {
        if (!ADRP(c[i]) || adrp_page(text + 4 * i, c[i]) != page) continue;
        unsigned b = rd(c[i]);
        for (size_t k = i + 1; k < n && k <= i + 8; k++) {
            uint32_t w = c[k];
            int hit = 0;
            if (LDST_UIMM(w) && rn(w) == b) hit = imm12(w) << (w >> 30) == lo;
            else if (LDST_PAIR(w) && rn(w) == b) {
                int sc = 2 + (int)(w >> 31);
                int32_t off = ((int32_t)(w << 10) >> 25) * (1 << sc);
                hit = (uint32_t)off == lo;
            } else if (ADD_X(w) && rn(w) == b) hit = imm12(w) == lo;
            if (hit) {
                int ok = 0;
                for (int q = 0; q < plan->nknown; q++) ok |= plan->known[q] == text + 4 * k;
                if (!ok) return 0;
            }
            if (rd(w) == b && !LDST_UIMM(w) && !LDST_PAIR(w)) break;
            if ((LDST_UIMM(w) || LDST_PAIR(w)) && (w >> 22 & 1) && rd(w) == b) break;
        }
    }
    return 1;
}

static void know(np_plan_t *plan, uintptr_t fn, const np_site_t *site) {
    plan->known[plan->nknown++] = fn + 4 * (uintptr_t)site->ldr;
    plan->known[plan->nknown++] = fn + 4 * (uintptr_t)(site->at + 1);
}

// b.eq -> cbnz xt: switching controllers no longer clears the table.
static int plan_patches(const uintptr_t *vtable, uintptr_t text, size_t text_sz, np_plan_t *plan) {
    memset(plan, 0, sizeof *plan);
    np_wipe_t wipe = {0};
    uintptr_t table = 0;
    uint32_t slot_at = 0;
    int lookups = 0;
    for (int s = 0; s < VTABLE_MAX && in_text(vtable[s], text, text_sz); s++) {
        if (repeated(vtable, s)) continue;
        uintptr_t fn = vtable[s];
        const uint32_t *code = (const uint32_t *)fn;
        np_site_t site;
        if (!find_owner_check(code, fn, 0, &site)) continue;
        if (plan->owner && plan->owner != site.owner) return refuse(plan, "setters disagree on where the owner is");
        if (plan->setters == SITES_MAX) return refuse(plan, "more setters than expected");
        np_wipe_t w;
        if (!find_wipe(code, fn, site.at + 2, &w)) return refuse(plan, "a setter empties the reports some other way");
        if (plan->setters && !same_wipe(&w, &wipe)) return refuse(plan, "setters disagree on the reports");
        wipe = w;
        uintptr_t t;
        uint32_t o;
        if (find_lookup(code, fn, w.end, site.self, &t, &o)) {
            if (lookups && (t != table || o != slot_at)) return refuse(plan, "setters disagree on where a pad's report is");
            table = t;
            slot_at = o;
            lookups++;
        }
        plan->owner = site.owner;
        plan->addr[plan->setters] = fn + 4 * (uintptr_t)site.at;
        plan->was[plan->setters] = code[site.at];
        plan->word[plan->setters++] = beq_to_cbnz(code[site.at], site.reg);
        know(plan, fn, &site);
    }
    if (!plan->setters) return refuse(plan, "no setter with the owner check");
    if (!lookups) return refuse(plan, "no setter shows where a pad's report is");
    if (table != wipe.table) return refuse(plan, "a pad's report is not in the table the setters empty");
    for (int s = 0; s < VTABLE_MAX && in_text(vtable[s], text, text_sz); s++) {
        if (repeated(vtable, s)) continue;
        uintptr_t fn = through_branch(vtable[s], text, text_sz);
        const uint32_t *code = (const uint32_t *)fn;
        np_site_t site;
        if (!find_owner_check(code, fn, 1, &site)) continue;
        int dup = 0;
        for (int d = 0; d < plan->dtors; d++) dup |= plan->dtor[d].addr == fn + 4 * (uintptr_t)site.ldr;
        if (dup) continue;
        if (site.owner != plan->owner) return refuse(plan, "the destructor's owner is not the setters'");
        if (plan->dtors == DTORS_MAX) return refuse(plan, "more destructors than expected");
        np_wipe_t w;
        if (site.at != site.ldr + 2 || !find_wipe(code, fn, site.at + 2, &w) || !same_wipe(&w, &wipe))
            return refuse(plan, "the destructor is not the shape this was written for");
        int target = site.at + ((int32_t)(code[site.at] << 8) >> 13);
        if (target < w.end || target - w.end > 8) return refuse(plan, "the destructor is not the shape this was written for");
        for (int t = w.end; t < target; t += 2)
            if (!ADRP(code[t]) || !STR_ZR(code[t + 1]) || rn(code[t + 1]) != rd(code[t]))
                return refuse(plan, "the destructor does more than empty the reports");
        if (!build_slot_clear(fn, &site, &w, slot_at, &plan->dtor[plan->dtors]))
            return refuse(plan, "the destructor's registers don't leave room for the fix");
        plan->dtors++;
        know(plan, fn, &site);
    }
    if (!plan->dtors) return refuse(plan, "no destructor with the owner check");
    if (!owner_uses_known(plan, text, text_sz)) return refuse(plan, "something else in Steam uses the owner");
    return 1;
}

static int write_words(uintptr_t at, const uint32_t *words, int n) {
    return np_patch_code(at, words, (size_t)n);
}

static int apply(const np_plan_t *plan) {
    int d = 0, s = 0;
    for (; d < plan->dtors; d++)
        if (!write_words(plan->dtor[d].addr, plan->dtor[d].now, plan->dtor[d].n)) goto undo;
    for (; s < plan->setters; s++)
        if (!write_words(plan->addr[s], &plan->word[s], 1)) goto undo;
    return 1;
undo:
    NP_WARN("[inputgen] patching Steam failed, putting it back");
    while (s--) write_words(plan->addr[s], &plan->was[s], 1);
    while (d--) write_words(plan->dtor[d].addr, plan->dtor[d].was, plan->dtor[d].n);
    return 0;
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
    static np_plan_t plan;
    if (!plan_patches((const uintptr_t *)vptr, text, text_sz, &plan)) {
        NP_WARN("[inputgen] %s, virtual pads are left as Steam makes them", plan.why);
        return;
    }
    if (!apply(&plan)) return;
    NP_LOG("[inputgen] %d setters and %d destructor patched, owner at %p", plan.setters, plan.dtors, (void *)plan.owner);
}
