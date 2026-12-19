// Support for adding Steam launch options via a plugin
#include "pluginlaunch.h"
#include "compat.h"
#include "conf.h"
#include "usershortcuts.h"
#include "webpatch.h"
#include "../util/file.h"
#include "../util/log.h"

#include <glob.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static const char *shortcut_exe(uint32_t appid) {
    return np_usershortcuts_exe(np_compat_user(np_compat_manager()), appid);
}

static int shortcut_dir(uint32_t appid, char *dir, size_t size) {
    const char *exe = shortcut_exe(appid);
    if (!exe) return 0;
    if (*exe == '"') exe++;
    if (snprintf(dir, size, "%s", exe) >= (int)size) return 0;
    char *slash = strrchr(dir, '/');
    if (!slash || slash == dir) return 0;
    *slash = 0;
    return 1;
}

// Keep in sync with np_feat_active in compat_run.sh.
static int rec_usable(const np_conf_rec_t *list, int count, int r, const char *home, const char *tool,
                      const char *flavor) {
    int reqs = 0, req_ok = 0;
    const char *name, *v;
    char path[PATH_MAX];
    struct stat st;
    if (!np_conf_for_tool(list, count, r, tool, flavor)) return 0;
    for (int it = 0; np_conf_next(&list[r], &it, &name, &v);) {
        if (strcmp(name, "requires") != 0) continue;
        reqs++;
        req_ok |= np_conf_home_path(path, sizeof path, home, v) && stat(path, &st) == 0 && S_ISREG(st.st_mode);
    }
    return !reqs || req_ok;
}

static const char *tool_flavor(const char *tool) {
    const char *names[64], *flavors[64];
    size_t n = np_compat_tool_flavors(names, flavors, 64);
    for (size_t i = 0; i < n; i++)
        if (strcmp(names[i], tool) == 0) return flavors[i];
    return NULL;
}

// A row with no present lines is for every shortcut.
static int present_ok(const np_conf_rec_t *rec, const char *dir) {
    char pattern[PATH_MAX * 2];
    const char *name, *v;
    int named = 0, found = 0;
    size_t n = 0;
    // Escaped, so a folder like "Game [GOG]" isn't read as a pattern.
    for (; *dir && n + 2 < PATH_MAX; dir++) {
        if (strchr("*?[\\", *dir)) pattern[n++] = '\\';
        pattern[n++] = *dir;
    }
    if (*dir) return 0;
    for (int it = 0; !found && np_conf_next(rec, &it, &name, &v);) {
        glob_t g;
        struct stat st;
        if (strcmp(name, "present") != 0) continue;
        named = 1;
        if (snprintf(pattern + n, sizeof pattern - n, "/%s", v) >= (int)(sizeof pattern - n))
            continue;
        if (glob(pattern, GLOB_NOSORT, NULL, &g) == 0)
            for (size_t i = 0; i < g.gl_pathc && !found; i++)
                found = stat(g.gl_pathv[i], &st) == 0 && S_ISREG(st.st_mode);
        globfree(&g);
    }
    return found || !named;
}

typedef struct { np_conf_rec_t *list; int count; } recs_t;

static const char *rec_take(const np_conf_rec_t *rec, void *ctx, const char **detail) {
    (void)detail;
    recs_t *recs = ctx;
    if (!np_conf_rec_copy(&recs->list[recs->count], rec)) return NP_CONF_NO_MEMORY;
    recs->count++;
    return NULL;
}

// Caller frees.
static np_conf_rec_t *read_recs(const char *home, int *count) {
    char plugins[PATH_MAX], over[PATH_MAX];
    recs_t recs = { calloc(NP_CONF_RECORDS_MAX, sizeof(np_conf_rec_t)), 0 };
    const np_conf_sink_t sink = { rec_take, NULL, NULL };
    if (!recs.list) return NULL;
    np_support_path(plugins, sizeof plugins, home, "plugins");
    np_config_path(over, sizeof over, home, "plugins");
    np_conf_read_dirs(plugins, over, NP_CONF_PLUGIN, &sink, &recs);
    *count = recs.count;
    return recs.list;
}

// Caller frees. The panel logs what was skipped.
static np_conf_tr_t *read_tr(const char *home, int *count) {
    char plugins[PATH_MAX], over[PATH_MAX];
    np_support_path(plugins, sizeof plugins, home, "plugins");
    np_config_path(over, sizeof over, home, "plugins");
    return np_conf_read_tr(plugins, over, count, NULL, NULL);
}

static void json_str(FILE *f, const char *s, size_t n) {
    fputc('"', f);
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '"' || c == '\\') fprintf(f, "\\%c", c);
        else if (c < 0x20) fprintf(f, "\\u%04x", c);
        else fputc(c, f);
    }
    fputc('"', f);
}

static int same_launch(const np_conf_launch_t *a, const np_conf_launch_t *b) {
    return a->file_len == b->file_len && memcmp(a->file, b->file, a->file_len) == 0
        && strcmp(a->args, b->args) == 0;
}

// "tr":{"zh-hans":"..."}, matched on the launch line's file and arguments.
static void put_tr(FILE *json, const np_conf_rec_t *rec, const np_conf_launch_t *want,
                   const np_conf_tr_t *tr, int ntr) {
    int langs = 0;
    for (int i = 0; i < ntr; i++) {
        const char *name, *value;
        if (strcmp(tr[i].rec.id, rec->id) != 0) continue;
        for (int it = 0; np_conf_next(&tr[i].rec, &it, &name, &value);) {
            np_conf_launch_t l;
            if (strcmp(name, "launch") != 0 || !np_conf_launch(value, &l) || !same_launch(&l, want)) continue;
            fputs(langs++ ? "," : ",\"tr\":{", json);
            json_str(json, tr[i].lang, strlen(tr[i].lang));
            fputc(':', json);
            json_str(json, value, l.label_len);
            break;
        }
    }
    if (langs) fputc('}', json);
}

#define PICK_ROWS_MAX 8
#define PICK_ROW_LEN  (NP_CONF_ID_MAX + 64)

typedef struct { char row[PICK_ROWS_MAX][PICK_ROW_LEN]; int count; } pick_rows_t;

static int launch_entries(uint32_t appid, FILE *json, const char *want, pick_rows_t *rows) {
    const char *home = np_home_dir(), *tool = np_compat_app_tool_dir(appid);
    char dir[PATH_MAX];
    np_conf_rec_t *list;
    int count = 0, found = 0, written = 0;

    if (!home || !tool || !shortcut_dir(appid, dir, sizeof dir)
        || !(list = read_recs(home, &count))) return 0;
    int ntr = 0;
    np_conf_tr_t *tr = json ? read_tr(home, &ntr) : NULL;

    if (strrchr(tool, '/')) tool = strrchr(tool, '/') + 1;
    const char *flavor = tool_flavor(tool);
    for (int r = 0; r < count; r++) {
        const char *on = np_conf_get(&list[r], "on"), *name, *value;
        if (!on) on = "1";
        if (!np_conf_count(&list[r], "launch") || !rec_usable(list, count, r, home, tool, flavor)
            || !present_ok(&list[r], dir)) continue;
        for (int it = 0; np_conf_next(&list[r], &it, &name, &value);) {
            np_conf_launch_t l;
            char path[PATH_MAX];
            struct stat st;
            if (strcmp(name, "launch") != 0 || !np_conf_launch(value, &l)
                || snprintf(path, sizeof path, "%s/%.*s", dir, (int)l.file_len, l.file)
                       >= (int)sizeof path
                || stat(path, &st) != 0 || !S_ISREG(st.st_mode)) continue;
            if (want && strcmp(want, l.args) == 0 && rows && rows->count < PICK_ROWS_MAX
                && snprintf(rows->row[rows->count], PICK_ROW_LEN, "%s=%s", list[r].id, on) < PICK_ROW_LEN) {
                rows->count++;
                found = 1;
            }
            if (!json) continue;
            fputs(written++ ? ",{\"k\":" : "{\"k\":", json);
            json_str(json, list[r].id, strlen(list[r].id));
            fputs(",\"on\":", json);
            json_str(json, on, strlen(on));
            fputs(",\"l\":", json);
            json_str(json, value, l.label_len);
            fputs(",\"a\":", json);
            json_str(json, l.args, strlen(l.args));
            put_tr(json, &list[r], &l, tr, ntr);
            fputc('}', json);
        }
    }
    np_conf_recs_free(list, count);
    np_conf_trs_free(tr, ntr);
    return found;
}

static void present_rows(uint32_t appid, FILE *json) {
    const char *home = np_home_dir();
    char dir[PATH_MAX];
    np_conf_rec_t *list;
    int count = 0, written = 0;

    if (!home || !shortcut_dir(appid, dir, sizeof dir)
        || !(list = read_recs(home, &count))) return;
    for (int r = 0; r < count; r++) {
        if (!np_conf_count(&list[r], "present") || !present_ok(&list[r], dir)) continue;
        if (written++) fputc(',', json);
        json_str(json, list[r].id, strlen(list[r].id));
    }
    np_conf_recs_free(list, count);
}

static char *json_array(uint32_t appid, int present) {
    char *buf = NULL;
    size_t len = 0;
    FILE *f = open_memstream(&buf, &len);
    if (!f) return NULL;
    fputc('[', f);
    if (present) present_rows(appid, f);
    else launch_entries(appid, f, NULL, NULL);
    fputc(']', f);
    int failed = ferror(f);
    if (fclose(f) != 0 || failed) {
        free(buf);
        return NULL;
    }
    return buf;
}

char *np_pluginlaunch_json(uint32_t appid) { return json_array(appid, 0); }
char *np_pluginlaunch_present_json(uint32_t appid) { return json_array(appid, 1); }

// Steam's RunGame can't take arguments.
#define PICK_TTL_SECONDS 120

static pthread_mutex_t g_pick_lock = PTHREAD_MUTEX_INITIALIZER;
static char g_pick_exe[PATH_MAX];
static char g_pick_args[1024];
static pick_rows_t g_pick_rows;
static time_t g_pick_at;

static time_t now_seconds(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec;
}

int np_pluginlaunch_pick(uint32_t appid, const char *args) {
    char exe[sizeof g_pick_exe] = "";
    pick_rows_t rows = { .count = 0 };
    const char *held = args && *args ? shortcut_exe(appid) : NULL;
    if (held && *held == '"') held++;
    int keep = held && snprintf(exe, sizeof exe, "%s", held) < (int)sizeof exe
            && strlen(args) < sizeof g_pick_args && launch_entries(appid, NULL, args, &rows);
    size_t n = strlen(exe);
    if (n && exe[n - 1] == '"') exe[n - 1] = 0;

    pthread_mutex_lock(&g_pick_lock);
    snprintf(g_pick_exe, sizeof g_pick_exe, "%s", keep && *exe ? exe : "");
    if (keep) {
        snprintf(g_pick_args, sizeof g_pick_args, "%s", args);
        g_pick_rows = rows;
        g_pick_at = now_seconds();
    }
    pthread_mutex_unlock(&g_pick_lock);

    if (keep) NP_LOG("pluginlaunch: app %u starts next with %s", appid, args);
    else if (args && *args)
        NP_ERR("pluginlaunch: app %u has no launch choice with arguments %s", appid, args);
    return keep || !args || !*args;
}

static int word_end(char c) {
    return !c || c == ' ' || c == '\t' || c == '"' || c == '\'';
}

static size_t exe_end(const char *cmd, const char *exe, size_t *start) {
    size_t n = strlen(exe);
    for (const char *at = strstr(cmd, exe); at; at = strstr(at + 1, exe)) {
        char before = at == cmd ? ' ' : at[-1], after = at[n];
        if (!word_end(before) || !word_end(after)) continue;
        *start = (size_t)(at - cmd);
        size_t end = *start + n;
        if ((before == '"' || before == '\'') && after == before) end++;
        return end;
    }
    return 0;
}

// KEY=value, KEY='value' or KEY="value"
static int row_on(const char *cmd, size_t len, const char *row) {
    const char *eq = strchr(row, '=');
    size_t key = (size_t)(eq - row) + 1, val = strlen(eq + 1);
    for (size_t i = 0; i < len;) {
        while (i < len && (cmd[i] == ' ' || cmd[i] == '\t')) i++;
        size_t w = i;
        while (i < len && cmd[i] != ' ' && cmd[i] != '\t') i++;
        size_t wl = i - w;
        if (wl < key || strncmp(cmd + w, row, key) != 0) continue;
        const char *v = cmd + w + key;
        size_t vl = wl - key;
        if (vl == val && strncmp(v, eq + 1, val) == 0) return 1;
        if (vl == val + 2 && (v[0] == '"' || v[0] == '\'') && v[vl - 1] == v[0]
            && strncmp(v + 1, eq + 1, val) == 0) return 1;
    }
    return 0;
}

char *np_pluginlaunch_take(const char *cmd) {
    char args[sizeof g_pick_args];
    size_t start = 0, head = 0;
    int on = 0;
    pthread_mutex_lock(&g_pick_lock);
    int fresh = g_pick_exe[0] && now_seconds() - g_pick_at <= PICK_TTL_SECONDS;
    if (fresh && (head = exe_end(cmd, g_pick_exe, &start))) {
        for (int r = 0; r < g_pick_rows.count && !on; r++) on = row_on(cmd, start, g_pick_rows.row[r]);
        snprintf(args, sizeof args, "%s", g_pick_args);
    }
    if (head || !fresh) g_pick_exe[0] = 0;
    pthread_mutex_unlock(&g_pick_lock);
    if (!head) return NULL;
    if (!on) {
        NP_ERR("pluginlaunch: %s is from a plugin that's off for this launch, left out", args);
        return NULL;
    }

    char doubled[sizeof args * 2];
    size_t n = 0;
    for (const char *a = args; *a; a++) {
        if (*a == '\\') doubled[n++] = '\\';
        doubled[n++] = *a;
    }
    doubled[n] = 0;
    char *out = NULL;
    if (asprintf(&out, "%.*s %s%s", (int)head, cmd, doubled, cmd + head) < 0) return NULL;
    return out;
}

static int app_listed(const np_conf_rec_t *rec, uint32_t appid) {
    const char *name, *v;
    char want[16];
    int named = 0;
    snprintf(want, sizeof want, "%u", appid);
    for (int it = 0; np_conf_next(rec, &it, &name, &v);) {
        if (strcmp(name, "apps") != 0) continue;
        named = 1;
        if (strcmp(v, want) == 0) return 1;
    }
    return !named;
}

int np_pluginlaunch_script(uint32_t appid, const char *what, char *script, size_t size, char *target,
                           size_t target_size) {
    const char *home = np_home_dir(), *tool = np_compat_app_tool_dir(appid), *nl = what ? strchr(what, '\n') : NULL;
    char id[NP_CONF_ID_MAX], dir[PATH_MAX], flag[PATH_MAX];
    np_conf_rec_t *list;
    int count = 0, found = 0;

    if (target_size) *target = 0;
    if (!home || !tool || !nl || nl == what || (size_t)(nl - what) >= sizeof id || nl[1] < '0' || nl[1] > '3' || nl[2])
        return 0;
    snprintf(id, sizeof id, "%.*s", (int)(nl - what), what);
    int want = nl[1] - '0';
    if (strrchr(tool, '/')) tool = strrchr(tool, '/') + 1;
    const char *flavor = tool_flavor(tool);
    np_support_path(flag, sizeof flag, home, NP_SHOW_ALL_PLUGINS_FILE);
    int all = access(flag, F_OK) == 0;
    if (!(list = read_recs(home, &count))) return 0;
    for (int r = 0; r < count && !found; r++) {
        const np_conf_rec_t *rec = &list[r];
        const char *type = np_conf_get(rec, "type"), *name, *v;
        struct stat st;
        if (strcmp(rec->id, id) != 0 || !type || strcmp(type, "button") != 0) continue;
        // same checks the UI uses when showing a row
        if (!np_conf_for_tool(list, count, r, tool, flavor)) break;
        if (!all && !app_listed(rec, appid)) break;
        if (!all && np_conf_get(rec, "present") && !(shortcut_dir(appid, dir, sizeof dir) && present_ok(rec, dir))) break;
        for (int it = 0, b = 0; np_conf_next(rec, &it, &name, &v);) {
            if (strcmp(name, "open") != 0 && strcmp(name, "run") != 0) continue;
            if (b++ != want) continue;
            found = strcmp(name, "run") == 0 && np_conf_home_path(script, size, home, v)
                && stat(script, &st) == 0 && S_ISREG(st.st_mode) && access(script, X_OK) == 0;
            break;
        }
        break;
    }
    np_conf_recs_free(list, count);
    const char *exe = found ? shortcut_exe(appid) : NULL;
    if (exe) {
        size_t n = strlen(exe);
        if (n >= 2 && exe[0] == '"' && exe[n - 1] == '"') exe++, n -= 2;
        snprintf(target, target_size, "%.*s", (int)n, exe);
    }
    return found;
}
