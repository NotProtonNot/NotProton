#include "playing.h"
#include "../util/a64.h"
#include "conf.h"

#include <pthread.h>
#include <string.h>

// The report function starts by walking CUser's running games:
//   mov    x19, x0
//   ldrsw  x8, [x19, #count]
//   mov    w9, #stride
//   ldr    x26, [x19, #array]
//   ...
//   ldr    x8, [x21, #game]!      the entry's CGameID
//   ...
//   ldr    w8, [x26, #skip]
//   cbnz   w8, next               entries with this set are not reported
int np_playing_probe_layout(const uint32_t *insns, size_t count, np_playing_layout_t *out) {
    uint32_t self = 32, array_reg = 32, rd, rn, rt, off;
    int32_t pre;
    size_t at = 0;
    np_playing_layout_t l = { 0 };

    for (; at < count && self == 32; at++)
        if (a64_mov(insns[at], &rd, &rn) && rn == 0) self = rd;
    for (; at < count && !l.count_off; at++)
        if (a64_ldrsw_uimm(insns[at], &rn, &rt, &off) && rn == self) l.count_off = off;
    for (size_t end = at + 4; at < count && at < end && array_reg == 32; at++) {
        if (a64_movz_w(insns[at], &rd, &off)) l.stride = off;
        else if (a64_ldr_uimm(insns[at], 1, &rn, &rt, &off) && rn == self) {
            l.array_off = off;
            array_reg = rt;
        }
    }
    if (at < count && !l.stride && a64_movz_w(insns[at], &rd, &off)) l.stride = off;
    for (; at + 1 < count && (!l.game_off || !l.skip_off); at++) {
        if (!l.game_off && a64_ldr_pre(insns[at], &rn, &rt, &pre) && pre > 0)
            l.game_off = (uint32_t)pre;
        if (!l.skip_off && a64_ldr_uimm(insns[at], 0, &rn, &rt, &off) && rn == array_reg
            && a64_cbnz_w(insns[at + 1], &rd) && rd == rt)
            l.skip_off = off;
    }

    if (self == 32 || array_reg == 32 || !l.count_off || !l.stride || !l.game_off || !l.skip_off)
        return -1;
    if (l.game_off + 8 > l.stride || l.skip_off + 4 > l.stride || l.count_off == l.array_off)
        return -1;
    *out = l;
    return 0;
}

// CGameID: app id in the low 24 bits, then the type; type 0 is a plain app.
uint32_t np_playing_app_of(uint64_t game_id) {
    if ((game_id >> 24) & 0xFF) return 0;
    return (uint32_t)(game_id & 0xFFFFFF);
}

// Launch options come first in the command, as NAME=value words.
int np_playing_cmd_turns_on(const char *cmd, const char *id, const char *on) {
    size_t idn = strlen(id), onn = strlen(on);
    for (const char *at = strstr(cmd, id); at; at = strstr(at + 1, id)) {
        if (at != cmd && at[-1] != ' ') continue;
        if (at[idn] != '=' || strncmp(at + idn + 1, on, onn) != 0) continue;
        char end = at[idn + 1 + onn];
        if (end == ' ' || end == '\0') return 1;
    }
    return 0;
}

#define DECLARED_MAX 32

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static uint32_t        g_declared[DECLARED_MAX];
static int             g_declared_n;

typedef struct { const char *cmd; int on; } launch_ctx_t;

// For NotProton's own tools a row writes NAME=<on value>; for anyone else's tool the page
// writes the row's env lines instead, so every one of them being there means it is on.
static int row_is_on(const np_conf_rec_t *rec, const char *cmd) {
    const char *on = np_conf_get(rec, "on"), *n, *v;
    int it = 0, envs = 0;
    if (np_playing_cmd_turns_on(cmd, rec->id, on ? on : "1")) return 1;
    while (np_conf_next(rec, &it, &n, &v)) {
        const char *eq = strchr(v, '=');
        char key[NP_CONF_ID_MAX];
        if (strcmp(n, "env") != 0 || !eq || (size_t)(eq - v) >= sizeof(key)) continue;
        memcpy(key, v, (size_t)(eq - v));
        key[eq - v] = 0;
        if (!np_playing_cmd_turns_on(cmd, key, eq + 1)) return 0;
        envs++;
    }
    return envs > 0;
}

static const char *take_row(const np_conf_rec_t *rec, void *ctx_, const char **detail) {
    launch_ctx_t *ctx = ctx_;
    const char *client = np_conf_get(rec, "steam_client");
    (void)detail;
    if (client && strcmp(client, "wine") == 0 && row_is_on(rec, ctx->cmd))
        ctx->on = 1;
    return NULL;
}

static void skip_refused(const char *scope, const char *code, const char *detail, void *ctx) {
    (void)scope; (void)code; (void)detail; (void)ctx;
}

void np_playing_note_launch(uint32_t appid, const char *cmd, const char *plugins_dir) {
    const np_conf_sink_t sink = { take_row, skip_refused, NULL };
    launch_ctx_t ctx = { cmd, 0 };
    if (!appid || !cmd || !plugins_dir) return;
    np_conf_read_dir(plugins_dir, NULL, NP_CONF_PLUGIN, &sink, &ctx);

    pthread_mutex_lock(&g_lock);
    int i = 0;
    while (i < g_declared_n && g_declared[i] != appid) i++;
    if (ctx.on && i == g_declared_n && g_declared_n < DECLARED_MAX)
        g_declared[g_declared_n++] = appid;
    else if (!ctx.on && i < g_declared_n)
        g_declared[i] = g_declared[--g_declared_n];
    pthread_mutex_unlock(&g_lock);
}

int np_playing_declared(uint32_t appid) {
    int found = 0;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g_declared_n && !found; i++) found = g_declared[i] == appid;
    pthread_mutex_unlock(&g_lock);
    return found;
}
