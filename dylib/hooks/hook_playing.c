// Keeps games a Windows Steam runs out of macOS Steam's games played.
//
// A tool can run a game through a real Windows Steam inside Wine, for games that need
// Valve's own client. It says so with a steam_client file (np_compat_app_wine_steam), or a
// plugin row says "steam_client = wine" and the launch turned it on (np_playing_declared). That Steam reports the game as played, and with
// macOS Steam reporting it too, Steam sees the account playing on two computers and asks
// to disconnect one. macOS Steam still shows the game running and can stop it.
#include "hooks.h"
#include "../feats/compat.h"
#include "../feats/playing.h"
#include "../util/log.h"
#include "../util/ptr.h"

#include <string.h>

#define PROBE_INSNS 96
#define HIDE_MAX    16

typedef uint64_t (*fn_report)(void *user, uint64_t a1, uint64_t a2, uint64_t a3,
                              uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);

static void               *orig_report;
static np_playing_layout_t g_layout;
static int                 g_layout_known;

// Visits the running games; returns how many entries it saw, -1 when the list isn't readable.
static int each_game(uint8_t *user, uint32_t (*visit)(uint8_t *entry, uint32_t appid, void *arg),
                     void *arg) {
    uint64_t array = *(uint64_t *)(user + g_layout.array_off);
    int32_t  count = *(int32_t *)(user + g_layout.count_off);
    if (count == 0) return 0;
    if (count < 0 || count > 256 || !np_plausible_ptr(array)) return -1;
    for (int32_t i = 0; i < count; i++) {
        uint8_t *entry = (uint8_t *)array + (size_t)i * g_layout.stride;
        uint32_t appid = np_playing_app_of(*(uint64_t *)(entry + g_layout.game_off));
        if (appid) visit(entry, appid, arg);
    }
    return count;
}

typedef struct { uint32_t apps[HIDE_MAX]; int n; } hidden_t;

static uint32_t hide(uint8_t *entry, uint32_t appid, void *arg) {
    hidden_t *h = arg;
    uint32_t *skip = (uint32_t *)(entry + g_layout.skip_off);
    if (*skip || h->n == HIDE_MAX) return 0;
    if (!np_compat_app_wine_steam(appid) && !np_playing_declared(appid)) return 0;
    *skip = 1;
    h->apps[h->n++] = appid;
    return 1;
}

// By app id: the report can reallocate the list.
static uint32_t unhide(uint8_t *entry, uint32_t appid, void *arg) {
    hidden_t *h = arg;
    for (int i = 0; i < h->n; i++)
        if (h->apps[i] == appid) *(uint32_t *)(entry + g_layout.skip_off) = 0;
    return 0;
}

static uint64_t hook_report(void *user, uint64_t a1, uint64_t a2, uint64_t a3,
                            uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
    fn_report orig = (fn_report)orig_report;
    hidden_t  h    = { .n = 0 };

    if (user && np_plausible_ptr((uint64_t)user))
        each_game(user, hide, &h);
    for (int i = 0; i < h.n; i++)
        NP_LOG("[playing] app %u left out of games played: it runs through a Windows Steam",
               h.apps[i]);

    uint64_t ret = orig ? orig(user, a1, a2, a3, a4, a5, a6, a7) : 0;

    if (h.n)
        each_game(user, unhide, &h);
    return ret;
}

static np_patch_entry_t g_hooks[] = {
    {
        .label      = "CUser::ReportGamesPlayed",
        .signature  = "CUser::ReportGamesPlayed",
        .entry      = (void *)hook_report,
        .trampoline = &orig_report,
        .optional   = 1,
    },
};

void np_hooks_playing_probe(uintptr_t report) {
    g_layout_known = report &&
        np_playing_probe_layout((const uint32_t *)report, PROBE_INSNS, &g_layout) == 0;
    if (g_layout_known)
        NP_LOG("[playing] running games at +0x%x (count +0x%x), entry 0x%x bytes, "
               "game +0x%x, skip +0x%x", g_layout.array_off, g_layout.count_off,
               g_layout.stride, g_layout.game_off, g_layout.skip_off);
    else if (report)
        NP_ERR("[playing] running-game layout unknown, macOS Steam reports every game");
}

int np_hooks_playing_count(void) {
    return g_layout_known ? (int)(sizeof(g_hooks) / sizeof(g_hooks[0])) : 0;
}

np_patch_entry_t *np_hooks_playing_defs(void) {
    return g_hooks;
}
