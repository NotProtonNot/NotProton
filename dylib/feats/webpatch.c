// Enables Steam Play in the UI/enables the Compatibility tab in game properties
#include "webpatch.h"
#include "compatsvc.h"
#include "../util/buildid.h"
#include "conf.h"
#include "defaults.h"
#include "nativeplatform.h"
#include "../../game-space/modes.h"
#include "../util/file.h"
#include "../util/log.h"

#include <dirent.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#define NP_STR_(x) #x
#define NP_STR(x) NP_STR_(x)

#define NP_C1 "\001"
#define NP_C2 "\002"
#define NP_C3 "\003"
#define NP_C4 "\004"
#define NP_C5 "\005"
#define NP_C6 "\006"
#define NP_C7 "\007"
#define NP_C8 "\010"
// 9-12 sit past whitespace and the \021/\022 markers.
#define NP_C9 "\023"
#define NP_C10 "\024"
#define NP_C11 "\025"
#define NP_C12 "\026"
#define NP_S1 "\016"
#define NP_S2 "\017"
#define NP_S3 "\020"
// Matches up to NP_GAP_MAX bytes in the same block and keeps them in the replacement.
#define NP_GAP "\177"
#define NP_GAP_MAX 160
#define NP_GAPS 2
#define NP_CAP_BYTES 15
#define NP_CAP_MAX (NP_CAP_BYTES + NP_GAPS)

// Stands for the name set by np_webpatch_set_fallback_tool.
#define NP_FALLBACK_TOOL "\021"
// Used only in the injected panel, never in search patterns.
#define NP_DISPLAY_MODES "\014"
// Stands for the JS array set by np_webpatch_set_fex_tools.
#define NP_FEX_TOOLS "\022"
#define NP_DEFAULTS "\027"
#define NP_BUILDS "\030"
// MSCXReady and MSCXFeat.
#define NP_READY "\031"
#define NP_FEATS "\032"
// Stands for the runner variants read from the support directory.
#define NP_VARS "\033"
#define NP_OUR_TOOLS "\034"
#define NP_SHOW_ALL "\035"
#define NP_TOOL_FLAVORS "\036"
#define NP_FIX_NOTICES "\037"

#define NP_TOOL_NAME_MAX 128

#define NP_UNREAD_DEFAULTS "{rosetta:null,fex:null}"

enum { IN_FALLBACK_TOOL, IN_FEX_TOOLS, IN_DEFAULTS, IN_BUILDS, IN_READY, IN_FEATS, IN_VARS,
       IN_OUR_TOOLS, IN_SHOW_ALL, IN_TOOL_FLAVORS, IN_FIX_NOTICES, IN_DISPLAY_MODES, IN_COUNT };
typedef struct { char *text[IN_COUNT]; } np_inputs_t;
static const char *const g_unset[IN_COUNT] = { "", "[]", NP_UNREAD_DEFAULTS, "[]", "{}", "[]", "[]",
                                               "[]", "0", "[]", "0", "[]" };
static pthread_key_t g_inputs_key;
static pthread_once_t g_inputs_once = PTHREAD_ONCE_INIT;

static void inputs_free(void *p) {
    np_inputs_t *in = p;
    for (int i = 0; i < IN_COUNT; i++) free(in->text[i]);
    free(in);
}

static int g_inputs_ok;

static void inputs_key_make(void) { g_inputs_ok = pthread_key_create(&g_inputs_key, inputs_free) == 0; }

static void set_input(int which, char *text) {
    pthread_once(&g_inputs_once, inputs_key_make);
    if (!g_inputs_ok) { free(text); return; }
    np_inputs_t *in = pthread_getspecific(g_inputs_key);
    if (!in && (in = calloc(1, sizeof *in)) && pthread_setspecific(g_inputs_key, in) != 0) {
        free(in);
        in = NULL;
    }
    if (!in) { free(text); return; }
    free(in->text[which]);
    in->text[which] = text;
}

static const char *input_text(int which) {
    pthread_once(&g_inputs_once, inputs_key_make);
    const np_inputs_t *in = g_inputs_ok ? pthread_getspecific(g_inputs_key) : NULL;
    return in && in->text[which] ? in->text[which] : g_unset[which];
}

typedef struct {
    const char *find;
    const char *replace;
    int         expect;   // exact occurrence count, else abort
    int         optional; // skipped in the event that it doesn't match the current Steam client
} np_gate_t;

#define NP_GATE_PAGE 2

#define NP_GATE_MAX 32

typedef struct { const char *at; size_t len; } np_cap_t;

static int is_ident_char(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_' || c == '$';
}

static int cap_index(unsigned char c) {
    if (c >= (unsigned char)NP_C1[0] && c <= (unsigned char)NP_C8[0]) return c - NP_C1[0];
    if (c >= (unsigned char)NP_C9[0] && c <= (unsigned char)NP_C12[0]) return c - NP_C9[0] + 8;
    if (c >= (unsigned char)NP_S1[0] && c <= (unsigned char)NP_S3[0]) return c - NP_S1[0] + 12;
    if (c == (unsigned char)NP_GAP[0]) return NP_CAP_BYTES;
    return -1;
}

static int cap_char(int ci, unsigned char c) {
    return is_ident_char(c) || (ci >= 12 && c == '-');
}

static int is_tool_name(const char *name) {
    size_t n = strlen(name);
    if (n >= NP_TOOL_NAME_MAX) return 0;
    for (size_t i = 0; i < n; i++)
        if (!is_ident_char((unsigned char)name[i]) && name[i] != '.' && name[i] != '-')
            return 0;
    return 1;
}

void np_webpatch_set_fallback_tool(const char *name) {
    set_input(IN_FALLBACK_TOOL, name && is_tool_name(name) ? strdup(name) : NULL);
}

typedef struct { char *buf; size_t size, len; int ok; } np_js_t;

static np_js_t js_alloc(size_t size) {
    char *buf = malloc(size);
    if (buf) buf[0] = '\0';
    return (np_js_t){ buf, buf ? size : 0, 0, buf != NULL };
}

static char *js_done(np_js_t *j) {
    if (j->ok) return j->buf;
    free(j->buf);
    return NULL;
}

static void js_put(np_js_t *j, const char *str, size_t n) {
    if (!j->ok || j->len + n >= j->size) { j->ok = 0; return; }
    memcpy(j->buf + j->len, str, n);
    j->len += n;
    j->buf[j->len] = '\0';
}

static void js_puts(np_js_t *j, const char *str) { js_put(j, str, strlen(str)); }

static char *display_modes_json(void) {
    NPDisplayMode modes[NP_DISPLAY_MODE_MAX];
    size_t count = np_display_modes(CGMainDisplayID(), modes, NP_DISPLAY_MODE_MAX);
    char row[32];
    np_js_t j = js_alloc(3 + count * sizeof row);
    js_puts(&j, "[");
    for (size_t i = 0; i < count; i++) {
        snprintf(row, sizeof row, "%s[%u,%u,%d]", i ? "," : "", modes[i].width, modes[i].height,
                 modes[i].is_default);
        js_puts(&j, row);
    }
    js_puts(&j, "]");
    return js_done(&j);
}

void np_webpatch_set_fex_tools(const char *const *names, size_t count) {
    if (count > NP_WEBPATCH_FEX_TOOLS_MAX) count = NP_WEBPATCH_FEX_TOOLS_MAX;
    size_t size = 3;
    for (size_t i = 0; names && i < count; i++) size += 3 + (names[i] ? strlen(names[i]) : 0);
    np_js_t j = js_alloc(size);
    js_put(&j, "[", 1);
    for (size_t i = 0; names && i < count; i++) {
        if (!names[i] || !*names[i] || !is_tool_name(names[i])) continue;
        if (j.ok && j.buf[j.len - 1] != '[') js_put(&j, ",", 1);
        js_put(&j, "\"", 1);
        js_puts(&j, names[i]);
        js_put(&j, "\"", 1);
    }
    js_put(&j, "]", 1);
    set_input(IN_FEX_TOOLS, js_done(&j));
}

void np_webpatch_set_tool_flavors(const char *const *names, const char *const *flavors,
                                  size_t count) {
    if (count > NP_WEBPATCH_BUILDS_MAX) count = NP_WEBPATCH_BUILDS_MAX;
    size_t size = 3;
    for (size_t i = 0; names && i < count; i++)
        size += 8 + (names[i] ? strlen(names[i]) : 0)
                  + (flavors && flavors[i] ? strlen(flavors[i]) : 0);
    np_js_t j = js_alloc(size);
    js_put(&j, "[", 1);
    for (size_t i = 0; names && i < count; i++) {
        const char *flavor = flavors ? flavors[i] : NULL;
        if (!names[i] || !*names[i] || !is_tool_name(names[i])) continue;
        if (!flavor || !*flavor || !is_tool_name(flavor)) continue;
        if (j.ok && j.buf[j.len - 1] != '[') js_put(&j, ",", 1);
        js_put(&j, "[\"", 2);
        js_puts(&j, names[i]);
        js_put(&j, "\",\"", 3);
        js_puts(&j, flavor);
        js_put(&j, "\"]", 2);
    }
    js_put(&j, "]", 1);
    set_input(IN_TOOL_FLAVORS, js_done(&j));
}

static int is_setting_key(const char *str, size_t n) {
    if (!n) return 0;
    for (size_t i = 0; i < n; i++)
        if (!((str[i] >= 'A' && str[i] <= 'Z') || (str[i] >= '0' && str[i] <= '9') || str[i] == '_'))
            return 0;
    return 1;
}

static int is_setting_value(const char *str, size_t n) {
    // ';' joins DXMT_CONFIG's clauses. It is safe inside the JS string this lands in.
    for (size_t i = 0; i < n; i++)
        if (!is_ident_char((unsigned char)str[i]) && str[i] != '.' && str[i] != '='
            && str[i] != ';') return 0;
    return 1;
}

static void js_settings(np_js_t *j, const char *lines) {
    if (!lines) { js_puts(j, "null"); return; }
    js_put(j, "{", 1);
    int first = 1;
    for (const char *at = lines; *at; ) {
        const char *nl = strchr(at, '\n');
        size_t n = nl ? (size_t)(nl - at) : strlen(at);
        const char *eq = memchr(at, '=', n);
        if (eq && is_setting_key(at, (size_t)(eq - at)) && is_setting_value(eq + 1, n - (size_t)(eq - at) - 1)) {
            if (!first) js_put(j, ",", 1);
            first = 0;
            js_put(j, "\"", 1);
            js_put(j, at, (size_t)(eq - at));
            js_put(j, "\":\"", 3);
            js_put(j, eq + 1, n - (size_t)(eq - at) - 1);
            js_put(j, "\"", 1);
        }
        at += n + (nl ? 1 : 0);
    }
    js_put(j, "}", 1);
}

void np_webpatch_set_defaults(const char *rosetta, const char *fex) {
    np_js_t j = js_alloc(32 + 3 * (strlen(rosetta ? rosetta : "") + strlen(fex ? fex : "")));
    js_puts(&j, "{rosetta:");
    js_settings(&j, rosetta);
    js_puts(&j, ",fex:");
    js_settings(&j, fex);
    js_puts(&j, "}");
    if (!j.ok) NP_WARN("webpatch: the saved defaults do not fit the page, it hides them");
    set_input(IN_DEFAULTS, js_done(&j));
}

static int is_label(const char *str) {
    if (!str || !*str) return 0;
    for (; *str; str++)
        if ((unsigned char)*str < 0x20 || *str == '"' || *str == '\\') return 0;
    return 1;
}

void np_webpatch_set_builds(const np_webpatch_build_t *builds, size_t count) {
    if (count > NP_WEBPATCH_BUILDS_MAX) count = NP_WEBPATCH_BUILDS_MAX;
    size_t size = 3;
    for (size_t i = 0; builds && i < count; i++)
        size += 72 + strlen(builds[i].tool ? builds[i].tool : "") + strlen(builds[i].build ? builds[i].build : "")
              + strlen(builds[i].label ? builds[i].label : "")
              + (builds[i].override ? 3 * strlen(builds[i].override) + 8 : 4);
    np_js_t j = js_alloc(size);
    js_put(&j, "[", 1);
    for (size_t i = 0; builds && i < count; i++) {
        const np_webpatch_build_t *b = &builds[i];
        if (!b->tool || !*b->tool || !is_tool_name(b->tool) || !np_is_build_id(b->build) || !is_label(b->label)) {
            NP_WARN("webpatch: tool %zu cannot be shown on the Settings page", i);
            continue;
        }
        if (j.ok && j.buf[j.len - 1] != '[') js_put(&j, ",", 1);
        js_puts(&j, "{id:\"");
        js_puts(&j, b->tool);
        js_puts(&j, "\",build:\"");
        js_puts(&j, b->build);
        js_puts(&j, b->fex ? "\",runner:\"fex\",label:\"" : "\",runner:\"rosetta\",label:\"");
        js_puts(&j, b->label);
        js_puts(&j, "\",override:");
        js_settings(&j, b->override);
        if (b->d3dmetal) js_puts(&j, ",dm:1");
        js_puts(&j, b->crossarch ? ",xa:1}" : "}");
    }
    js_put(&j, "]", 1);
    if (!j.ok) NP_WARN("webpatch: the CrossOver builds do not fit the page, it shows none");
    set_input(IN_BUILDS, js_done(&j));
}

static int has_suffix(const char *s, const char *suf);

// "Developer" section rows are declared in ~/Library/Application Support/notproton/plugins/*.conf,
// read by conf.c and applied at launch by compat_run.sh.
#define NP_FEAT_DIR  "Library/Application Support/notproton/plugins"

static int feat_pe(const char *path) {
    unsigned char h[4096 + 26];
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    ssize_t n = read(fd, h, sizeof h);
    close(fd);
    if (n < 2 || h[0] != 'M' || h[1] != 'Z') return 0;
    if (n < 0x40) return 1;
    uint32_t at = (uint32_t)h[0x3c] | (uint32_t)h[0x3d] << 8 | (uint32_t)h[0x3e] << 16 | (uint32_t)h[0x3f] << 24;
    if (at > 4096 || (ssize_t)at + 26 > n || memcmp(h + at, "PE\0\0", 4) != 0) return 1;
    unsigned machine = h[at + 4] | h[at + 5] << 8, magic = h[at + 24] | h[at + 25] << 8;
    return (machine == 0x8664 && magic == 0x20b) || (machine == 0x14c && magic == 0x10b) ? 2 : 1;
}

// 1 = x86_64, 2 = arm64.
static int feat_archs(const char *path) {
    unsigned char h[8 + 16 * 32];
    int fd = open(path, O_RDONLY | O_CLOEXEC), bits = 0;
    if (fd < 0) return 0;
    ssize_t n = read(fd, h, sizeof h);
    close(fd);
    if (n < 8) return 0;
    uint32_t be = (uint32_t)h[0] << 24 | (uint32_t)h[1] << 16 | (uint32_t)h[2] << 8 | h[3];
    uint32_t le_cpu = (uint32_t)h[7] << 24 | (uint32_t)h[6] << 16 | (uint32_t)h[5] << 8 | h[4];
    if (be == 0xcffaedfeu) return le_cpu == 0x01000007u ? 1 : le_cpu == 0x0100000cu ? 2 : 0;
    if (be != 0xcafebabeu && be != 0xcafebabfu) return 0;
    size_t step = be == 0xcafebabeu ? 20 : 32;
    uint32_t count = (uint32_t)h[4] << 24 | (uint32_t)h[5] << 16 | (uint32_t)h[6] << 8 | h[7];
    if (count > 16) count = 16;
    for (uint32_t i = 0; i < count && 8 + (i + 1) * step <= (size_t)n; i++) {
        const unsigned char *e = h + 8 + i * step;
        uint32_t cpu = (uint32_t)e[0] << 24 | (uint32_t)e[1] << 16 | (uint32_t)e[2] << 8 | e[3];
        if (cpu == 0x01000007u) bits |= 1;
        if (cpu == 0x0100000cu) bits |= 2;
    }
    return bits;
}

// 1 if the button can be toggled. pages always can, scripts need to be executable
static int feat_action_ready(const char *home, const char *field, const char *v) {
    char path[2048];
    struct stat st;
    int run = strcmp(field, "run") == 0;
    if (!run && strncmp(v, "https://", 8) == 0) return 1;
    if (!np_conf_home_path(path, sizeof(path), home, v) || stat(path, &st) != 0) return 0;
    return !run || (S_ISREG(st.st_mode) && access(path, X_OK) == 0);
}

static int feat_exists(const char *home, const char *rel) {
    char path[2048];
    struct stat st;
    if (!np_conf_home_path(path, sizeof(path), home, rel)) return 0;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

#define NP_REFUSED_SHOWN 8
typedef struct {
    char scope[NP_REFUSED_SHOWN][256];
    char code[NP_REFUSED_SHOWN][96];
    int count;
    char file[256];
} np_refused_t;

static void refused_note(np_refused_t *r, const char *scope, const char *code, const char *detail) {
    if (!r) return;
    // A bad header can be empty or too long to show
    if (strcmp(code, NP_CONF_BAD_ID) == 0 && *r->file) scope = r->file;
    if (r->count < NP_REFUSED_SHOWN) {
        snprintf(r->scope[r->count], sizeof(r->scope[0]), "%s", scope);
        snprintf(r->code[r->count], sizeof(r->code[0]), "%s%s%s", code, detail ? ":" : "", detail ? detail : "");
    }
    r->count++;
}

static void refused_file(np_refused_t *r, const char *shown) {
    if (r) snprintf(r->file, sizeof(r->file), "%s", shown);
}

typedef struct { np_conf_rec_t *list; int count; np_refused_t *why; } feat_ctx_t;

// conf.c has already applied the schema, the repeated id and the record cap.
static const char *feat_take(const np_conf_rec_t *rec, void *ctx, const char **detail) {
    feat_ctx_t *fc = ctx;
    (void)detail;
    if (!np_conf_rec_copy(&fc->list[fc->count], rec)) return NP_CONF_NO_MEMORY;
    fc->count++;
    return NULL;
}

static void feat_refused(const char *scope, const char *code, const char *detail, void *ctx) {
    NP_WARN("plugins: %s refused, %s%s%s", scope, code, detail ? ":" : "", detail ? detail : "");
    refused_note(((feat_ctx_t *)ctx)->why, scope, code, detail);
}

static void feat_file(const char *shown, void *ctx) {
    refused_file(((feat_ctx_t *)ctx)->why, shown);
}

static int feat_load(const char *home, np_conf_rec_t *list, np_refused_t *why) {
    const np_conf_sink_t sink = { feat_take, feat_refused, feat_file };
    feat_ctx_t fc = { list, 0, why };
    char dir[2048], over[2048];

    if (snprintf(dir, sizeof(dir), "%s/" NP_FEAT_DIR, home) >= (int)sizeof(dir)) return 0;
    np_config_path(over, sizeof(over), home, "plugins");
    np_conf_read_dirs(dir, over, NP_CONF_PLUGIN, &sink, &fc);
    return fc.count;
}

// A skipped translation leaves the conf's own text.
static void feat_tr_refused(const char *scope, const char *code, const char *detail, void *ctx) {
    (void)ctx;
    NP_WARN("plugins: translation %s skipped, %s%s%s", scope, code, detail ? ":" : "", detail ? detail : "");
}

static np_conf_tr_t *feat_load_tr(const char *home, int *count) {
    char dir[2048], over[2048];
    *count = 0;
    if (snprintf(dir, sizeof(dir), "%s/" NP_FEAT_DIR, home) >= (int)sizeof(dir)) return NULL;
    np_config_path(over, sizeof(over), home, "plugins");
    return np_conf_read_tr(dir, over, count, feat_tr_refused, NULL);
}

static _Thread_local int g_feat_ready_done;
static _Thread_local int g_feat_pinned;
static _Thread_local int g_var_done;
static _Thread_local int g_var_pinned;
static void feat_build(void);
static void var_build(void);

static const char *marker_text(char c) {
    if (c == NP_FALLBACK_TOOL[0]) return input_text(IN_FALLBACK_TOOL);
    if (c == NP_DISPLAY_MODES[0]) return input_text(IN_DISPLAY_MODES);
    if (c == NP_FEX_TOOLS[0]) return input_text(IN_FEX_TOOLS);
    if (c == NP_DEFAULTS[0]) return input_text(IN_DEFAULTS);
    if (c == NP_BUILDS[0]) return input_text(IN_BUILDS);
    if (c == NP_OUR_TOOLS[0]) return input_text(IN_OUR_TOOLS);
    if (c == NP_TOOL_FLAVORS[0]) return input_text(IN_TOOL_FLAVORS);
    if (c == NP_READY[0] || c == NP_FEATS[0] || c == NP_SHOW_ALL[0] || c == NP_FIX_NOTICES[0]) {
        if (!g_feat_ready_done) feat_build();
        return input_text(c == NP_READY[0] ? IN_READY : c == NP_FEATS[0] ? IN_FEATS
                          : c == NP_SHOW_ALL[0] ? IN_SHOW_ALL : IN_FIX_NOTICES);
    }
    if (c == NP_VARS[0]) {
        if (!g_var_done) var_build();
        return input_text(IN_VARS);
    }
    return NULL;
}

static size_t match_from(const char *src, size_t len, size_t pos, size_t s,
                         const char *find, np_cap_t *caps, int gaps) {
    for (const char *f = find; *f; f++) {
        const char *text = marker_text(*f);
        if (text) {
            size_t n = strlen(text);
            if (s + n > len || memcmp(src + s, text, n) != 0) return 0;
            s += n;
            continue;
        }
        int ci = cap_index((unsigned char)*f);
        if (ci < 0) {
            if (s >= len || src[s] != *f) return 0;
            s++;
            continue;
        }

        if (ci == NP_CAP_BYTES) {
            if (gaps == NP_GAPS) return 0;
            ci += gaps;
            for (size_t run = 0; run <= NP_GAP_MAX && s + run <= len; run++) {
                if (run && (src[s + run - 1] == '{' || src[s + run - 1] == '}' || src[s + run - 1] == '\n'))
                    break;
                np_cap_t try_caps[NP_CAP_MAX];
                memcpy(try_caps, caps, sizeof try_caps);
                try_caps[ci].at = src + s;
                try_caps[ci].len = run;
                size_t used = match_from(src, len, pos, s + run, f + 1, try_caps, gaps + 1);
                if (used) {
                    memcpy(caps, try_caps, sizeof try_caps);
                    return used;
                }
            }
            return 0;
        }

        if (s >= len || (ci < 12 && src[s] >= '0' && src[s] <= '9')) return 0;
        size_t run = 0;
        while (s + run < len && cap_char(ci, (unsigned char)src[s + run])) run++;
        if (run == 0) return 0;

        if (caps[ci].at) {
            if (run != caps[ci].len || memcmp(src + s, caps[ci].at, run) != 0)
                return 0;
        } else {
            caps[ci].at = src + s;
            caps[ci].len = run;
        }
        s += run;
    }
    return s - pos;
}

static size_t match_at(const char *src, size_t len, size_t pos,
                       const char *find, np_cap_t *caps) {
    if (cap_index((unsigned char)find[0]) < 0 && !marker_text(find[0]) && src[pos] != find[0])
        return 0;
    for (int i = 0; i < NP_CAP_MAX; i++) { caps[i].at = NULL; caps[i].len = 0; }

    if (cap_index((unsigned char)find[0]) >= 0 && pos &&
        (is_ident_char((unsigned char)src[pos - 1]) || src[pos - 1] == '.')) return 0;
    return match_from(src, len, pos, pos, find, caps, 0);
}

static void mark_start(unsigned char *can_start, const char *find) {
    if (marker_text(find[0])) {
        memset(can_start, 1, 256);
    } else if (cap_index((unsigned char)find[0]) >= 0) {
        for (int c = 0; c < 256; c++)
            if (is_ident_char((unsigned char)c) && !(c >= '0' && c <= '9')) can_start[c] = 1;
    } else {
        can_start[(unsigned char)find[0]] = 1;
    }
}

static size_t count_matches(const char *src, size_t len, const char *find) {
    np_cap_t caps[NP_CAP_MAX];
    size_t n = 0, lit = 0;
    while (find[lit] && cap_index((unsigned char)find[lit]) < 0 && !marker_text(find[lit])) lit++;
    for (size_t i = 0; i < len; ) {
        if (lit) {
            const char *at = memmem(src + i, len - i, find, lit);
            if (!at) break;
            i = (size_t)(at - src);
        }
        size_t used = match_at(src, len, i, find, caps);
        if (used) { n++; i += used; } else i++;
    }
    return n;
}

typedef struct { char *buf; size_t len, cap; } np_out_t;

static int out_reserve(np_out_t *o, size_t extra) {
    if (o->len + extra + 1 <= o->cap) return 1;
    size_t want = o->cap ? o->cap : 1024;
    while (want < o->len + extra + 1) want *= 2;
    char *grown = realloc(o->buf, want);
    if (!grown) return 0;
    o->buf = grown;
    o->cap = want;
    return 1;
}

static int out_put(np_out_t *o, const char *p, size_t n) {
    if (!out_reserve(o, n)) return 0;
    memcpy(o->buf + o->len, p, n);
    o->len += n;
    return 1;
}

static int out_jsstrn(np_out_t *o, const char *v, size_t n) {
    if (!out_put(o, "\"", 1)) return 0;
    for (const char *p = v; p < v + n && *p; p++) {
        if (*p == '"' || *p == '\\') { if (!out_put(o, "\\", 1)) return 0; }
        else if ((unsigned char)*p < 0x20) continue;
        if (!out_put(o, p, 1)) return 0;
    }
    return out_put(o, "\"", 1);
}

static int out_jsstr(np_out_t *o, const char *v) { return out_jsstrn(o, v, strlen(v)); }

// The shortest text that reads back as the same double, so a slider's value and the
// default it is compared with stay equal. conf.c only lets finite numbers through.
static int out_num(np_out_t *o, const char *key, const char *v) {
    char num[64];
    double d = strtod(v, NULL);
    int n = snprintf(num, sizeof(num), "%s%.15g", key, d);
    if (n > 0 && n < (int)sizeof(num) && strtod(num + strlen(key), NULL) != d)
        n = snprintf(num, sizeof(num), "%s%.17g", key, d);
    return n > 0 && n < (int)sizeof(num) && out_put(o, num, (size_t)n);
}

// Hands the text to set_input, which owns it from here.
static char *out_take(np_out_t *o) {
    char *buf = o->buf;
    if (buf) buf[o->len] = 0;   // out_reserve always leaves room for this
    o->buf = NULL;
    o->len = o->cap = 0;
    return buf;
}

// A repeatable field as a JS array, which is how the list fields reach the panel.
static int feat_put_lists(np_out_t *o, const char *key, const np_conf_rec_t *rec,
                          const char *field, const char *alias) {
    const char *n, *v;
    int it = 0, wrote = 0;
    if (!np_conf_get(rec, field) && !(alias && np_conf_get(rec, alias))) return 1;
    if (!out_put(o, key, strlen(key))) return 0;
    while (np_conf_next(rec, &it, &n, &v)) {
        if (strcmp(n, field) != 0 && !(alias && strcmp(n, alias) == 0)) continue;
        if (wrote++ && !out_put(o, ",", 1)) return 0;
        if (!out_jsstr(o, v)) return 0;
    }
    return out_put(o, "]", 1);
}

static int feat_put_list(np_out_t *o, const char *key, const np_conf_rec_t *rec,
                         const char *field) {
    return feat_put_lists(o, key, rec, field, NULL);
}

// im:{"287700":"..."}, each reason keyed by the game it's for.
static int feat_put_reasons(np_out_t *o, const np_conf_rec_t *t, const char *field, const char *key) {
    const char *n, *v;
    int it = 0, c = 0;
    if (!out_put(o, key, strlen(key))) return 0;
    while (np_conf_next(t, &it, &n, &v)) {
        const char *why = strchr(v, ' ');
        if (strcmp(n, field) != 0) continue;
        if ((c++ && !out_put(o, ",", 1)) || !out_jsstrn(o, v, (size_t)(why - v)) || !out_put(o, ":", 1)) return 0;
        while (*why == ' ') why++;
        if (!out_jsstr(o, why)) return 0;
    }
    return out_put(o, "}", 1);
}

// tr:{"zh-hans":{l:"...",ch:{<value>:"..."}}}. The panel picks the language.
static int feat_put_tr(np_out_t *o, const np_conf_rec_t *rec, const np_conf_tr_t *tr, int ntr) {
    static const char *const text[][2] = {
        { "label", "l:" }, { "description", "d:" }, { "group", "gr:" }, { "suffix", "sf:" }
    };
    int langs = 0;
    for (int i = 0; i < ntr; i++) {
        const np_conf_rec_t *t = &tr[i].rec;
        const char *n, *v, *open = langs ? "," : ",tr:{";
        int it = 0, put = 0;
        if (strcmp(t->id, rec->id) != 0) continue;
        langs++;
        if (!out_put(o, open, strlen(open)) || !out_jsstr(o, tr[i].lang) || !out_put(o, ":{", 2)) return 0;
        for (size_t k = 0; k < sizeof(text) / sizeof(text[0]); k++) {
            if (!(v = np_conf_get(t, text[k][0]))) continue;
            if ((put++ && !out_put(o, ",", 1)) || !out_put(o, text[k][1], strlen(text[k][1]))
                || !out_jsstr(o, v)) return 0;
        }
        if (np_conf_get(t, "description_on")
            && ((put++ && !out_put(o, ",", 1)) || !feat_put_list(o, "dn:[", t, "description_on"))) return 0;
        if (np_conf_get(t, "button")
            && ((put++ && !out_put(o, ",", 1)) || !feat_put_list(o, "bl:[", t, "button"))) return 0;
        if (np_conf_get(t, "choice")) {
            int c = 0;
            if ((put++ && !out_put(o, ",", 1)) || !out_put(o, "ch:{", 4)) return 0;
            while (np_conf_next(t, &it, &n, &v)) {
                const char *lab;
                size_t vlen;
                if (strcmp(n, "choice") != 0) continue;
                vlen = np_conf_choice(v, &lab);
                if ((c++ && !out_put(o, ",", 1)) || !out_jsstrn(o, v, vlen) || !out_put(o, ":", 1)
                    || !out_jsstr(o, lab)) return 0;
            }
            if (!out_put(o, "}", 1)) return 0;
        }
        if (np_conf_get(t, "improves")
            && ((put++ && !out_put(o, ",", 1)) || !feat_put_reasons(o, t, "improves", "im:{"))) return 0;
        if (np_conf_get(t, "needed_for")
            && ((put++ && !out_put(o, ",", 1)) || !feat_put_reasons(o, t, "needed_for", "nf:{"))) return 0;
        if (!out_put(o, "}", 1)) return 0;
    }
    return !langs || out_put(o, "}", 1);
}

// Same list as np_env_reserved in compat_run.sh.
#define NP_RESERVED_ENV "DYLD_*|PATH|HOME|CX_ROOT|CX_HOME|CX_APPLEGPTK_LIBD3DSHARED_PATH|STEAM_COMPAT_*" \
    "|STEAM_DYLD_INSERT_LIBRARIES|WINEPREFIX|WINELOADER|WINESERVER|WINEDLLPATH|WINEDLLOVERRIDES|WINEMSYNC" \
    "|NOTPROTON_*|UID|EUID|PPID|SHELLOPTS|BASHOPTS"

static int feat_reserved_env(const char *name, size_t len) {
    for (const char *p = NP_RESERVED_ENV; *p;) {
        const char *bar = strchr(p, '|');
        size_t n = bar ? (size_t)(bar - p) : strlen(p);
        if (n && p[n - 1] == '*' ? len >= n - 1 && memcmp(name, p, n - 1) == 0
                                 : len == n && memcmp(name, p, n) == 0) return 1;
        p += n + (bar ? 1 : 0);
    }
    return 0;
}

// 1 = can be on by default for Windows games 2 = for macOS games
static unsigned feat_default_bits(const np_conf_rec_t *list, int count, int r, int windll) {
    static const char *const runner[] = { "stage", "stage32", "overrides", "patch", "variants",
                                          "launcher", "prelaunch", "postexit", "present" };
    const np_conf_rec_t *rec = &list[r];
    const char *on = np_conf_get(rec, "on"), *off = np_conf_get(rec, "off"), *inj = np_conf_get(rec, "inject");
    const char *n, *v;
    unsigned bits = 0;
    int envs = 0;

    if (np_conf_get(rec, "type") || np_conf_get(rec, "launch")
        || strcmp(on && *on ? on : "1", off && *off ? off : "0") == 0) return 0;
    int t = np_conf_tools_rec(list, count, r);
    if (t < 0) bits = 1;
    for (int it = 0; t >= 0 && np_conf_next(&list[t], &it, &n, &v);)
        if ((strcmp(n, "compatible_with") == 0 || strcmp(n, "tools") == 0)
            && strcmp(v, "native") != 0 && strcmp(v, "np-native") != 0) bits = 1;
    if (windll || !np_conf_for_tool(list, count, r, "np-native", "native")) return bits;
    for (size_t i = 0; i < sizeof runner / sizeof *runner; i++)
        if (np_conf_get(rec, runner[i])) return bits;
    for (int it = 0; np_conf_next(rec, &it, &n, &v);) {
        const char *eq = strchr(v, '=');
        if (strcmp(n, "env") != 0 || !eq) continue;
        if (feat_reserved_env(v, (size_t)(eq - v))) return bits;
        envs++;
    }
    if (!envs && !(inj && strcmp(inj, "1") == 0 && np_conf_get(rec, "requires"))) return bits;
    return bits | 2;
}

static int feat_put_env(np_out_t *o, const np_conf_rec_t *rec, const char *home) {
    const char *n, *v;
    int it = 0, wrote = 0, ok = 1;
    if (!np_conf_get(rec, "env")) return 1;
    if (!out_put(o, ",ev:[", 5)) return 0;
    while (ok && np_conf_next(rec, &it, &n, &v)) {
        const char *eq = strchr(v, '=');
        if (strcmp(n, "env") != 0 || !eq) continue;
        np_out_t t = { 0 };
        const char *at = eq + 1, *hit;
        ok = out_put(&t, v, (size_t)(at - v));
        if (ok && home && strncmp(at, "~/", 2) == 0) { ok = out_put(&t, home, strlen(home)); at++; }
        while (ok && home && (hit = strstr(at, "$HOME"))) {
            ok = out_put(&t, at, (size_t)(hit - at)) && out_put(&t, home, strlen(home));
            at = hit + 5;
        }
        ok = ok && out_put(&t, at, strlen(at) + 1)
             && (!wrote++ || out_put(o, ",", 1)) && out_jsstr(o, t.buf);
        free(t.buf);
    }
    return ok && out_put(o, "]", 1);
}

typedef struct { unsigned long app; const char *key; size_t len; } np_dismissed_t;

static int dismissed_cmp(const void *a, const void *b) {
    const np_dismissed_t *x = a, *y = b;
    if (x->app != y->app) return x->app < y->app ? -1 : 1;
    size_t n = x->len < y->len ? x->len : y->len;
    int c = memcmp(x->key, y->key, n);
    return c ? c : (x->len > y->len) - (x->len < y->len);
}

static int dismissed_put(np_out_t *o, const char *home, const char *file) {
    char path[1024];
    size_t len = 0, n = 0;
    np_dismissed_t *rows = NULL;
    uint8_t *buf;
    int ok = 0;

    np_support_path(path, sizeof(path), home, file);
    buf = np_read_file_max(path, NP_DISMISSED_MAX, NP_FILE_NOFOLLOW, &len);
    if (buf && !(rows = calloc(4096, sizeof(*rows)))) goto done;
    for (char *p = (char *)buf, *end = p + len; buf && p < end && n < 4096;) {
        char *nl = memchr(p, '\n', (size_t)(end - p)), *line_end = nl ? nl : end;
        char *tab = memchr(p, '\t', (size_t)(line_end - p));
        int good = tab && tab > p && tab - p <= 10 && line_end - tab > 11
                   && line_end - tab < 193 && strncmp(tab + 1, "NOTPROTON_", 10) == 0;
        for (char *q = p; good && q < tab; q++) good = *q >= '0' && *q <= '9';
        for (char *q = tab ? tab + 11 : p; good && q < line_end; q++)
            good = (*q >= 'A' && *q <= 'Z') || (*q >= '0' && *q <= '9') || *q == '_';
        if (good) {
            rows[n].app = strtoul(p, NULL, 10);
            rows[n].key = tab + 1;
            rows[n].len = (size_t)(line_end - tab - 1);
            n++;
        }
        p = nl ? nl + 1 : end;
    }
    if (n) qsort(rows, n, sizeof(*rows), dismissed_cmp);
    if (!out_put(o, "{", 1)) goto done;
    for (size_t i = 0; i < n; i++) {
        char app[16];
        if (i && !dismissed_cmp(&rows[i], &rows[i - 1])) continue;
        if (!i || rows[i].app != rows[i - 1].app) {
            snprintf(app, sizeof(app), "%lu", rows[i].app);
            if ((i && !out_put(o, "],", 2)) || !out_jsstr(o, app) || !out_put(o, ":[", 2)) goto done;
        } else if (!out_put(o, ",", 1)) goto done;
        if (!out_jsstrn(o, rows[i].key, rows[i].len)) goto done;
    }
    ok = out_put(o, n ? "]}" : "}", n ? 2 : 1);
done:
    free(rows);
    free(buf);
    return ok;
}

static int flag_on(const char *home, const char *file) {
    char flag[1024];
    np_support_path(flag, sizeof(flag), home, file);
    return access(flag, F_OK) == 0;
}

static int show_all_on(const char *home) {
    return flag_on(home, NP_SHOW_ALL_PLUGINS_FILE);
}

static int fix_notices_hidden(const char *home) {
    return flag_on(home, NP_HIDE_FIX_ALERTS_FILE) | flag_on(home, NP_HIDE_FIX_MARKS_FILE) << 1;
}

static int feat_rows(const char *home, char **ready_out, char **rows_out, np_refused_t *why) {
    np_conf_rec_t *list = NULL;
    np_out_t ready = { 0 }, rows = { 0 };
    int n = 0, wrote = 0, ok_all = 0;

    // 512 records, too much for the stack of a thread Steam owns.
    if (!(list = calloc(NP_CONF_RECORDS_MAX, sizeof(*list)))) return 0;
    n = feat_load(home, list, why);
    int ntr;
    np_conf_tr_t *tr = feat_load_tr(home, &ntr);
    char pd_path[1024];
    size_t pd_len = 0;
    np_support_path(pd_path, sizeof pd_path, home, NP_PLUGIN_DEFAULTS_FILE);
    uint8_t *pd = np_read_file_max(pd_path, NP_PLUGIN_DEFAULTS_MAX, NP_FILE_NOFOLLOW, &pd_len);
    if (!out_put(&ready, "{", 1) || !out_put(&rows, "[", 1)) goto done;
    for (int i = 0; i < n; i++) {
        const np_conf_rec_t *rec = &list[i];
        const char *label = np_conf_get(rec, "label");
        const char *on = np_conf_get(rec, "on");
        const char *off = np_conf_get(rec, "off");
        const char *dep = np_conf_get(rec, "depends");
        const char *desc = np_conf_get(rec, "description");
        const char *type = np_conf_get(rec, "type");
        const char *dflt = np_conf_get(rec, "default");
        const char *inj = np_conf_get(rec, "inject");
        const char *fn, *fv;
        int it = 0, nreq = 0, ok = 0;
        char item[NP_CONF_ID_MAX + 32];
        char resolved[2048];
        int len;

        resolved[0] = 0;
        while (np_conf_next(rec, &it, &fn, &fv)) {
            if (strcmp(fn, "requires") != 0) continue;
            nreq++;
            if (ok || !feat_exists(home, fv)) continue;
            // The first that exists is the one a page without our run script inserts.
            ok = 1;
            if (!np_conf_home_path(resolved, sizeof(resolved), home, fv)) resolved[0] = 0;
        }
        if (!nreq) ok = 1;
        // one bit per button that can be used
        int button = type && strcmp(type, "button") == 0;
        if (button) {
            int b = 0;
            ok = 0;
            for (int at = 0; np_conf_next(rec, &at, &fn, &fv);) {
                if (strcmp(fn, "open") != 0 && strcmp(fn, "run") != 0) continue;
                if (feat_action_ready(home, fn, fv)) ok |= 1 << b;
                b++;
            }
        }
        len = snprintf(item, sizeof(item), "%s\"%s\":%d", i ? "," : "", rec->id, ok);
        if (len < 0 || len >= (int)sizeof(item) || !out_put(&ready, item, (size_t)len)) goto done;

        if (wrote++ && !out_put(&rows, ",", 1)) goto done;
        if (!out_put(&rows, "{k:", 3) || !out_jsstr(&rows, rec->id)) goto done;
        if (!out_put(&rows, ",l:", 3) || !out_jsstr(&rows, label ? label : "")) goto done;
        if (!out_put(&rows, ",on:", 4) || !out_jsstr(&rows, on ? on : "1")) goto done;
        if (!out_put(&rows, ",off:", 5) || !out_jsstr(&rows, off ? off : "")) goto done;
        if (!out_put(&rows, ",dep:", 5) || !out_jsstr(&rows, dep ? dep : "")) goto done;
        if (!out_put(&rows, ",d:", 3) || !out_jsstr(&rows, desc ? desc : "")) goto done;
        if (np_conf_get(rec, "group")) {
            if (!out_put(&rows, ",gr:", 4) || !out_jsstr(&rows, np_conf_get(rec, "group"))) goto done;
        }
        if (np_conf_get(rec, "graphics_backends")) {
            if (!out_put(&rows, ",gb:", 4) || !out_jsstr(&rows, np_conf_get(rec, "graphics_backends"))) goto done;
        }
        if (!feat_put_list(&rows, ",dn:[", rec, "description_on")) goto done;
        if (!feat_put_tr(&rows, rec, tr, ntr)) goto done;
        if (!feat_put_env(&rows, rec, home)) goto done;
        if (!feat_put_lists(&rows, ",cw:[", rec, "compatible_with", "tools")) goto done;
        if (!feat_put_list(&rows, ",ap:[", rec, "apps")) goto done;
        if (!feat_put_list(&rows, ",im:[", rec, "improves")) goto done;
        if (!feat_put_list(&rows, ",nf:[", rec, "needed_for")) goto done;
        if (!feat_put_list(&rows, ",va:[", rec, "variants")) goto done;
        // What the run script would have done, for a page that has to do it itself: the
        // dylib to insert, and whether anything here only our own runner can deliver.
        int pe = *resolved && inj && strcmp(inj, "1") == 0 ? feat_pe(resolved) : 0, windll = pe != 0;
        // Windows DLLs load through plugin-host.
        if (windll && !out_put(&rows, pe == 2 ? ",ar:3,rn:1" : ",ar:0,rn:1", 10)) goto done;
        if (!windll && *resolved && inj && strcmp(inj, "1") == 0) {
            char ar[16];
            int al = snprintf(ar, sizeof ar, ",ar:%d", feat_archs(resolved));
            if (!out_put(&rows, ",rq:", 4) || !out_jsstr(&rows, resolved)
                || !out_put(&rows, ar, (size_t)al)) goto done;
        }
        if (!windll && (np_conf_get(rec, "stage") || np_conf_get(rec, "stage32") || np_conf_get(rec, "overrides") || np_conf_get(rec, "patch")
             || np_conf_get(rec, "variants") || np_conf_get(rec, "launcher")
             || np_conf_get(rec, "prelaunch") || np_conf_get(rec, "postexit"))
            && !out_put(&rows, ",rn:1", 5)) goto done;
        if (np_conf_get(rec, "hide_crossover") && !out_put(&rows, ",hc:1", 5)) goto done;
        if (button) {
            int b = 0;
            if (!out_put(&rows, ",ba:[", 5)) goto done;
            for (int at = 0; np_conf_next(rec, &at, &fn, &fv);) {
                int run = strcmp(fn, "run") == 0, web = !run && strncmp(fv, "https://", 8) == 0;
                if (!run && strcmp(fn, "open") != 0) continue;
                if (b++ && !out_put(&rows, ",", 1)) goto done;
                if (run) {
                    if (!out_put(&rows, "{r:1}", 5)) goto done;
                    continue;
                }
                if (!web && !np_conf_home_path(resolved, sizeof(resolved), home, fv)) goto done;
                if (!out_put(&rows, "{op:", 4) || !out_jsstr(&rows, web ? fv : resolved)
                    || (web && !out_put(&rows, ",ow:1", 5)) || !out_put(&rows, "}", 1)) goto done;
            }
            if (!out_put(&rows, "]", 1) || !feat_put_list(&rows, ",bl:[", rec, "button")) goto done;
            // hides a 'fetch files/download files' row once the data that is fetched by toggling the row is present
            int named = 0, there = 1;
            for (int at = 0; np_conf_next(rec, &at, &fn, &fv);) {
                if (strcmp(fn, "missing") != 0) continue;
                named = 1;
                there &= feat_action_ready(home, "open", fv);
            }
            if (named && there && !out_put(&rows, ",ms:1", 5)) goto done;
        }
        if (np_conf_count(rec, "present") && !out_put(&rows, ",pr:1", 5)) goto done;
        unsigned on_for = np_defaults_plugin_bits((const char *)pd, pd_len, rec->id, strlen(rec->id));
        if (on_for && !out_put(&rows, on_for == 1 ? ",pd:1" : on_for == 2 ? ",pd:2" : ",pd:3", 5)) goto done;
        unsigned can = feat_default_bits(list, n, i, windll);
        if (can && !out_put(&rows, can == 1 ? ",de:1" : can == 2 ? ",de:2" : ",de:3", 5)) goto done;
        if (type) {
            if (!out_put(&rows, ",ty:", 4) || !out_jsstr(&rows, type)) goto done;
        }
        // Declared values serve a dropdown and a snapping slider alike.
        if (np_conf_get(rec, "choice")) {
            int c = 0;
            it = 0;
            if (!out_put(&rows, ",ch:[", 5)) goto done;
            while (np_conf_next(rec, &it, &fn, &fv)) {
                const char *lab;
                size_t vlen;
                if (strcmp(fn, "choice") != 0) continue;
                vlen = np_conf_choice(fv, &lab);
                if (c++ && !out_put(&rows, ",", 1)) goto done;
                if (!out_put(&rows, "{v:", 3) || !out_jsstrn(&rows, fv, vlen)) goto done;
                if (!out_put(&rows, ",l:", 3)) goto done;
                if (!(lab ? out_jsstr(&rows, lab) : out_jsstrn(&rows, fv, vlen))) goto done;
                if (!out_put(&rows, "}", 1)) goto done;
            }
            if (!out_put(&rows, "]", 1)) goto done;
            // One of the declared values, so it stays a string the slider can match.
            if (dflt) {
                if (!out_put(&rows, ",df:", 4) || !out_jsstr(&rows, dflt)) goto done;
            }
        } else if (type && strcmp(type, "slider") == 0) {
            const char *step = np_conf_get(rec, "step");
            const char *suffix = np_conf_get(rec, "suffix");
            if (!out_num(&rows, ",mn:", np_conf_get(rec, "min"))) goto done;
            if (!out_num(&rows, ",mx:", np_conf_get(rec, "max"))) goto done;
            if (step && !out_num(&rows, ",st:", step)) goto done;
            if (dflt && !out_num(&rows, ",df:", dflt)) goto done;
            if (suffix) {
                if (!out_put(&rows, ",sf:", 4) || !out_jsstr(&rows, suffix)) goto done;
            }
        }
        if (!out_put(&rows, "}", 1)) goto done;
    }
    if (!out_put(&ready, "}", 1) || !out_put(&rows, "]", 1)) goto done;
    *ready_out = out_take(&ready);
    *rows_out = out_take(&rows);
    ok_all = 1;
done:
    free(pd);
    free(ready.buf);
    free(rows.buf);
    np_conf_recs_free(list, n);
    np_conf_trs_free(tr, ntr);
    return ok_all;
}

static void feat_build(void) {
    const char *home = getenv("HOME");
    char *ready, *rows;

    g_feat_ready_done = 1;
    set_input(IN_READY, NULL);
    set_input(IN_FEATS, NULL);
    set_input(IN_SHOW_ALL, NULL);
    set_input(IN_FIX_NOTICES, NULL);
    if (!home) return;
    if (show_all_on(home)) set_input(IN_SHOW_ALL, strdup("1"));
    char hidden[2] = { (char)('0' + fix_notices_hidden(home)), 0 };
    set_input(IN_FIX_NOTICES, strdup(hidden));
    if (!feat_rows(home, &ready, &rows, NULL)) return;
    set_input(IN_READY, ready);
    set_input(IN_FEATS, rows);
}

void np_webpatch_set_show_all(int on) {
    set_input(IN_SHOW_ALL, strdup(on ? "1" : "0"));
}

void np_webpatch_set_fix_notices(int hidden) {
    char text[2] = { (char)('0' + (hidden & 3)), 0 };
    set_input(IN_FIX_NOTICES, strdup(text));
}

void np_webpatch_set_features(const char *ready, const char *rows) {
    set_input(IN_READY, strdup(ready ? ready : "{}"));
    set_input(IN_FEATS, strdup(rows ? rows : "[]"));
    g_feat_ready_done = 1;
    g_feat_pinned = 1;
}

// Runner variants are declared in the support directory's variants/*.conf and assembled by
// compat_run.sh at launch.
#define NP_VAR_STR  192

typedef struct {
    char name[NP_VAR_STR];
    char label[NP_VAR_STR];
    char variant[NP_VAR_STR];
    char src[1024];
    char dst[NP_VAR_STR];
    // NUL-separated, ended by an empty string.
    char *builds;
    char *removes;
    char *apps;
} np_var_t;

// The graphics backend whose folder a variant replaces, so the Graphics dropdown can offer it.
static const char *var_backend(const char *dst) {
    static const struct { const char *dir, *backend; } k[] = {
        { "lib/dxvk", "dxvk" }, { "lib/dxmt", "dxmt" }, { "lib/apple_gptk", "d3dmetal" },
    };
    while (dst[0] == '.' && dst[1] == '/') dst += 2;
    for (size_t i = 0; i < sizeof(k) / sizeof(k[0]); i++) {
        size_t n = strlen(k[i].dir);
        if (strncasecmp(dst, k[i].dir, n) == 0 && (dst[n] == 0 || dst[n] == '/')) return k[i].backend;
    }
    return NULL;
}

typedef struct {
    char tool[NP_WEBPATCH_BUILDS_MAX][NP_TOOL_NAME_MAX];
    char build[NP_WEBPATCH_BUILDS_MAX][NP_TOOL_NAME_MAX];
    char arch[NP_WEBPATCH_BUILDS_MAX][NP_TOOL_NAME_MAX];
    size_t count;
} var_tools_t;

static _Thread_local var_tools_t g_var_vt;

static void var_tools_fill(var_tools_t *vt, const char *const *names, const char *const *builds,
                           const char *const *archs, size_t count) {
    vt->count = 0;
    for (size_t i = 0; i < count && vt->count < NP_WEBPATCH_BUILDS_MAX; i++) {
        if (!names[i] || !*names[i] || !builds[i] || !*builds[i]) continue;
        if (!is_tool_name(names[i]) || !is_tool_name(builds[i])) continue;
        snprintf(vt->tool[vt->count], NP_TOOL_NAME_MAX, "%s", names[i]);
        snprintf(vt->build[vt->count], NP_TOOL_NAME_MAX, "%s", builds[i]);
        snprintf(vt->arch[vt->count], NP_TOOL_NAME_MAX, "%s", archs && archs[i] ? archs[i] : "");
        vt->count++;
    }
}

void np_webpatch_set_tool_builds(const char *const *names, const char *const *builds,
                                 const char *const *archs, size_t count) {
    if (!g_var_pinned) g_var_done = 0;
    var_tools_fill(&g_var_vt, names, builds, archs, count);
    // They passed is_tool_name, so they need no escaping.
    np_js_t j = js_alloc(g_var_vt.count * (2 * NP_TOOL_NAME_MAX + 8) + 3);
    js_put(&j, "[", 1);
    for (size_t i = 0; i < g_var_vt.count; i++) {
        if (i) js_put(&j, ",", 1);
        js_put(&j, "[\"", 2);
        js_puts(&j, g_var_vt.tool[i]);
        js_put(&j, "\",\"", 3);
        js_puts(&j, g_var_vt.build[i]);
        js_put(&j, "\"]", 2);
    }
    js_put(&j, "]", 1);
    set_input(IN_OUR_TOOLS, js_done(&j));
}

// A directory named for an architecture, such as x86_64-windows, only serves the tool
// that runs that architecture
static const char *var_arch_of(const char *dir) {
    static const char *const known[] = { "x86_64", "aarch64", "i386" };
    for (size_t i = 0; i < sizeof(known) / sizeof(*known); i++) {
        size_t n = strlen(known[i]);
        if (strncmp(dir, known[i], n) == 0 && (dir[n] == 0 || dir[n] == '-'))
            return known[i];
    }
    return NULL;
}

static int var_is_dir(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

// Whether a directory holds a regular file anywhere below it, dot entries aside, as
// compat_run.sh's find does. Bounded, since this runs while Steam waits for a page.
static int var_holds_file(const char *dir, int depth) {
    char path[2048];
    struct dirent *de;
    struct stat st;
    DIR *d;
    int found = 0;

    if (depth > 16 || !(d = opendir(dir))) return 0;
    while (!found && (de = readdir(d))) {
        if (de->d_name[0] == '.') continue;
        if (snprintf(path, sizeof(path), "%s/%s", dir, de->d_name) >= (int)sizeof(path)) continue;
        // find -type f in compat_run.sh never follows a link.
        if (lstat(path, &st) != 0) continue;
        if (S_ISREG(st.st_mode)) found = 1;
        else if (S_ISDIR(st.st_mode)) found = var_holds_file(path, depth + 1);
    }
    closedir(d);
    return found;
}

// ./lib/ and lib are the same place, as np_variant_norm in compat_run.sh reads them.
static void var_norm(char *out, size_t size, const char *a, const char *b) {
    char in[2048], *save = NULL;
    size_t n = 0;
    snprintf(in, sizeof(in), "%s/%s", a, b ? b : "");
    out[0] = 0;
    for (char *seg = strtok_r(in, "/", &save); seg; seg = strtok_r(NULL, "/", &save)) {
        if (strcmp(seg, ".") == 0) continue;
        n += (size_t)snprintf(out + n, n < size ? size - n : 0, "%s%s", n ? "/" : "", seg);
    }
}

static int var_wine_path(const char *p) {
    static const char *const own[] = { "bin/", "share/wine/", "lib/wine/", "lib64/wine/" };
    for (size_t i = 0; i < sizeof(own) / sizeof(*own); i++)
        if (strncasecmp(p, own[i], strlen(own[i])) == 0) return 1;
    return 0;
}

// Overwriting a file Wine ships ties a variant to its build. New files and DXMT or D3DMetal folders don't.
static int var_wine_hit(const np_var_t *v, const char *runner, const char *rel, int depth,
                        char *hit, size_t size) {
    char dir[2048], path[2048], land[2048], at[4096];
    struct dirent *de;
    struct stat st;
    DIR *d;
    int found = 0;

    if (depth > 16) return 0;
    snprintf(dir, sizeof(dir), "%s%s%s", v->src, *rel ? "/" : "", rel);
    if (!(d = opendir(dir))) return 0;
    while (!found && (de = readdir(d))) {
        if (de->d_name[0] == '.') continue;
        if (snprintf(path, sizeof(path), "%s%s%s", rel, *rel ? "/" : "", de->d_name) >= (int)sizeof(path)) continue;
        snprintf(at, sizeof(at), "%s/%s", v->src, path);
        if (lstat(at, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            found = var_wine_hit(v, runner, path, depth + 1, hit, size);
            continue;
        }
        if (!S_ISREG(st.st_mode)) continue;
        var_norm(land, sizeof(land), v->dst, path);
        if (!var_wine_path(land)) continue;
        snprintf(at, sizeof(at), "%s/CrossOver/%s", runner, land);
        if (stat(at, &st) == 0 && S_ISREG(st.st_mode)) {
            snprintf(hit, size, "%s", land);
            found = 1;
        }
    }
    closedir(d);
    return found;
}

static int var_has(const char *packed, const char *want) {
    for (const char *p = packed; *p; p += strlen(p) + 1)
        if (strcmp(p, want) == 0) return 1;
    return 0;
}

// The rule np_variant_fits in compat_run.sh applies, read from the top of src: files there
// land in dst, and each folder lands where dst has one of the same name. A folder named
// for an architecture only counts for the runner that runs it, or for FEX if it is i386 and
// dst has no arm64 folder, and a tree naming any architecture has to land one that counts.
static int var_fits(const np_var_t *v, const char *runner, const char *arch) {
    char path[2048], at[2048];
    struct dirent *de;
    struct stat st;
    DIR *d;
    int lands = 0, named = 0, matched = 0, native = 0;

    // CrossOver's lib/dxvk has no arm64 folder, FEX only loads its i386 DLLs
    if (snprintf(at, sizeof(at), "%s/CrossOver/%s", runner, v->dst) < (int)sizeof(at)
        && (d = opendir(at))) {
        while ((de = readdir(d))) {
            const char *a = var_arch_of(de->d_name);
            if (de->d_name[0] == '.' || !a || strcmp(a, arch) != 0) continue;
            if (snprintf(path, sizeof(path), "%s/%s", at, de->d_name) < (int)sizeof(path)
                && var_is_dir(path)) native = 1;
        }
        closedir(d);
    }

    if (!(d = opendir(v->src))) return 0;
    while ((de = readdir(d))) {
        const char *a;
        int here;
        if (de->d_name[0] == '.') continue;
        if (snprintf(path, sizeof(path), "%s/%s", v->src, de->d_name) >= (int)sizeof(path)) continue;
        if (lstat(path, &st) != 0) continue;
        if (S_ISREG(st.st_mode)) {
            if (snprintf(at, sizeof(at), "%s/CrossOver/%s", runner, v->dst) < (int)sizeof(at)
                && var_is_dir(at)) lands = 1;
            continue;
        }
        if (!S_ISDIR(st.st_mode) || !var_holds_file(path, 0)) continue;
        here = snprintf(at, sizeof(at), "%s/CrossOver/%s/%s", runner, v->dst, de->d_name)
               < (int)sizeof(at) && var_is_dir(at);
        if (here) lands = 1;
        if ((a = var_arch_of(de->d_name))) {
            named = 1;
            if (here && (strcmp(a, arch) == 0
                         || (!native && strcmp(arch, "aarch64") == 0 && strcmp(a, "i386") == 0)))
                matched = 1;
        }
    }
    closedir(d);
    // A remove lands when the runner has what it names.
    for (const char *r = v->removes; *r; r += strlen(r) + 1) {
        if (snprintf(at, sizeof(at), "%s/CrossOver/%s/%s", runner, v->dst, r) >= (int)sizeof(at)) continue;
        if (lstat(at, &st) == 0) lands = 1;
    }
    return lands && (!named || matched);
}

// APFS ignores case, so NTDLL.DLL is ntdll.dll.
static int var_bridge_path(const char *land, char *hit, size_t size) {
    static const char *const slots[] = { "x86_64", "i386", "aarch64" };
    static const char *const files[] = { "windows/ntdll.dll", "windows/lsteamclient.dll",
                                         "unix/ntdll.so", "unix/lsteamclient.so" };
    char p[256];

    for (size_t s = 0; s < sizeof(slots) / sizeof(*slots); s++)
        for (size_t f = 0; f < sizeof(files) / sizeof(*files); f++) {
            snprintf(p, sizeof(p), "lib/wine/%s-%s", slots[s], files[f]);
            if (strcasecmp(land, p) == 0) { snprintf(hit, size, "%s", p); return 1; }
        }
    return 0;
}

// A tree on a case-sensitive volume can't be probed by name, so every file gets read.
static int var_bridge_walk(const np_var_t *v, const char *rel, int depth, char *hit, size_t size) {
    char dir[2048], path[2048], land[2048], at[4096];
    struct dirent *de;
    struct stat st;
    DIR *d;
    int found = 0;

    if (depth > 16) return 0;
    snprintf(dir, sizeof(dir), "%s%s%s", v->src, *rel ? "/" : "", rel);
    if (!(d = opendir(dir))) return 0;
    while (!found && (de = readdir(d))) {
        if (de->d_name[0] == '.') continue;
        if (snprintf(path, sizeof(path), "%s%s%s", rel, *rel ? "/" : "", de->d_name) >= (int)sizeof(path)) continue;
        snprintf(at, sizeof(at), "%s/%s", v->src, path);
        if (lstat(at, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) found = var_bridge_walk(v, path, depth + 1, hit, size);
        else if (S_ISREG(st.st_mode)) {
            var_norm(land, sizeof(land), v->dst, path);
            found = var_bridge_path(land, hit, size);
        }
    }
    closedir(d);
    return found;
}

// ntdll.dll carries the Steam bridge patch and ntdll.so has to match it, so variants keep off both and off lsteamclient.
static int var_bridge_hit(const np_var_t *v, char *hit, size_t size) {
    char nd[2048], nr[2048];

    var_norm(nd, sizeof(nd), v->dst, NULL);
    for (const char *r = v->removes; *r; r += strlen(r) + 1) {
        var_norm(nr, sizeof(nr), nd, r);
        if (var_bridge_path(nr, hit, size)) return 1;
    }
    return var_bridge_walk(v, "", 0, hit, size);
}

// Ad-hoc signing can't carry these, and they sit in the signature blob as plain XML.
static int var_macho_restricted(const char *path) {
    static const char want[] = "<key>com.apple.developer.";
    struct stat st;
    uint32_t magic = 0;
    void *map;
    int fd, found = 0;

    if ((fd = open(path, O_RDONLY)) < 0) return 0;
    if (fstat(fd, &st) == 0 && st.st_size > 4 && read(fd, &magic, 4) == 4
        && (magic == 0xfeedfacf || magic == 0xcffaedfe || magic == 0xfeedface
            || magic == 0xcefaedfe || magic == 0xcafebabe || magic == 0xbebafeca)) {
        map = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
        if (map != MAP_FAILED) {
            found = memmem(map, (size_t)st.st_size, want, sizeof(want) - 1) != NULL;
            munmap(map, (size_t)st.st_size);
        }
    }
    close(fd);
    return found;
}

// The launch refuses these, so offering one is a row that only ever falls back.
static int var_apple_hit(const np_var_t *v, const char *runner, const char *rel, int depth,
                         char *hit, size_t size) {
    char dir[2048], path[2048], land[2048], at[4096];
    struct dirent *de;
    struct stat st;
    DIR *d;
    int found = 0;

    if (depth > 16) return 0;
    snprintf(dir, sizeof(dir), "%s%s%s", v->src, *rel ? "/" : "", rel);
    if (!(d = opendir(dir))) return 0;
    while (!found && (de = readdir(d))) {
        if (de->d_name[0] == '.') continue;
        if (snprintf(path, sizeof(path), "%s%s%s", rel, *rel ? "/" : "", de->d_name) >= (int)sizeof(path)) continue;
        snprintf(at, sizeof(at), "%s/%s", v->src, path);
        if (lstat(at, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            found = var_apple_hit(v, runner, path, depth + 1, hit, size);
            continue;
        }
        if (!S_ISREG(st.st_mode)) continue;
        var_norm(land, sizeof(land), v->dst, path);
        snprintf(at, sizeof(at), "%s/CrossOver/%s", runner, land);
        if (stat(at, &st) == 0 && S_ISREG(st.st_mode) && var_macho_restricted(at)) {
            snprintf(hit, size, "%s", land);
            found = 1;
        }
    }
    closedir(d);
    return found;
}

typedef struct { np_var_t *list; int count; const char *home; np_refused_t *why; } var_ctx_t;

static int var_add(char **list, size_t *len, const char *val) {
    size_t n = strlen(val) + 1;
    char *grown = realloc(*list, *len + n + 1);
    if (!grown) return 0;
    memcpy(grown + *len, val, n);
    *len += n;
    grown[*len] = 0;
    *list = grown;
    return 1;
}

static void var_free(np_var_t *v) {
    free(v->builds);
    free(v->removes);
    free(v->apps);
}

static const char *var_take(const np_conf_rec_t *rec, void *ctx, const char **detail) {
    var_ctx_t *vc = ctx;
    np_var_t *v = &vc->list[vc->count];
    const char *n, *val;
    size_t nb = 0, nr = 0, na = 0;
    int it = 0, ok = 1;

    memset(v, 0, sizeof(*v));
    if (!(v->builds = calloc(1, 1)) || !(v->removes = calloc(1, 1)) || !(v->apps = calloc(1, 1))) {
        var_free(v);
        return NP_CONF_NO_MEMORY;
    }
    snprintf(v->name, sizeof(v->name), "%s", rec->id);
    while (ok && np_conf_next(rec, &it, &n, &val)) {
        if (strcmp(n, "label") == 0) snprintf(v->label, sizeof(v->label), "%s", val);
        else if (strcmp(n, "variant") == 0) snprintf(v->variant, sizeof(v->variant), "%s", val);
        else if (strcmp(n, "src") == 0) {
            if (!np_conf_home_path(v->src, sizeof(v->src), vc->home, val)) {
                var_free(v);
                *detail = "src";
                return NP_CONF_BAD_VALUE;
            }
        } else if (strcmp(n, "dst") == 0) snprintf(v->dst, sizeof(v->dst), "%s", val);
        else if (strcmp(n, "build") == 0) ok = var_add(&v->builds, &nb, val);
        else if (strcmp(n, "remove") == 0) ok = var_add(&v->removes, &nr, val);
        else if (strcmp(n, "apps") == 0) ok = var_add(&v->apps, &na, val);
    }
    if (!ok) {
        var_free(v);
        return NP_CONF_NO_MEMORY;
    }
    if (!*v->label) snprintf(v->label, sizeof(v->label), "%s", v->name);
    if (!*v->variant) snprintf(v->variant, sizeof(v->variant), "%s", v->name);
    vc->count++;
    return NULL;
}

static void var_refused(const char *scope, const char *code, const char *detail, void *ctx) {
    NP_WARN("variants: %s refused, %s%s%s", scope, code, detail ? ":" : "", detail ? detail : "");
    refused_note(((var_ctx_t *)ctx)->why, scope, code, detail);
}

static void var_file(const char *shown, void *ctx) {
    refused_file(((var_ctx_t *)ctx)->why, shown);
}

static int var_load(const char *home, np_var_t *list, np_refused_t *why) {
    const np_conf_sink_t sink = { var_take, var_refused, var_file };
    var_ctx_t vc = { list, 0, home, why };
    char dir[2048], over[2048];

    np_support_path(dir, sizeof(dir), home, "variants");
    np_config_path(over, sizeof(over), home, "variants");
    np_conf_read_dirs(dir, over, NP_CONF_VARIANT, &sink, &vc);
    return vc.count;
}

static char *var_rows(const char *home, const var_tools_t *vt, int quiet, np_refused_t *why) {
    np_var_t *list = NULL;
    np_out_t rows = { 0 };
    char runners[2048];
    char *ret = NULL;
    int n = 0, wrote = 0;

    if (!home || !(list = calloc(NP_CONF_RECORDS_MAX, sizeof(*list)))) return NULL;
    n = var_load(home, list, why);
    np_support_path(runners, sizeof(runners), home, "runners");
    if (!out_put(&rows, "[", 1)) goto done;
    for (int i = 0; i < n; i++) {
        int fits = 0, unpinned = 0;
        char tools[NP_WEBPATCH_BUILDS_MAX * (NP_TOOL_NAME_MAX + 3) + 1] = "";
        char hit[2048];

        if (!*list[i].removes && !var_holds_file(list[i].src, 0)) {
            if (!quiet) NP_WARN("variants: %s holds no files at %s, not offered", list[i].name, list[i].src);
            continue;
        }
        if (var_bridge_hit(&list[i], hit, sizeof(hit))) {
            if (!quiet) NP_WARN("variants: %s would change %s, which carries NotProton's Steam bridge, not offered",
                    list[i].name, hit);
            continue;
        }
        for (size_t t = 0; t < vt->count; t++) {
            char runner[2048];
            if (*list[i].builds && !var_has(list[i].builds, vt->build[t])) continue;
            if (snprintf(runner, sizeof(runner), "%s/crossover-%s", runners, vt->build[t])
                >= (int)sizeof(runner)) continue;
            if (!var_fits(&list[i], runner, vt->arch[t])) continue;
            if (!*list[i].builds && var_wine_hit(&list[i], runner, "", 0, hit, sizeof(hit))) {
                if (!unpinned++ && !quiet)
                    NP_WARN("variants: %s replaces %s, which is Wine's own, and names no build, not offered there",
                            list[i].name, hit);
                continue;
            }
            if (var_apple_hit(&list[i], runner, "", 0, hit, sizeof(hit))) {
                if (!quiet) NP_WARN("variants: %s replaces %s, which holds an entitlement only Apple can sign for, not offered there",
                        list[i].name, hit);
                continue;
            }
            snprintf(tools + strlen(tools), sizeof(tools) - strlen(tools), "%s\"%s\"",
                     fits++ ? "," : "", vt->tool[t]);
        }
        if (wrote && !out_put(&rows, ",", 1)) goto done;
        if (!out_put(&rows, "{k:", 3) || !out_jsstr(&rows, list[i].name)) goto done;
        if (!out_put(&rows, ",l:", 3) || !out_jsstr(&rows, list[i].label)) goto done;
        if (!out_put(&rows, ",v:", 3) || !out_jsstr(&rows, list[i].variant)) goto done;
        const char *backend = var_backend(list[i].dst);
        if (backend && (!out_put(&rows, ",b:", 3) || !out_jsstr(&rows, backend))) goto done;
        // Tool names passed is_tool_name, so they need no escaping.
        if (!out_put(&rows, ",t:[", 4) || !out_put(&rows, tools, strlen(tools))) goto done;
        if (!out_put(&rows, "]", 1)) goto done;
        if (*list[i].apps) {
            if (!out_put(&rows, ",ap:[", 5)) goto done;
            for (const char *a = list[i].apps; *a; a += strlen(a) + 1)
                if ((a != list[i].apps && !out_put(&rows, ",", 1)) || !out_jsstr(&rows, a)) goto done;
            if (!out_put(&rows, "]", 1)) goto done;
        }
        if (!out_put(&rows, "}", 1)) goto done;
        wrote++;
        if (!fits && !quiet)
            NP_LOG("variants: %s fits no installed runner, so it is offered nowhere",
                   list[i].name);
    }
    if (!out_put(&rows, "]", 1)) goto done;
    ret = out_take(&rows);
done:
    free(rows.buf);
    for (int i = 0; i < n; i++) var_free(&list[i]);
    free(list);
    return ret;
}

static void var_build(void) {
    var_tools_t *vt = calloc(1, sizeof(*vt));

    g_var_done = 1;
    set_input(IN_VARS, NULL);
    if (!vt) return;
    *vt = g_var_vt;
    set_input(IN_VARS, var_rows(getenv("HOME"), vt, 0, NULL));
    free(vt);
}

// A check supplies the list rather than reading whatever an install happens to carry
void np_webpatch_set_variants(const char *rows) {
    set_input(IN_VARS, strdup(rows ? rows : "[]"));
    g_var_done = 1;
    g_var_pinned = 1;
}

static int out_json_keys(np_out_t *o, const char *js) {
    int in_str = 0;
    for (const char *p = js; *p; p++) {
        if (in_str) {
            if (!out_put(o, p, 1)) return 0;
            if (*p == '\\' && p[1]) {
                if (!out_put(o, ++p, 1)) return 0;
            } else if (*p == '"') {
                in_str = 0;
            }
            continue;
        }
        if (*p == '"') in_str = 1;
        if (!out_put(o, p, 1)) return 0;
        if (*p != '{' && *p != ',') continue;
        const char *k = p + 1, *e = k;
        while ((*e >= 'a' && *e <= 'z') || (*e >= 'A' && *e <= 'Z') || *e == '_') e++;
        if (e == k || *e != ':') continue;
        if (!out_put(o, "\"", 1) || !out_put(o, k, (size_t)(e - k)) || !out_put(o, "\"", 1))
            return 0;
        p = e - 1;
    }
    return 1;
}

// [ID, bits] for each plugin-defaults ID that isn't installed.
static int orphans_put(np_out_t *o, const char *home, const char *rows) {
    char path[1024], key[NP_CONF_ID_MAX + 8];
    size_t len = 0;
    int put = 0, ok = 1;

    np_support_path(path, sizeof path, home, NP_PLUGIN_DEFAULTS_FILE);
    uint8_t *text = np_read_file_max(path, NP_PLUGIN_DEFAULTS_MAX, NP_FILE_NOFOLLOW, &len);
    np_out_t seen = { 0 };
    if (!out_put(o, ",\"o\":[", 6)) ok = 0;
    for (size_t at = 0; ok && text && at < len;) {
        const char *line = (const char *)text + at, *nl = memchr(line, '\n', len - at), *id = memchr(line, ' ', len - at);
        size_t n = nl ? (size_t)(nl - line) : len - at;
        at += n + (nl ? 1 : 0);
        if (!id || id >= line + n) continue;
        id++;
        size_t idn = (size_t)(line + n - id);
        unsigned bits = np_defaults_plugin_bits((const char *)text, len, id, idn);
        if (!bits || idn >= NP_CONF_ID_MAX) continue;
        snprintf(key, sizeof key, "{k:\"%.*s\"", (int)idn, id);
        if (rows && strstr(rows, key)) continue;
        snprintf(key, sizeof key, "|%.*s|", (int)idn, id);
        if (seen.buf && (seen.buf[seen.len] = 0, strstr(seen.buf, key))) continue;
        char b[4] = { ',', (char)('0' + bits), ']', 0 };
        ok = out_put(&seen, key, strlen(key)) && (!put++ || out_put(o, ",", 1)) && out_put(o, "[", 1)
             && out_jsstrn(o, id, idn) && out_put(o, b, 3);
    }
    free(seen.buf);
    free(text);
    return ok && out_put(o, "]", 1);
}

char *np_webpatch_live_json(const char *const *names, const char *const *builds,
                            const char *const *archs, size_t count,
                            const char *const *mac_tools, size_t mac_count) {
    const char *home = getenv("HOME");
    var_tools_t *vt = calloc(1, sizeof(*vt));
    np_refused_t *why = calloc(1, sizeof(*why));
    char *ready = NULL, *rows = NULL, *vars = NULL, *modes = NULL, *ret = NULL;
    np_out_t o = { 0 };

    if (!home || !vt || !why) goto done;
    var_tools_fill(vt, names, builds, archs, count);
    if (!feat_rows(home, &ready, &rows, why) || !(vars = var_rows(home, vt, 1, why))) goto done;
    modes = display_modes_json();
    char hidden = (char)('0' + fix_notices_hidden(home));
    if (!out_put(&o, "{\"s\":", 5) || !out_put(&o, show_all_on(home) ? "1" : "0", 1)
        || !out_put(&o, ",\"h\":", 5) || !out_put(&o, &hidden, 1)
        || !out_put(&o, ",\"r\":", 5) || !out_put(&o, ready, strlen(ready))
        || !out_put(&o, ",\"f\":", 5) || !out_json_keys(&o, rows)
        || !out_put(&o, ",\"v\":", 5) || !out_json_keys(&o, vars)
        || !out_put(&o, ",\"modes\":", 9) || !out_put(&o, modes ? modes : "[]", modes ? strlen(modes) : 2)
        || !out_put(&o, ",\"x\":", 5) || !dismissed_put(&o, home, NP_DISMISSED_FIXES_FILE)
        || !out_put(&o, ",\"y\":", 5) || !dismissed_put(&o, home, NP_DISMISSED_MARKS_FILE)
        || !out_put(&o, ",\"e\":[", 6)) goto done;
    for (int i = 0; i < why->count && i < NP_REFUSED_SHOWN; i++)
        if ((i && !out_put(&o, ",", 1)) || !out_put(&o, "{\"s\":", 5) || !out_jsstr(&o, why->scope[i])
            || !out_put(&o, ",\"c\":", 5) || !out_jsstr(&o, why->code[i]) || !out_put(&o, "}", 1)) goto done;
    char total[24];
    snprintf(total, sizeof(total), "],\"en\":%d", why->count);
    if (!out_put(&o, total, strlen(total)) || !orphans_put(&o, home, rows) || !out_put(&o, ",\"m\":[", 6)) goto done;
    for (size_t i = 0; i < mac_count; i++)
        if ((i && !out_put(&o, ",", 1)) || !out_jsstr(&o, mac_tools[i])) goto done;
    if (!out_put(&o, "]}", 2)) goto done;
    ret = out_take(&o);
done:
    free(o.buf);
    free(ready);
    free(rows);
    free(vars);
    free(modes);
    free(vt);
    free(why);
    return ret;
}

static int out_expand(np_out_t *o, const char *replace, const np_cap_t *caps) {
    int gaps = 0;
    for (const char *r = replace; *r; r++) {
        const char *text = marker_text(*r);
        if (text) {
            if (!out_put(o, text, strlen(text))) return 0;
            continue;
        }
        int ci = cap_index((unsigned char)*r);
        if (ci < 0) {
            if (!out_put(o, r, 1)) return 0;
        } else {
            if (ci == NP_CAP_BYTES && (ci += gaps++) >= NP_CAP_MAX) return 0;
            if (!caps[ci].at) return 0;
            if (!out_put(o, caps[ci].at, caps[ci].len)) return 0;
        }
    }
    return 1;
}

// Finds the launch options set before %command%.
#define NP_CX_LAUNCH_PARSE \
    "E=(()=>{let i=0,c=[];const cs=[c]," \
    "qs=x=>{while(i<o.length&&o[i]!==x)i+=x!==\"'\"&&o[i]==='\\\\'?2:1;i++}," \
    "nest=(a,b)=>{for(let d=1;i<o.length&&d;){const x=o[i++];" \
    "if(x==='\\\\')i++;else if(\"'\\\"`\".includes(x))qs(x);else if(x===a)d++;else if(x===b)d--}}," \
    "wd=()=>{const s=i;let v=\"\",q=0,l=1;while(i<o.length){const x=o[i];" \
    "if(q===39){if(x===\"'\")q=0;else v+=x;i++;continue}" \
    "if(x==='\\\\'){const n=o[i+1]||\"\";if(q&&!'\"\\\\$`\\n'.includes(n)){v+=x;i++;continue}" \
    "if(n!=='\\n')v+=n;i+=2;continue}" \
    "if(x==='\"'){q=q?0:34;i++;continue}" \
    "if(!q&&' \\t\\n;&|<>()'.includes(x))break;" \
    "if(!q&&x===\"'\"){q=39;i++;continue}" \
    "if(x==='`'){l=0;i++;qs(x);continue}" \
    "if(x==='$'){l=0;const n=o[i+1];if(n==='('||n==='{'){i+=2;nest(n,n==='('?')':'}');continue}}" \
    "v+=x;i++}return{start:s,end:i,value:l?v:null}};" \
    "while(i<o.length){const x=o[i],r=/^(<<-|<<|>>|<&|>&|<>|>\\||&>>|&>|<|>)/.exec(o.slice(i));" \
    "if(x===' '||x==='\\t')i++;" \
    "else if(x==='\\\\'&&o[i+1]==='\\n')i+=2;" \
    "else if(x==='#')while(i<o.length&&o[i]!=='\\n')i++;" \
    "else if(r)i+=r[0].length;" \
    "else if(';&|\\n()'.includes(x)){i++;cs.push(c=[])}" \
    "else{const w=wd();if(!c.length&&/^(if|then|else|elif|do|while|until|!|\\{)$/" \
    ".test(o.slice(w.start,w.end)))cs.push(c=[]);else c.push(w)}}" \
    "const m=w=>/%command%/i.test(o.slice(w.start,w.end)),G=cs.find(c=>c.some(m));" \
    "if(!G)return{p:0,e:[]};" \
    /* "env FOO=bar %command%" is how a launch option carries a variable here, since Steam
       runs /usr/bin/env, which assigns and then execs. Reading from after that word is
       what lets the panel see those values, and write a new one inside the env call
       rather than in front of it, where it would travel as an argument. */ \
    "const ev=w=>/^(\\/usr\\/bin\\/)?env$/.test(o.slice(w.start,w.end))," \
    "as=w=>/^[A-Za-z_]\\w*=/.test(o.slice(w.start,w.end))," \
    "b=G.length>1&&ev(G[0])&&(as(G[1])||m(G[1]))?1:0," \
    "n=G.slice(b).findIndex(w=>m(w)||!as(w));" \
    "return{p:G[b].start,e:G.slice(b,n<0?G.length:b+n),ev:1===b,w:b?G[0]:null,c:G.find(m)}})(),"

// Rewrites KEY=value entries before %command% and leaves the rest of the text byte for byte.
#define NP_CX_LAUNCH \
    "(o,id)=>{const " NP_CX_LAUNCH_PARSE \
    "g=k=>{const p=E.e.filter(w=>o.startsWith(k+\"=\",w.start)).pop();" \
    "return p?(p.value===null?o.slice(p.start+k.length+1,p.end):p.value.slice(k.length+1)):\"\"}," \
    "qv=v=>/^[\\w.,:=\\/+@%-]*$/.test(v)?v:\"'\"+v.replace(/'/g,\"'\\\\''\")+\"'\"," \
    /* withEnv writes "/usr/bin/env NAME=value %command%", the form that carries a variable
       without our launch hook re-handing the command to a shell. */ \
    "s=(ps,withEnv)=>{const add=ps.filter(p=>p[1]).map(p=>p[0]+\"=\"+qv(p[1])).join(\" \");" \
    "const cmd=/%command%/i.test(o),NV=\"/usr/bin/env\"," \
    "lead=withEnv&&!(E.ev&&cmd)?NV+\" \":\"\";let r;" \
    "if(!cmd){if(!add)return;r=lead+add+\" %command%\"+(o.trim()?\" \"+o:\"\")}" \
    "else{let at=E.p;const gone=w=>ps.some(p=>o.startsWith(p[0]+\"=\",w.start));" \
    "r=o.slice(0,E.w?E.w.start:at)+(E.w&&(add||!E.e.every(gone))?NV+o.slice(E.w.end,at):\"\")" \
    "+(add?lead+add+\" \":\"\");" \
    "E.e.forEach(w=>{if(gone(w)){" \
    "r+=o.slice(at,w.start);at=w.end;while(o[at]===\" \"||o[at]===\"\\t\")at++}});r+=o.slice(at)}" \
    "SteamClient.Apps.SetAppLaunchOptions(id,r.trim()===\"%command%\"?\"\":r)};" \
    "return{g,s,k:E.e.map(w=>o.slice(w.start,w.end).split(\"=\")[0]),c:E.c}}"

// The chosen program replaces the argument after waitforexitandrun and starts in its own folder, which Mod Engine 2's .bat needs. Other verbs run unchanged.
#define NP_CX_TARGET \
    "(o,id,home)=>{" \
    "const q=v=>\"'\"+v.replace(/'/g,\"'\\\\''\").replace(/%(?=command%)/gi,\"%'\\\"\\\"'\")+\"'\"," \
    "h=\"sh -c \"+q('exe=$1 dir=$2 found= prev=; shift 2; for arg in \"$@\"; do shift; '+" \
    "'if [ -z \"$found\" ] && [ \"$prev\" = waitforexitandrun ]; then arg=$exe found=1; fi; prev=$arg; set -- \"$@\" \"$arg\"; done; '+" \
    "'if [ \"$found\" ]; then cd \"${dir:-${exe%/*}/}\" || exit; fi; exec \"$@\"')+\" sh \"," \
    "at=o.indexOf(h)," \
    "m=at<0?null:/^('(?:[^']|'\\\\''|'\"\"')*') ('(?:[^']|'\\\\''|'\"\"')*') %command%/.exec(o.slice(at+h.length))," \
    "rd=v=>v.slice(1,-1).replace(/'\\\\''|'\"\"'/g,x=>x[1]===\"\\\\\"?\"'\":\"\")," \
    "b=m?o.slice(0,at)+\"%command%\"+o.slice(at+h.length+m[0].length):o;" \
    "return{home,ex:m?rd(m[1]):\"\",sd:m?rd(m[2]):\"\",write:(e,d)=>{" \
    "const B=/%command%/i.test(b)?b:\"%command%\"+(b.trim()?\" \"+b:\"\"),c=MSCXLaunch(B,id).c;" \
    "if(!c||!/^%command%$/i.test(B.slice(c.start,c.end)))return;" \
    "const r=B.slice(0,c.start)+(e?h+q(e)+\" \"+q(d)+\" %command%\":\"%command%\")+B.slice(c.end);" \
    "SteamClient.Apps.SetAppLaunchOptions(id,r.trim()===\"%command%\"?\"\":r)}}}"

#define NP_PATH_SPLIT "/:(?!(?<=(?:^|[:;\\\\])[A-Za-z]:)[\\\\/])/"

#define NP_CX_PLUGIN_DEFAULTS "(f=>{const m=globalThis.MSCXPluginDefaults;return m&&f.k in m?m[f.k]:f.pd||0})"
#define NP_CX_DEFAULT_ON \
    "((f,bit,app)=>!!(f.de&bit)&&!!(" NP_CX_PLUGIN_DEFAULTS "(f)&bit)&&(!f.ap||!app||f.ap.includes(String(app))))"

#define NP_CX_PICK \
    "(t,n)=>{const o=t.strLaunchOptions||\"\",mac=(globalThis.MSCXLive?.m||[]).indexOf(n)>=0;" \
    "if(!mac&&" NP_FEX_TOOLS ".indexOf(n)<0||/[<>\\n]|\\$'/.test(o))return;" \
    "const L=MSCXLaunch(o,t.unAppID),F=globalThis.MSCXLive?.f||[]," \
    "fl=(" NP_TOOL_FLAVORS ".find(x=>x[0]===n)||[0,\"\"])[1]," \
    "fr=p=>\"*\"===p.slice(-1)?n.startsWith(p.slice(0,-1))||!!fl&&fl.startsWith(p.slice(0,-1)):p===n||p===fl," \
    "cw=(f,d=0)=>f&&f.cw||f&&f.dep&&d<32&&cw(F.find(x=>x.k===f.dep),d+1)||[\"rosetta\",\"fex\"]," \
    "dm=!!(" NP_CX_BUILDS ".find(x=>x.id===n)||{}).dm," \
    "M=new Map,gt=k=>M.has(k)?M.get(k):L.g(k)," \
    "sp=v=>v.split(" NP_PATH_SPLIT "),put=(k,x)=>{const c=sp(gt(k)).filter(y=>y&&y!==x);c.push(x);M.set(k,c.join(\":\"))};" \
    "mac&&F.forEach(f=>{if(f.rn||!cw(f).some(fr))return;const v=L.g(f.k);if(!v)return;" \
    "if(f.ty){const k=f.k.replace(/^NOTPROTON_ENV_/,\"\");k!==f.k&&!L.g(k)&&M.set(k,v);return}" \
    "if(v!==f.on||!(f.rq||(f.ev||[]).length)||f.rq&&f.ar===0)return;f.rq&&put(\"NOTPROTON_PLUGIN_LIBS\",f.rq);" \
    "(f.ev||[]).forEach(e=>{const k=e.slice(0,e.indexOf(\"=\")),x=e.slice(e.indexOf(\"=\")+1);" \
    "/_PATH$/.test(k)?put(k,x):M.set(k,x)})});" \
    "const ks=L.k.filter(k=>mac?/^(NOTPROTON_(?!PLUGIN_LIBS$)\\w+|CX_GRAPHICS_BACKEND|MTL_HUD_ENABLED|D3DM_ENABLE_METALFX" \
    "|DXMT_ENABLE_NVEXT|ROSETTA_ADVERTISE_AVX|WINEMSYNC|DXMT_METALFX_SPATIAL_SWAPCHAIN|DXMT_CONFIG" \
    "|FEX_X87REDUCEDPRECISION|CX_X86_EMULATOR)$/.test(k)&&!F.some(f=>f.k===k&&" NP_CX_DEFAULT_ON "(f,2,t.unAppID)&&L.g(k)===(f.off||\"0\"))" \
    ":k===\"ROSETTA_ADVERTISE_AVX\"||!dm&&(/^D3DM_[A-Z0-9_]*$/.test(k)" \
    "||k===\"CX_GRAPHICS_BACKEND\"&&L.g(k)===\"d3dmetal\"));" \
    "(ks.length||M.size)&&L.s(ks.map(k=>[k,\"\"]).concat([...M]),mac?1:0)}"

// The picker refetches after the client's state notification, by which point the mapping
// has changed, so a new selection here is when the prefix row asks again.
#define NP_CX_TOOL_QUERY \
    "(r,id)=>{const q=r[0].data;if(id&&q){const k=q.selected_tool_identifier+\"|\"+q.default_tool_identifier," \
    "M=globalThis.MSCXSeen||(globalThis.MSCXSeen=new Map);" \
    "M.has(id)&&M.get(id)!==k&&queueMicrotask(()=>globalThis.dispatchEvent?.(new CustomEvent(\"mscxstate\",{detail:id})));" \
    "M.set(id,k);const a=(q.tools||[]).find(x=>x.is_active)," \
    "n=a?a.name===\"" NP_COMPAT_TOOL_NONE "\"?\"\":a.name:q.selected_tool_identifier||q.default_tool_identifier?void 0:\"\"," \
    "A=globalThis.MSCXActive||(globalThis.MSCXActive=new Map);" \
    "A.has(id)&&A.get(id)===n||(A.set(id,n),queueMicrotask(()=>globalThis.dispatchEvent?.(new CustomEvent(\"mscxtool\"))))}return[r[0],v=>{r[1](v);const d=r[0].data;if(!id||!d)return;" \
    "const n=v||d.default_tool_identifier||\"" NP_FALLBACK_TOOL "\",a=(d.aliases||[]).find(x=>x.alias===n)," \
    "t=globalThis.appDetailsStore?.GetAppDetails(id);t&&MSCXPick(t,a?a.current_tool_name:n)}]}"

// CrossOver options panel. Not in great shape, but it'll do
#define NP_WEB_IS_ZH \
    "(()=>{const l=(globalThis.document?.documentElement?.lang||" \
    "globalThis.navigator?.language||\"\").toLowerCase().replace(/_/g,\"-\");" \
    "return /^(zh(-hans(-[a-z0-9]+)*|-cn|-sg)?|schinese)$/.test(l)})()"

#define NP_WEB_IS_IT \
    "(()=>{const l=(globalThis.document?.documentElement?.lang||" \
    "globalThis.navigator?.language||\"\").toLowerCase().replace(/_/g,\"-\");" \
    "return /^(it(-[a-z0-9]+)*|italian)$/.test(l)})()"

// Keep in sync with PluginConf.pick.
#define NP_WEB_TR \
    "(tr=>{if(!tr)return;const l=(globalThis.document?.documentElement?.lang||" \
    "globalThis.navigator?.language||\"\").toLowerCase().replace(/_/g,\"-\")," \
    "S={schinese:\"zh-hans\",tchinese:\"zh-hant\",japanese:\"ja\",koreana:\"ko\",thai:\"th\"," \
    "bulgarian:\"bg\",czech:\"cs\",danish:\"da\",german:\"de\",english:\"en\",spanish:\"es\"," \
    "latam:\"es-419\",greek:\"el\",french:\"fr\",italian:\"it\",indonesian:\"id\",hungarian:\"hu\"," \
    "dutch:\"nl\",norwegian:\"nb\",polish:\"pl\",portuguese:\"pt\",brazilian:\"pt-br\"," \
    "romanian:\"ro\",russian:\"ru\",finnish:\"fi\",swedish:\"sv\",turkish:\"tr\",vietnamese:\"vi\"," \
    "ukrainian:\"uk\",arabic:\"ar\"}," \
    "t=(S[l]||l).replace(/^zh$/,\"zh-hans\").replace(/^zh-(cn|sg)(?=-|$)/,\"zh-hans\")" \
    ".replace(/^zh-(tw|hk|mo)(?=-|$)/,\"zh-hant\");" \
    "for(let p=t;p&&p!==\"zh\";p=p.slice(0,Math.max(p.lastIndexOf(\"-\"),0)))" \
    "for(const q of[p,p.replace(/^nb(?=-|$)/,\"no\"),p.replace(/^no(?=-|$)/,\"nb\")])" \
    "if(tr[q]!==undefined)return tr[q];" \
    "const b=t.split(\"-\")[0];if(b!==\"zh\")for(const k in tr)if(k.split(\"-\")[0]===b)return tr[k]})"

#define NP_WEB_TEXT(EN, ZH, IT) \
    "(" NP_WEB_IS_ZH "?\"" ZH "\":" NP_WEB_IS_IT "?\"" IT "\":\"" EN "\")"

#define NP_WEB_EN(S) NP_WEB_TEXT(S, S, S)

// Equal width digits keep dates and resolutions aligned.
#define NP_TABULAR_OPTIONS(RT, OPTS) \
    OPTS ".map(o=>({...o,label:(0," RT ".jsx)(\"span\",{style:{fontVariantNumeric:\"tabular-nums\"},children:o.label})}))"

#define NP_CX_REFUSED_ROW(RT, BARREL) \
    "(()=>{const EB=globalThis.MSCXLive||{},EL=EB.e||[],EN=+EB.en||0;if(!EN)return null;" \
    "const T={\"unknown-field\":" NP_WEB_EN("%s is not a field that this version of NotProton recognizes") "," \
    "\"empty-value\":" NP_WEB_EN("%s has no value") "," \
    "\"tab-in-value\":" NP_WEB_EN("%s has an unsupported character as its value") "," \
    "\"duplicate-field\":" NP_WEB_EN("%s is duplicated") "," \
    "\"limit\":" NP_WEB_EN("%s is duplicated too many times") "," \
    "\"row-too-long\":" NP_WEB_EN("The row is too long") "," \
    "\"missing-required\":" NP_WEB_EN("%s is missing") "," \
    "\"bad-value\":" NP_WEB_EN("%s has an invalid value") "," \
    "\"bad-type\":" NP_WEB_EN("%s is not a row type that NotProton supports") "," \
    "\"slider-shape\":" NP_WEB_EN("The slider's values are invalid") "," \
    "\"not-for-type\":" NP_WEB_EN("%s can't be used on this type of row") "," \
    "\"button-shape\":" NP_WEB_EN("Each button needs its own text, and a row can have up to four") "," \
    "\"bad-default\":" NP_WEB_EN("\\u201cdefault\\u201d has an invalid value") "," \
    "\"bad-id\":" NP_WEB_EN("The ID is invalid") "," \
    "\"duplicate-id\":" NP_WEB_EN("Another plugin uses this ID") "," \
    "\"unreadable\":" NP_WEB_EN("The file cannot be read") "," \
    "\"line-too-long\":" NP_WEB_EN("A line is over 2048 bytes") "," \
    "\"no-header\":" NP_WEB_EN("The file doesn't start with a header") "}," \
    "w=x=>{const i=x.c.indexOf(\":\"),c=i<0?x.c:x.c.slice(0,i),d=i<0?\"\":x.c.slice(i+1);" \
    "if(\"limit\"===c&&!d)return " NP_WEB_EN("There are too many plugin rows") ";" \
    "const t=T.hasOwnProperty(c)?T[c].replace(\"%s\",()=>\"\\u201c\"+d+\"\\u201d\"):x.c;return x.s+\": \"+t}," \
    "L=[...new Set(EL.map(w))].concat(EN>EL.length?[" NP_WEB_EN("and %d more") ".replace(\"%d\",EN-EL.length)]:[]);" \
    "return(0," RT ".jsx)(" BARREL ".D0,{label:1===EN?" NP_WEB_EN("A plugin was not loaded") ":" \
    NP_WEB_EN("%d plugins were not loaded") ".replace(\"%d\",EN)," \
    "description:L.map((t,i)=>(0," RT ".jsx)(\"div\",{children:t},i))},\"refused\")})()"

#define NP_FIX_MARK_DESC "By default, a plugin in a game's Compatibility pane shows an alert if its author specified that the game needs it to work correctly, or that it fixes issues with the game. This option turns those alerts off."

#define NP_COMPAT_HINT NP_WEB_TEXT( \
    "Enable CrossOver under Properties > Compatibility to install and run the Windows version.", \
    "请在“属性 > 兼容性”中启用 CrossOver，以安装并运行 Windows 版本。", \
    "Abilita CrossOver in Propriet\\u00e0 > Compatibilit\\u00e0 per installare e avviare la versione Windows.")

#define NP_IMAGE_FILES_LABEL NP_WEB_TEXT( \
    "Image Files (*.tga,*.png,*.exe)", "图像文件 (*.tga,*.png,*.exe)", "File immagine (*.tga,*.png,*.exe)")

#define NP_LIBRARY_WINDOWS_HINT NP_WEB_TEXT( \
    "Show only games that run on Windows and do not have a macOS version", \
    "Show only games that run on Windows and do not have a macOS version", \
    "Mostra solo i giochi che funzionano su Windows e non hanno una versione macOS")

#define NP_LIBRARY_WINDOWS_SUMMARY NP_WEB_TEXT( \
    "Runs on Windows, no Mac OS version", \
    "Runs on Windows, no Mac OS version", \
    "Funziona su Windows, nessuna versione macOS")

// Rebuild row in the CrossOver panel. Chinese waits for a translator.
// The row is redrawn on every poll, so the bar keeps its phase from when the rebuild started
// instead of restarting on each redraw.
#define NP_PREFIX_NEED NP_WEB_TEXT("Switching to this compatibility tool requires a prefix rebuild. Rebuild now?", "Switching to this compatibility tool requires a prefix rebuild. Rebuild now?", "Per passare a questo strumento di compatibilit\\u00e0 bisogna ricostruire il prefisso. Ricostruirlo ora?")
#define NP_PREFIX_BACKUP NP_WEB_TEXT("Backup & Rebuild Prefix", "Backup & Rebuild Prefix", "Backup e ricostruisci prefisso")
#define NP_PREFIX_REBUILD NP_WEB_TEXT("Rebuild Prefix", "Rebuild Prefix", "Ricostruisci prefisso")
#define NP_PREFIX_RUNNING NP_WEB_TEXT("Quit the game to rebuild.", "Quit the game to rebuild.", "Chiudi il gioco per ricostruire il prefisso.")
#define NP_PREFIX_SETUP NP_WEB_TEXT("Rebuilding prefix\\u2026", "Rebuilding prefix\\u2026", "Ricostruzione del prefisso\\u2026")
#define NP_PREFIX_COPY NP_WEB_TEXT("Copying your files\\u2026", "Copying your files\\u2026", "Copia dei tuoi file\\u2026")
#define NP_PREFIX_FINISH NP_WEB_TEXT("Finishing\\u2026", "Finishing\\u2026", "Ultimi passaggi\\u2026")
#define NP_PREFIX_DONE NP_WEB_TEXT("Prefix rebuilt.", "Prefix rebuilt.", "Prefisso ricostruito.")
#define NP_PREFIX_DONE_BACKUP NP_WEB_TEXT("Prefix rebuilt. A backup of the original is in NotProton's Prefixes view.", "Prefix rebuilt. A backup of the original is in NotProton's Prefixes view.", "Prefisso ricostruito. Il backup dell'originale \\u00e8 nella sezione Prefissi di NotProton.")
#define NP_PREFIX_FAILED NP_WEB_TEXT("Prefix rebuild failed!", "Prefix rebuild failed!", "Ricostruzione del prefisso non riuscita.")
#define NP_PREFIX_LOG NP_WEB_TEXT("Open Log", "Open Log", "Apri registro")
#define NP_PREFIX_APP NP_WEB_TEXT("Couldn't find the NotProton app. Move NotProton to Applications, open it and click Install again.", "Couldn't find the NotProton app. Move NotProton to Applications, open it and click Install again.", "App NotProton non trovata. Sposta NotProton in Applicazioni, aprila e fai di nuovo clic su Installa.")

#define NP_CX_PREFIX_ROW \
    "globalThis.MSCXPrefixRow=(e,id)=>{if(e.npApp===id)return;e.npStop&&e.npStop();e.npApp=id;let ter" \
    "m='',busy=0,timer=0,t0=0,stopped=0,live=0;const T={need:" \
    NP_PREFIX_NEED \
    ",backup:" \
    NP_PREFIX_BACKUP \
    ",rebuild:" \
    NP_PREFIX_REBUILD \
    ",running:" \
    NP_PREFIX_RUNNING \
    ",setup:" \
    NP_PREFIX_SETUP \
    ",copy:" \
    NP_PREFIX_COPY \
    ",finish:" \
    NP_PREFIX_FINISH \
    ",done:" \
    NP_PREFIX_DONE \
    ",doneBackup:" \
    NP_PREFIX_DONE_BACKUP \
    ",failed:" \
    NP_PREFIX_FAILED \
    ",log:" \
    NP_PREFIX_LOG \
    ",app:" \
    NP_PREFIX_APP \
    "},el=(tag,cls,txt)=>{const n=e.ownerDocument.createElement(tag);if(cls)n.className=cls;if(txt!=n" \
    "ull)n.textContent=txt;return n},btn=(txt,main,off,on)=>{const b=el('button','MSCXBtn'+(main?' MS" \
    "CXMain':''),txt);b.disabled=!!off;b.onclick=on;return b},call=r=>MSCXRoute(r,id).then(j=>JSON.pa" \
    "rse(j||'{}')),refresh=()=>{if(stopped)return;if(!e.isConnected||e.npApp!==id)return stop();return MSCXRoute('NotProton.PrefixState#1',id).t" \
    "hen(j=>draw(JSON.parse(j))).catch(()=>{if(stopped||!e.isConnected||e.npApp!==id)return;clearTimeout(timer);if(busy||live)timer=setTimeout(refresh,500);else e.style.display='none'})},start=r=>{term='';busy=1;t0=Date.now();draw(null);cal" \
    "l(r).then(j=>{j.error==='spawn'&&(term='failed')},()=>0).finally(()=>{busy=0;refresh()})},pair=off=>{const r=el('div','MSCXBtns');r.app" \
    "end(btn(T.backup,1,off,()=>start('NotProton.BackupAndRebuildPrefix#1')),btn(T.rebuild,0,off,()=>" \
    "start('NotProton.RebuildPrefix#1')));return r},draw=s=>{if(stopped||!e.isConnected||e.npApp!==id)return;clearTimeout(timer);live=0;const ph=s?s.rebuild" \
    ":'',k=[];if(ph==='done'||ph==='done-backup'||ph==='failed')term=ph;s&&s.needsRebuild&&term!=='failed'&&(term='');if(busy||ph==='setup'||ph==='" \
    "copy'||ph==='finish'){k.push(el('div','',ph==='copy'?T.copy:ph==='finish'?T.finish:T.setup));con" \
    "st b=el('div','MSCXBar');t0||(t0=Date.now());const m=el('div','');m.style.animationDelay=-((Date.now()-t0)%1200)+'ms';b.append(m);k.push(b);live=1;timer=setTimeout(refresh,500)}else if((t0=0)||" \
    "term==='failed'){k.push(el('div','',T.failed));const r=el('div','MSCXBtns');r.append(btn(T.log,0" \
    ",0,()=>call('NotProton.OpenPrefixLog#1').catch(()=>0)));k.push(r);s&&s.needsRebuild&&s.app&&!s.r" \
    "unning&&k.push(pair(0))}else if(term)k.push(el('div','',term==='done-backup'?T.doneBackup:T.done" \
    "));else if(s&&s.needsRebuild){if(!s.app)k.push(el('div','',T.app));else{k.push(el('div','',s.run" \
    "ning?T.running:T.need),pair(s.running));s.running&&(timer=setTimeout(refresh,3e3))}}e.replaceChi" \
    "ldren(...k);e.style.display=k.length?'':'none'};e.style.flexDirection='column';e.style.gap='8px'" \
    ";e.style.display='none';const on=v=>{if(!e.isConnected)return e.npStop();v.detail===id&&!busy&&(" \
    "term='',refresh())};const stop=e.npStop=()=>{stopped=1;clearTimeout(timer);observer?.disconnect();globalThis.removeEventListener?.('mscxstat" \
    "e',on)};const observer=globalThis.MutationObserver?new globalThis.MutationObserver(()=>{if(!e.isConnected)stop()}):null;observer?.observe(e.ownerDocument,{childList:true,subtree:true});globalThis.addEventListener?.('mscxstate',on);refresh()};"


#define NP_CX_OPTIONS_CSS \
    "\".MSCXPanel{margin-top:10px}" \
    ".MSCXPanel .MSCXRow{display:flex;flex-direction:row;padding:9px;margin:0;" \
    "font-size:14px;line-height:18px;color:#dfe3e6;background:rgba(59,63,72,.5);border-radius:3px}" \
    ".MSCXPanel .MSCXRow:hover{box-shadow:0 6px 8px 0 rgba(0,0,0,.16)}" \
    ".MSCXPanel .MSCXRowDesc{flex-wrap:wrap;align-items:center}" \
    ".MSCXPanel .MSCXRowDesc>:last-child{flex-basis:100%}" \
    ".MSCXNoBottomGap{margin-bottom:0}" \
    ".DesktopUI .MSCXSetBtn,.MSCXSetBtn.DesktopUI{color:#dfe3e6;background-color:rgba(59,63,72,.5);" \
    "padding:8px 14px;font-size:13px;line-height:18px}" \
    "@media(prefers-contrast: more){.DesktopUI .MSCXSetBtn,.MSCXSetBtn.DesktopUI{background:#000;color:#fff}}" \
    ".DesktopUI .MSCXPanel button[role=combobox].DialogButton{padding:8px 14px;" \
    "font-size:13px!important;line-height:18px!important}" \
    ".MSCXBtns{display:flex;gap:8px;white-space:nowrap}" \
    ".MSCXRecDesc{display:flex;flex-direction:column;gap:4px}.MSCXRecList{color:#dfe3e6}.MSCXRecGap{margin-top:10px}.MSCXRecWhy{padding-left:12px}" \
    ".MSCXPanel .MSCXNeedRow{box-shadow:inset 3px 0 0 #1a9fff;padding-left:12px}" \
    ".MSCXNeedHide{margin-left:8px;color:#1a9fff;cursor:pointer;white-space:nowrap}.MSCXNeedHide:hover{text-decoration:underline}" \
    ".DesktopUI .MSCXSetBtn.MSCXApply,.MSCXSetBtn.MSCXApply.DesktopUI{color:#fff;background-color:#1a9fff}" \
    ".DesktopUI .MSCXSetBtn.MSCXApply:hover,.MSCXSetBtn.MSCXApply.DesktopUI:hover{background-color:#47b4ff}" \
    ".MSCXBtn{background:#3d4450;color:#fff;border:none;border-radius:2px;padding:6px 14px;" \
    "font-size:14px;cursor:pointer}.MSCXBtn:hover{background:#4c5361}" \
    ".MSCXBtn.MSCXMain{background:#1a9fff}.MSCXBtn.MSCXMain:hover{background:#47b4ff}" \
    ".MSCXBtn:disabled{opacity:.5;cursor:default}" \
    ".MSCXBtn:focus-visible{outline:2px solid #fff;outline-offset:1px}" \
    ".MSCXBar{position:relative;align-self:stretch;width:100%;height:4px;overflow:hidden;" \
    "border-radius:2px;background:rgba(255,255,255,.12)}" \
    ".MSCXBar>div{position:absolute;top:0;bottom:0;left:-30%;width:30%;background:#1a9fff;" \
    "animation:MSCXSlide 1.2s linear infinite}" \
    "@keyframes MSCXSlide{from{left:-30%}to{left:100%}}" \
    ".MSCXKeys{margin-top:5px;opacity:.75}" \
    ".MSCXSub{padding:16px 0 4px;font-size:12px;text-transform:uppercase;letter-spacing:.06em;opacity:.7}" \
    ".MSCXSub2{padding:10px 0 2px 12px;text-transform:none;letter-spacing:0}\""

#define NP_CX_BARREL(X) X(XY) X(m) X(Yh) X($n) X(Vb) X(D0) X(y4) X(J1) X(d3) X(gz)
#define NP_CX_BARREL_C(n) #n,
#define NP_CX_BARREL_JS(n) "\"" #n "\","
#define NP_CX_BARREL_NAMES { NP_CX_BARREL(NP_CX_BARREL_C) }
#define NP_CX_BARREL_READY(B) "[" NP_CX_BARREL(NP_CX_BARREL_JS) "].every(n=>" B "[n])"

#define NP_CX_FACTOR_ENTRY "e=>/^[ \\t\\r]*d3d11\\.metalSpatialUpscaleFactor[ \\t\\r]*=/.test(e)"
#define NP_CX_FPS_ENTRY    "e=>/^[ \\t\\r]*d3d11\\.preferredMaxFrameRate[ \\t\\r]*=/.test(e)"

#define NP_CX_DEFAULTS "(globalThis.MSCXDefaultsData||(globalThis.MSCXDefaultsData=" NP_DEFAULTS "))"
#define NP_CX_BUILDS "(globalThis.MSCXBuilds||(globalThis.MSCXBuilds=" NP_BUILDS "))"
#define NP_CX_SHOW_ALL "(globalThis.MSCXShowAllPlugins?\?(globalThis.MSCXShowAllPlugins=!!" NP_SHOW_ALL "))"
#define NP_CX_RESERVED_ENV \
    "(n=>\"" NP_RESERVED_ENV "\".split(\"|\").some(p=>\"*\"===p.slice(-1)?n.startsWith(p.slice(0,-1)):p===n))"
#define NP_CX_FIX_NOTICES "(globalThis.MSCXFixNotices?\?(globalThis.MSCXFixNotices=" NP_FIX_NOTICES "))"

#define NP_CX_PANEL(RT, BARREL) \
    "({fex,d3dm=!fex,xa=0,get:G,saved:readSaved,set:s,clearUnused,head,foot,dflt,dev,tool,app,ours=1,target:X,pd})=>{" \
    "const npZh=" NP_WEB_IS_ZH ",npIt=" NP_WEB_IS_IT ",npL=(en,zh,it)=>npZh?zh:npIt?it:en," \
    "npTool=tool||\"\",npArch=ours?(fex?2:1):3," \
    "npFlav=(" NP_TOOL_FLAVORS ".find(x=>x[0]===npTool)||[0,\"\"])[1]," \
    /* pdb 1 = Windows games 2 = macOS games 0 = no defaults */ \
    "pdb=!pd?0:\"native\"===npFlav?2:ours?1:0," \
    "npFor=p=>\"*\"===p.slice(-1)?npTool.startsWith(p.slice(0,-1))||!!npFlav&&npFlav.startsWith(p.slice(0,-1))" \
    ":p===npTool||p===npFlav," \
    "npTr=" NP_WEB_TR "," \
    /* improves and needed_for are "<game> <reason>", and a translation swaps the reason */ \
    "npRe=(l,m)=>l&&m?l.map(v=>{const a=v.split(\" \")[0];return m[a]===undefined?v:a+\" \"+m[a]}):l," \
    /* button text without a translation are shown in their untranslated form */ \
    "npLoc=f=>{const t=npTr(f.tr);if(!t)return f;" \
    "return{...f,l:t.l??f.l,d:t.d??f.d,gt:t.gr,sf:t.sf??f.sf,bl:t.bl&&f.bl?f.bl.map((b,i)=>t.bl[i]??b):t.bl??f.bl,dn:t.dn??f.dn,im:npRe(f.im,t.im),nf:npRe(f.nf,t.nf)," \
    "ch:f.ch&&t.ch?f.ch.map(c=>t.ch[c.v]===undefined?c:{...c,l:t.ch[c.v]}):f.ch}}," \
    "npLv=globalThis.MSCXLive,npFeat0=(npLv?npLv.f:" NP_FEATS ").map(npLoc)," \
    "npCw=(f,n=0)=>f&&f.cw||f&&f.dep&&n<32&&npCw(npFeat0.find(x=>x.k===f.dep),n+1)||[\"rosetta\",\"fex\"]," \
    "MSCXReady=npLv?npLv.r:" NP_READY ",MSCXFeat=npFeat0.filter(f=>!f.ms&&npCw(f).some(npFor)" \
    "&&(!f.ap||!app||" NP_CX_SHOW_ALL "||f.ap.includes(String(app)))" \
    "&&(!f.pr||" NP_CX_SHOW_ALL "||(app&&" NP_CX_PRESENT "(app).includes(f.k))))," \
    "npCx=ours&&!MSCXFeat.some(f=>f.hc),MSCXVar=npLv?npLv.v:" NP_VARS "," \
    "npRd=k=>{const f=MSCXFeat.find(x=>x.k===k||x.ty&&x.k===\"NOTPROTON_ENV_\"+k);" \
    "return MSCXReady[f?f.k:k]!==0&&!(f&&f.ar!==undefined&&!(f.ar&npArch))" \
    "&&!(f&&f.va&&f.va.some(x=>!MSCXVar.some(v=>v.k===x)))}," \
    /* A toggle parent is satisfied by its on value; one that holds a value, such as a
       dropdown or a slider, by holding one at all rather than sitting on Default. */ \
    "on1=(k,n=0)=>{const p=MSCXFeat.find(x=>x.k===k);" \
    "return!!p&&n<32&&(\"button\"===p.ty||npRd(k)" \
    "&&(p.ty?\"\"!==Gv(npK(p)):ours&&!npPt(p)?G(k)===p.on||npDOn(p):npOn(p)))" \
    "&&(!p.dep||on1(p.dep,n+1))}," \
    /* How deep the chain of parents runs, so a sub-option of a sub-option indents twice. */ \
    "dl=(k,n)=>{const p=MSCXFeat.find(x=>x.k===k);" \
    "return n<32&&p&&p.dep?dl(p.dep,n+1):n}," \
    "vcur=G(\"NOTPROTON_RUNNER_VARIANT\").split(\"+\").filter(x=>x)," \
    "vav=dev&&npCx?MSCXVar.filter(v=>v.t.indexOf(tool)>=0&&(!v.ap||!app||" NP_CX_SHOW_ALL \
    "||v.ap.includes(String(app))||vcur.indexOf(v.k)>=0)" \
    "&&(vcur.indexOf(v.k)>=0||!npFeat0.some(f=>(f.va||[]).indexOf(v.k)>=0))):[]," \
    "npClash=f=>(f.va||[]).map(x=>{const g=(MSCXVar.find(v=>v.k===x)||{}).v," \
    "y=MSCXVar.find(v=>v.k!==x&&v.v===g&&vcur.indexOf(v.k)>=0);" \
    "return y&&\"Not used while \"+g+\" is set to \"+y.l}).find(Boolean)," \
    /* A variant of a graphics backend is picked in the Graphics dropdown, not here. */ \
    "gvar=vav.filter(v=>v.b),gcur=gvar.find(v=>vcur.indexOf(v.k)>=0)," \
    "vids=vav.filter(v=>!v.b).map(v=>v.v).filter((d,i,a)=>a.indexOf(d)===i)," \
    "vset=(id,val)=>{const keep=vcur.filter(x=>MSCXVar.some(v=>v.k===x&&v.v!==id))," \
    "all=(val?keep.concat([val]):keep).filter((x,i,a)=>a.indexOf(x)===i).sort();" \
    "s([[\"NOTPROTON_RUNNER_VARIANT\",all.join(\"+\")]])}," \
    "V=id=>{const vd=vav.filter(v=>v.v===id)," \
    "sel=vcur.find(x=>vd.some(v=>v.k===x))||\"\";" \
    "return(0," RT ".jsx)(" BARREL ".m," \
    "{label:id," \
    "layout:\"inline\"," \
    "rgOptions:[{data:\"\",label:npL(\"Default\",\"默认\",\"Default\")}]" \
    ".concat(vd.map(v=>({data:v.k,label:v.l})))," \
    "selectedOption:sel,onChange:x=>vset(id,x.data)},\"v:\"+id)}," \
    /* SIP drops DYLD_INSERT_LIBRARIES when a tool's run is a shell script. */ \
    "npLibs=\"NOTPROTON_PLUGIN_LIBS\"," \
    /* The insert list is colon-joined, so a row owns its own entry in it rather than the
       whole value. */ \
    "npIns=(p,on)=>{const c=G(npLibs).split(\":\").filter(Boolean)," \
    "r=c.filter(x=>x!==p);on&&r.push(p);return r.join(\":\")}," \
    /* Without our run script a plugin's own launch option means nothing, so the row reads
       and writes what the script would have done: the insert list and the variables. */ \
    "npKey=f=>ours&&!f.ty?f.k:f.k.replace(/^NOTPROTON_ENV_/,\"\")," \
    "npRes=" NP_CX_RESERVED_ENV "," \
    "npEk=k=>\"NOTPROTON_ENV_\"+k,npOld=k=>ours&&!npRes(k)&&MSCXFeat.some(f=>f.ty&&f.k===npEk(k))," \
    "Gv=k=>G(k)||(npOld(k)?G(npEk(k)):\"\")," \
    "sv=(ps,pe)=>s(ps.concat(ps.filter(p=>npOld(p[0])).map(p=>[npEk(p[0]),\"\"])),pe)," \
    "npK=f=>f.ty&&npOld(npKey(f))||!ours?npKey(f):f.k," \
    "npPt=f=>!f.rn&&!f.ty&&!!(f.rq||(f.ev||[]).length)" \
    "&&(f.ev||[]).every(e=>!npRes(e.slice(0,e.indexOf(\"=\"))))," \
    "npSp=v=>v.split(" NP_PATH_SPLIT "),npEq=(n,x)=>/_PATH$/.test(n)?npSp(G(n)).indexOf(x)>=0:G(n)===x," \
    "npHas=f=>(!f.rq||G(npLibs).split(\":\").indexOf(f.rq)>=0)" \
    "&&(f.ev||[]).every(e=>npEq(e.slice(0,e.indexOf(\"=\")),e.slice(e.indexOf(\"=\")+1)))," \
    "npDO=f=>!!pdb&&" NP_CX_DEFAULT_ON "(f,pdb,app)," \
    "npDOn=f=>npDO(f)&&\"\"===G(f.k),npDk=k=>MSCXFeat.find(x=>x.k===k)," \
    "npOn=f=>npDOn(f)||npHas(f)||(ours||npDO(f))&&G(f.k)===f.on," \
    "npPairs=(fs,v)=>{const m=new Map,gt=k=>m.has(k)?m.get(k):G(k)," \
    "put=(n,x)=>{const c=npSp(gt(n)).filter(y=>y&&y!==x);v&&c.push(x);m.set(n,c.join(\":\"))};" \
    "fs.forEach(f=>{f.rq&&put(npLibs,f.rq);(f.ev||[]).forEach(e=>{const n=e.slice(0,e.indexOf(\"=\"))," \
    "x=e.slice(e.indexOf(\"=\")+1);/_PATH$/.test(n)?put(n,x):m.set(n,v?x:\"\")});ours&&m.set(f.k,\"\")});" \
    "return[...m]}," \
    "npSet=(f,v)=>s(!npDO(f)?npPairs([f],v):v?[[f.k,\"\"]]:npPairs([f],0).filter(p=>p[0]!==f.k).concat([[f.k,f.off||\"0\"]]),ours?0:1)," \
    "npTog=(f,v)=>s([[f.k,npDO(f)?(v?\"\":f.off||\"0\"):v?f.on:(f.off||\"\")]])," \
    "TP=(f,d,lv,cn)=>{const rd=npRd(f.k);" \
    "return(0," RT ".jsx)(" BARREL ".y4," \
    "{className:cn,label:rd?f.l:f.l+npL(\" (Not Installed)\",\" (未安装)\",\" (Not Installed)\"),disabled:!rd," \
    "description:d||undefined,checked:rd&&npOn(f)," \
    "indentLevel:lv||undefined," \
    "onChange:v=>npSet(f,v)},f.k)}," \
    "TD=(k,l,on,off,d,lv,cn)=>{const rd=npRd(k);" \
    "return(0," RT ".jsx)(" BARREL ".y4," \
    "{className:cn,label:rd?l:l+npL(\" (Not Installed)\",\" (未安装)\",\" (Not Installed)\"),disabled:!rd," \
    "description:d||undefined,checked:rd&&(G(k)===on||!!npDk(k)&&npDOn(npDk(k)))," \
    "indentLevel:lv||undefined," \
    "onChange:v=>npDk(k)?npTog(npDk(k),v):s([[k,v?on:(off||\"\")]])},k)}," \
    /* A row that holds one of its declared values, with Default for none of them. */ \
    "TC=(k,l,d,lv,ch,pe)=>{const rd=npRd(k),v=Gv(k);" \
    "return(0," RT ".jsx)(" BARREL ".m," \
    "{label:rd?l:l+npL(\" (Not Installed)\",\" (未安装)\",\" (Not Installed)\"),disabled:!rd," \
    "description:d||undefined,layout:\"inline\"," \
    "indentLevel:lv||undefined," \
    "rgOptions:[{data:\"\",label:npL(\"Default\",\"默认\",\"Default\")}]" \
    ".concat(ch.map(c=>({data:c.v,label:c.l})))," \
    "selectedOption:rd&&ch.some(c=>c.v===v)?v:\"\",onChange:x=>sv([[k,x.data]],pe)},k)}," \
    /* The handle follows the drag on its own; only the finished value is written, and
       the declared default is written as no value at all so launch options stay clean. */ \
    "TS=(k,l,d,lv,mn,mx,st,df,sf,pe)=>{const rd=npRd(k),v=Gv(k)," \
    "n=!rd||\"\"===v.trim()||!isFinite(+v)?(undefined===df?mn:df):+v;" \
    "return(0," RT ".jsx)(" BARREL ".d3," \
    "{label:rd?l:l+npL(\" (Not Installed)\",\" (未安装)\",\" (Not Installed)\"),disabled:!rd," \
    "description:d||undefined," \
    "indentLevel:lv||undefined," \
    "value:n,min:mn,max:mx,step:st||undefined,showValue:true," \
    "valueSuffix:sf||undefined," \
    "onChangeComplete:x=>{const r=+(+x).toFixed(4);" \
    "sv([[k,r===df?\"\":String(r)]],pe)}},k)}," \
    /* The same slider snapped to declared values: the control steps by notch and hands
       back the value itself, so a key holding none of them starts at the default. Its
       own notches are two unlabelled bookends, and ours are spread after them. */ \
    "TL=(k,l,d,lv,ch,df,pe)=>{const rd=npRd(k),V=ch.map(c=>c.v),v=Gv(k)," \
    "n=rd&&V.indexOf(v)>=0?v:(undefined===df?V[0]:df);" \
    "return(0," RT ".jsx)(" BARREL ".gz," \
    "{label:rd?l:l+npL(\" (Not Installed)\",\" (未安装)\",\" (Not Installed)\"),disabled:!rd," \
    "description:d||undefined," \
    "indentLevel:lv||undefined," \
    "rValues:V,value:n,showValue:true," \
    "notchCount:V.length,notchTicksVisible:true," \
    "notchLabels:ch.map((c,i)=>({notchIndex:i,label:c.l}))," \
    "renderValue:x=>{const c=ch.find(y=>y.v===x);return c?c.l:String(x)}," \
    "onChangeComplete:x=>sv([[k,x===df?\"\":x]],pe)},k)}," \
    /* Run buttons pass the row ID and index to NotProton, NotProton runs that button's script. */ \
    /* If a row defines more than two buttons, those buttons are presented on their own line underneath the label and description. */ \
    "TB=(f,d,lv)=>{const m=MSCXReady[f.k],G=globalThis.MSCXUI?.ct,P=globalThis.MSCXSpecifyRoute,run=i=>P(\"NotProton.PluginRun#1\",app,f.k+\"\\n\"+i)" \
    ".then(y=>y.BSuccess()||Promise.reject(y.GetEResult())).catch(e=>console.error(\"NotProton: \"+f.k+\" didn't start\",e));" \
    "const c=(f.ba||[]).map((a,i)=>bt((f.bl||[])[i]||npL(\"Open\",\"打开\",\"Apri\")," \
    "()=>a.r?run(i):a.ow?SteamClient.System.OpenInSystemBrowser(a.op)" \
    ":SteamClient.System.OpenLocalDirectoryInSystemExplorer(a.op),\"b\"+i," \
    "{disabled:m!==undefined&&!(m>>i&1)||!!a.r&&(typeof P!==\"function\"||!app)}));" \
    /* To avoid Steam shoving a 6px gap between the label and the button */ \
    "return c.length>2&&G?(0," RT ".jsxs)(" RT ".Fragment,{children:[(0," RT ".jsx)(" BARREL ".D0," \
    "{label:f.l,description:d||undefined,indentLevel:lv||undefined}),(0," RT ".jsx)(\"div\"," \
    "{children:PB((0," RT ".jsx)(G,{indentLevel:lv||undefined,fullWidth:!0,children:c}))})]},f.k)" \
    ":XF(f.k,f.l,d||undefined,c,{indentLevel:lv||undefined,inlineWrap:c.length>2?\"shift-children-below\":undefined})}," \
    "w=(k,v,none)=>dflt&&v===(dflt(k)||none)?\"\":v," \
    "T=(k,l)=>(0," RT ".jsx)(" BARREL ".Yh,{className:\"MSCXRow\",label:l," \
    "checked:\"1\"===G(k),onChange:v=>s([[k,w(k,v?\"1\":\"0\",\"0\")]])},k)," \
    "D=(k,l,d)=>(0," RT ".jsx)(" BARREL ".Yh,{className:d?\"MSCXRow MSCXRowDesc\":\"MSCXRow\",label:l,description:d," \
    "checked:\"0\"!==G(k),onChange:v=>s([[k,w(k,v?\"1\":\"0\",\"1\")]])},k)," \
    "SL=(k,en)=>globalThis.LocalizationManager?.LocalizeString?.(k,!0)??en," \
    "ex=X?X.ex:\"\",exd=ex.replace(/\\/[^\\/]*$/,\"\")||\"/\",sd=X&&X.sd||exd," \
    "pk=(q,f)=>SteamClient.System.OpenFileDialog(q).then(p=>p&&f(p),()=>{})," \
    "bt=(l,f,k,o)=>(0," RT ".jsx)(" BARREL ".$n,{className:\"MSCXSetBtn\",onClick:f,children:l,...o},k)," \
    "br=SL(\"#AppProperties_Shortcut_BrowseFiles\",\"Browse...\")," \
    /* Steam's settings sections give buttons a larger legacy style, so this switches them to Steam's current button style. */ \
    "PB=(c,k)=>{const S=globalThis.MSCXUI?.Si;return S?(0," RT ".jsx)(S.Consumer,{children:v=>(0," RT ".jsx)(S.Provider," \
    "{value:{...v,strButtonClassName:undefined},children:c})},k):c}," \
    "XF=(k,l,d,c,o)=>(0," RT ".jsx)(" BARREL ".D0,{label:l,description:d,childrenContainerWidth:\"min\",...o," \
    "children:(0," RT ".jsx)(\"div\",{className:\"MSCXBtns\",children:PB(c)})},k)," \
    "exe=X&&(npCx||ex)&&(0," RT ".jsxs)(" BARREL ".XY,{label:npL(\"Launch Executable\",\"Launch Executable\",\"Launch Executable\"),children:[" \
    "XF(\"target\",npL(\"Executable\",\"Executable\",\"Executable\"),ex||undefined,[" \
    "ex&&bt(SL(\"#Button_Remove\",\"Remove\"),()=>X.write(\"\",\"\"),\"remove\")," \
    "npCx&&bt(br,()=>pk({strTitle:npL(\"Choose a Program to Launch\",\"选择要启动的程序\",\"Scegli il programma da avviare\")," \
    "rgFilters:[{strFileTypeName:npL(\"Windows Programs (*.exe, *.bat)\",\"Windows 程序 (*.exe, *.bat)\"," \
    "\"Programmi Windows (*.exe, *.bat)\"),rFilePatterns:[\"*.exe\",\"*.bat\"],bUseAsDefault:!0}]," \
    "strInitialFile:ex||X.home},p=>X.write(p,\"\")),\"pick\")])," \
    "npCx&&ex&&XF(\"dir\",npL(\"Start Executable From\",\"Start Executable From\",\"Start Executable From\"),sd,[" \
    "sd!==exd&&bt(SL(\"#AppProperties_Customization_Reset\",\"Reset\"),()=>X.write(ex,\"\"),\"reset\")," \
    "bt(br,()=>pk({strTitle:SL(\"#AppProperties_Shortcut_ChooseStartDirectoryDialogTitle\",\"Choose Start Directory\")," \
    "strInitialFile:sd,bChooseDirectory:!0},p=>{const n=p.replace(/\\/+$/,\"\")||\"/\";X.write(ex,n===exd?\"\":n)}),\"pick\")])" \
    "]},\"exe\")," \
    "bv=G(\"CX_GRAPHICS_BACKEND\"),b=\"auto\"===bv||!d3dm&&\"d3dmetal\"===bv?\"\":bv," \
    "dm=d3dm&&(\"\"===b||\"d3dmetal\"===b)," \
    "dx=\"\"===b||\"dxmt\"===b," \
    "sw=\"1\"===G(\"DXMT_METALFX_SPATIAL_SWAPCHAIN\")," \
    "F=\"d3d11.metalSpatialUpscaleFactor=\",fk=" NP_CX_FACTOR_ENTRY "," \
    "FP=\"d3d11.preferredMaxFrameRate=\",fpk=" NP_CX_FPS_ENTRY "," \
    "fe=readSaved(\"DXMT_CONFIG\").split(\";\").filter(e=>e.trim())," \
    "fx=v=>fe.filter(e=>!fk(e)).concat(v?[F+v]:[]).join(\";\")," \
    "fxFps=v=>fe.filter(e=>!fpk(e)).concat(v?[FP+v]:[]).join(\";\")," \
    "pf=c=>{const v=(c.split(\";\").filter(fk).pop()||\"=2\").replace(/^[^=]*=/,\"\").replace(/\"/g,\"\").trim().split(/\\s/)[0];" \
    "return Math.max(isNaN(+v)?2:+v,1)}," \
    "pfp=c=>{const v=(c.split(\";\").filter(fpk).pop()||\"\").replace(/^[^=]*=/,\"\").replace(/\"/g,\"\").trim().split(/\\s/)[0];" \
    "return 0===+v?\"\":v}," \
    "fn=pf(G(\"DXMT_CONFIG\"))," \
    "fnFps=pfp(G(\"DXMT_CONFIG\"))," \
    "npSpace=\"0\"!==G(\"NOTPROTON_GAME_SPACE\")," \
    "npSize=G(\"NOTPROTON_FULLSCREEN_RESOLUTION\")||\"auto\"," \
    "npSizes=[{data:\"auto\",label:npL(\"Automatic\",\"自动\",\"Automatica\")}," \
    "{data:\"max\",label:npL(\"Maximum\",\"最高\",\"Massima\")}]" \
    ".concat((npLv?.modes||" NP_DISPLAY_MODES ").map(([x,y,d])=>({data:x+\"x\"+y," \
    "label:x+\" × \"+y+(d?npL(\" (Default)\",\"（默认）\",\" (Predefinita)\"):\"\")})))," \
    "npSizeOK=npSizes.some(v=>v.data===npSize)," \
    "U=[{data:\"\",label:npL(\"Off\",\"关闭\",\"Disattivato\")}," \
    "{data:\"1.5\",label:\"1.5x\"}," \
    "{data:\"1.72\",label:\"1.72x\"}," \
    "{data:\"2.0\",label:\"2x\"}," \
    "{data:\"3.0\",label:\"3x\"}]," \
    "FPS=[{data:\"\",label:npL(\"Off\",\"关闭\",\"Disattivato\")}," \
    "{data:\"30\",label:\"30 FPS\"}," \
    "{data:\"40\",label:\"40 FPS\"}," \
    "{data:\"60\",label:\"60 FPS\"}," \
    "{data:\"120\",label:\"120 FPS\"}," \
    "{data:\"144\",label:\"144 FPS\"}]," \
    "B=[{data:\"\",label:npL(\"Automatic\",\"自动\",\"Automatico\")}," \
    "{data:\"d3dmetal\",label:\"D3DMetal\"}," \
    "{data:\"dxmt\",label:\"DXMT\"}," \
    "{data:\"dxvk\",label:\"DXVK\"}," \
    "{data:\"wined3d\",label:\"WineD3D\"}].filter(x=>d3dm||x.data!==\"d3dmetal\")" \
    ".flatMap(x=>[x].concat(gvar.filter(v=>v.b===x.data).map(v=>({data:\"var:\"+v.k,label:v.l}))))," \
    "bsel=gcur&&gcur.b===b?\"var:\"+gcur.k:b," \
    /* Picking a backend drops any other backend's variant; picking a variant also sets its backend. */ \
    "bpick=d=>{const gv=gvar.find(v=>\"var:\"+v.k===d),bk=gv?gv.b:d," \
    "keep=vcur.filter(x=>!MSCXVar.some(m=>m.k===x&&m.b)),nv=keep.concat(gv?[gv.k]:[])," \
    "vp=nv.length===vcur.length&&(!gv||vcur.indexOf(gv.k)>=0)?[]" \
    ":[[\"NOTPROTON_RUNNER_VARIANT\",nv.filter((x,i,a)=>a.indexOf(x)===i).sort().join(\"+\")]];" \
    "return{bk,vp}}," \
    "pick=f=>\"1\"===f(\"DXMT_METALFX_SPATIAL_SWAPCHAIN\")?(U.find(u=>u.data&&+u.data===pf(f(\"DXMT_CONFIG\")||\"\"))" \
    "||{data:String(pf(f(\"DXMT_CONFIG\")||\"\"))}).data:\"\"," \
    "pickFps=f=>pfp(f(\"DXMT_CONFIG\")||\"\");" \
    "const npRows=ours?MSCXFeat:!npLv?[]:MSCXFeat.filter(f=>((npLv.m||[]).indexOf(npTool)>=0||npCw(f).indexOf(npTool)>=0)&&!f.rn&&(\"button\"===f.ty||(f.ty" \
    "?/^NOTPROTON_ENV_/.test(f.k):f.rq||(f.ev||[]).length)))," \
    "npP=g=>g.split(\"/\").map(s=>s.trim().replace(/ +/g,\" \"))," \
    "npGr=f=>f.gr||f.dep&&(npRows.find(x=>x.k===f.dep)||{}).gr||\"\"," \
    "npG=f=>npP(npGr(f)).join(\" / \").toLowerCase()," \
    /* Rows group on gr. gt only renames a group whose parts line up with it. */ \
    "npD=npRows.flatMap(f=>f.gr&&f.gt&&npP(f.gt).length===npP(f.gr).length?[[f.gr,f.gt]]:[])" \
    ".concat(npRows.map(f=>[npGr(f),npGr(f)]))" \
    ".reduce((m,[g,n])=>(npP(g).forEach((s,i,a)=>{const k=a.slice(0,i+1).join(\" / \").toLowerCase();" \
    "m.has(k)||m.set(k,npP(n)[i])}),m),new Map)," \
    "npName=g=>g.split(\" / \").map((x,i,a)=>npD.get(a.slice(0,i+1).join(\" / \"))).join(\" / \")," \
    /* graphics_backends rows sit in Graphics, shown only for a backend they list; a sub-option follows its parent. */ \
    "npGb=f=>npCx&&(f.gb||f.dep&&(npRows.find(x=>x.k===f.dep)||{}).gb)||\"\"," \
    "npGfx=npRows.filter(f=>npGb(f)&&(!f.dep||on1(f.dep))&&npGb(f).split(/ +/).indexOf(b||\"auto\")>=0)," \
    "npIn=g=>npRows.filter(f=>!npGb(f)&&npG(f)===g&&(!f.dep||on1(f.dep)))," \
    "npGs=[...new Set(npRows.map(npG).filter(Boolean))].filter(g=>npIn(g).length).sort((a,b)=>a.localeCompare(b))," \
    "npTop=g=>g.split(\" / \")[0]," \
    /* Lines a plugin only wants read once the row is on, such as the keys that
       change the rest of a feature in game, sit under its description while it is. */ \
    "npR=f=>{const lv=f.dep?dl(f.dep,1):0," \
    "ln=on1(f.k)?(f.dn||[]).concat(npClash(f)||[]):[]," \
    "d=ln.length?(0," RT ".jsxs)(\"div\",{children:(f.d?[f.d]:[])" \
    ".concat(ln.map((x,i)=>(0," RT ".jsx)(\"div\"," \
    "{className:\"MSCXKeys\",children:x},i)))}):f.d;" \
    "const kk=npK(f),pe=ours?0:1,nr=ours&&app&&!f.ty&&npRd(f.k)&&!on1(f.k)&&!(npHid&2)&&!!npY&&npY.indexOf(f.k)<0,nw=nr?npWhy(f.nf):null," \
    "ni=nr&&nw===null?npWhy(f.im):null," \
    "cn=nw===null?undefined:\"MSCXNeedRow\"," \
    "ns=nw!==null?npL(\"This game may not work correctly without this fix\",\"This game may not work correctly without this fix\"," \
    "\"This game may not work correctly without this fix\")" \
    ":ni!==null?npL(\"This fix isn't needed to run the game, but may fix issues with it\"," \
    "\"This fix isn't needed to run the game, but may fix issues with it\"," \
    "\"This fix isn't needed to run the game, but may fix issues with it\"):null," \
    "nx=nw||ni,npSame=x=>typeof x===\"string\"?x.trim().replace(/\\.$/,\"\").toLowerCase():x," \
    "dn=ns===null?d:(0," RT ".jsxs)(\"div\",{children:[(0," RT ".jsxs)(\"div\",{children:[" \
    "(0," RT ".jsx)(\"span\",{children:nx?ns+\": \"+nx:ns+\".\"},\"t\")," \
    "typeof globalThis.MSCXSpecifyRoute==\"function\"&&(0," RT ".jsx)(\"span\",{className:\"MSCXNeedHide\",role:\"button\"," \
    "onClick:e=>{e.stopPropagation();e.preventDefault();npHideMark(f.k)}," \
    "children:npL(\"Dismiss\",\"Dismiss\",\"Dismiss\")},\"hide\")]},\"need\")," \
    "...d&&npSame(d)!==npSame(nx)?[(0," RT ".jsx)(\"div\",{className:\"MSCXRecGap\",children:d},\"d\")]:[]]});" \
    "return!f.ty&&(!ours||npPt(f))?TP(f,dn,lv,cn)" \
    ":\"choice\"===f.ty?TC(kk,f.l,d,lv,f.ch,pe)" \
    ":\"slider\"===f.ty?(f.ch?TL(kk,f.l,d,lv,f.ch,f.df,pe)" \
    ":TS(kk,f.l,d,lv,f.mn,f.mx,f.st,f.df,f.sf,pe))" \
    ":\"button\"===f.ty?TB(f,d,lv)" \
    ":TD(f.k,f.l,f.on,f.off,dn,lv,cn)}," \
    /* In Graphics an on/off row is a checkbox like its neighbours; choices and sliders stay as they are. */ \
    "npGR=f=>{if(f.ty)return npR(f);const rd=npRd(f.k),pt=!ours||npPt(f);" \
    "return(0," RT ".jsx)(" BARREL ".Yh,{className:\"MSCXRow\"," \
    "label:rd?f.l:f.l+npL(\" (Not Installed)\",\" (未安装)\",\" (Not Installed)\"),disabled:!rd," \
    "checked:rd&&(pt?npOn(f):G(f.k)===f.on||npDOn(f))," \
    "onChange:v=>pt?npSet(f,v):npTog(f,v)},f.k)}," \
    "npX=npLv&&npLv.x&&app?npLv.x[String(app)]||[]:null," \
    "npY=npLv&&npLv.y&&app?npLv.y[String(app)]||[]:null,npHid=+" NP_CX_FIX_NOTICES "," \
    "npChain=(f,n=0)=>{const p=f.dep&&npRows.find(x=>x.k===f.dep);" \
    "return p&&!p.ty&&n<32&&!on1(p.k)?npChain(p,n+1).concat([f]):[f]}," \
    "npWhy=l=>{const v=(l||[]).find(v=>v.split(\" \")[0]===String(app));" \
    "return v===undefined?null:v.slice(v.indexOf(\" \")<0?v.length:v.indexOf(\" \")).trim()}," \
    "npOff=f=>!f.ty&&npRd(f.k)&&!on1(f.k)&&npX.indexOf(f.k)<0," \
    "npNeed=ours&&dev&&npX?npRows.filter(f=>npOff(f)&&npWhy(f.nf)!==null):[]," \
    "npImp=ours&&dev&&npX?npRows.filter(f=>npOff(f)&&npWhy(f.nf)===null&&npWhy(f.im)!==null):[]," \
    "npRec=npNeed.concat(npImp)," \
    "npItems=(fs,fl)=>fs.flatMap((f,i)=>{const g=npName(npG(f)),w=npWhy(fl(f));" \
    "return[(0," RT ".jsx)(\"div\",{className:\"MSCXRecList\"+(i?\"\":\" MSCXRecGap\"),children:(g?g+\": \":\"\")+f.l},\"f:\"+f.k)]" \
    ".concat(w?[(0," RT ".jsx)(\"div\",{className:\"MSCXRecWhy\",children:w},\"w:\"+f.k)]:[])})," \
    "npRedraw=()=>globalThis.dispatchEvent?.(new CustomEvent(\"mscxplugins\"))," \
    "npDismiss=()=>{const ks=npRec.map(f=>f.k),a=String(app),x=npLv.x,was=x[a];" \
    "x[a]=(was||[]).concat(ks);npRedraw();" \
    "globalThis.MSCXSpecifyRoute(\"NotProton.DismissFixes#1\",app,ks.join(\"\\n\"))" \
    ".then(r=>{if(r&&r.BSuccess&&!r.BSuccess())throw\"result \"+r.GetEResult()})" \
    ".catch(e=>{x[a]=was;npRedraw();console.error(\"NotProton: dismissing the fixes was not saved\",e)})}," \
    "npHideMark=k=>{const a=String(app),y=npLv.y,was=y[a];" \
    "y[a]=(was||[]).concat([k]);npRedraw();" \
    "globalThis.MSCXSpecifyRoute(\"NotProton.DismissMark#1\",app,k)" \
    ".then(r=>{if(r&&r.BSuccess&&!r.BSuccess())throw\"result \"+r.GetEResult()})" \
    ".catch(e=>{y[a]=was;npRedraw();console.error(\"NotProton: dismissing the highlight was not saved\",e)})}," \
    "npRecB=npRec.length&&!(npHid&1)?(0," RT ".jsx)(" BARREL ".XY,{label:npL(\"Fixes for This Game\",\"Fixes for This Game\"," \
    "\"Fixes for This Game\"),children:(0," RT ".jsx)(" BARREL ".D0,{className:\"MSCXRec\"," \
    "label:npL(\"Fixes for this game are available\",\"Fixes for this game are available\",\"Fixes for this game are available\")," \
    "description:(0," RT ".jsxs)(\"div\",{className:\"MSCXRecDesc\",children:[" \
    "...npNeed.length?[(0," RT ".jsx)(\"div\",{children:npL(\"Do you want to enable these fixes? This game may not work correctly without them.\"," \
    "\"Do you want to enable these fixes? This game may not work correctly without them.\"," \
    "\"Do you want to enable these fixes? This game may not work correctly without them.\")},\"ask\")]" \
    ".concat(npItems(npNeed,f=>f.nf)):[]," \
    "...npImp.length?[(0," RT ".jsx)(\"div\",{className:npNeed.length?\"MSCXRecGap\":\"\",children:npNeed.length" \
    "?npL(\"There are also fixes that aren't needed to run the game, but may fix issues with it.\"," \
    "\"There are also fixes that aren't needed to run the game, but may fix issues with it.\"," \
    "\"There are also fixes that aren't needed to run the game, but may fix issues with it.\")" \
    ":npL(\"These fixes aren't needed to run the game, but may fix issues with it. Do you want to enable them?\"," \
    "\"These fixes aren't needed to run the game, but may fix issues with it. Do you want to enable them?\"," \
    "\"These fixes aren't needed to run the game, but may fix issues with it. Do you want to enable them?\")},\"also\")]" \
    ".concat(npItems(npImp,f=>f.im)):[]]})," \
    "childrenContainerWidth:\"min\",children:(0," RT ".jsxs)(\"div\",{className:\"MSCXBtns\",children:[" \
    "(0," RT ".jsx)(" BARREL ".$n,{className:\"MSCXSetBtn MSCXApply\"," \
    "onClick:()=>{const a=npRec.flatMap(f=>npChain(f)).filter((f,i,a)=>a.indexOf(f)===i);" \
    "s(npPairs(a.filter(npPt),1).concat(a.filter(f=>!npPt(f)).map(f=>[f.k,f.on])))}," \
    "children:npL(\"Apply\",\"Apply\",\"Apply\")},\"apply\")," \
    "typeof globalThis.MSCXSpecifyRoute==\"function\"&&(0," RT ".jsx)(" BARREL ".$n,{className:\"MSCXSetBtn\"," \
    "onClick:npDismiss,children:npL(\"Dismiss\",\"Dismiss\",\"Dismiss\")},\"dismiss\")]})},\"rec\")},\"recs\"):null," \
    "npBody=[npRecB,npCx&&head," \
    "npCx&&app>=2147483648&&fex&&(0," RT ".jsx)(" BARREL ".XY,{label:npL(\"Steam Overlay\",\"Steam Overlay\",\"Steam Overlay\")," \
    "children:(0," RT ".jsx)(" BARREL ".Yh,{className:\"MSCXRow\",label:npL(\"Enable Steam Overlay and Steam Input for non-Steam games\",\"Enable Steam Overlay and Steam Input for non-Steam games\",\"Enable Steam Overlay and Steam Input for non-Steam games\")," \
    "checked:\"1\"===G(\"NOTPROTON_FEX_OVERLAY\"),onChange:v=>s([[\"NOTPROTON_FEX_OVERLAY\",v?\"1\":\"\"]])},\"NOTPROTON_FEX_OVERLAY\")},\"ovl\")," \
    "npCx&&fex&&(0," RT ".jsxs)(" BARREL ".XY,{label:npL(\"CPU Emulation\",\"CPU Emulation\",\"CPU Emulation\")," \
    "children:[xa&&(0," RT ".jsx)(" BARREL ".Vb,{label:\"Emulation\",bMatchWidth:!1," \
    "rgOptions:[{data:\"\",label:npL(\"Automatic\",\"自动\",\"Automatico\")},{data:\"fex\",label:\"FEX\"},{data:\"crossarch\",label:\"CrossArch\"}]," \
    "selectedOption:\"auto\"===G(\"CX_X86_EMULATOR\")?\"\":G(\"CX_X86_EMULATOR\")," \
    "onChange:v=>s([[\"CX_X86_EMULATOR\",w(\"CX_X86_EMULATOR\",v.data||\"auto\",\"auto\")]])},\"CX_X86_EMULATOR\")," \
    "D(\"FEX_X87REDUCEDPRECISION\"," \
    "\"Reduced x87 Precision (Reducing precision improves game performance, is enabled by default in CrossOver Preview)\")]},\"fex\")," \
    "npCx&&(0," RT ".jsxs)(" BARREL ".XY,{label:npL(\"Graphics\",\"图形\",\"Grafica\"),children:[" \
    "(0," RT ".jsx)(" BARREL ".m,{rgOptions:B,selectedOption:bsel," \
    "onChange:v=>{const{bk,vp}=bpick(v.data);" \
    "s([[\"CX_GRAPHICS_BACKEND\",w(\"CX_GRAPHICS_BACKEND\",bk||\"auto\",\"auto\")]]" \
    ".concat(!clearUnused||\"\"===bk||\"d3dmetal\"===bk?[]:[[\"D3DM_ENABLE_METALFX\",\"\"]])" \
    ".concat(!clearUnused||\"\"===bk||\"dxmt\"===bk?[]:" \
    "[[\"DXMT_METALFX_SPATIAL_SWAPCHAIN\",\"\"],[\"DXMT_CONFIG\",fx(\"\")]])" \
    ".concat(!clearUnused||\"dxmt\"===bk?[]:[[\"DXMT_ENABLE_NVEXT\",\"\"]]).concat(vp))}})," \
    "T(\"MTL_HUD_ENABLED\",npL(\"Metal HUD\",\"Metal 性能监视器\",\"Metal HUD\"))," \
    "dm&&T(\"D3DM_ENABLE_METALFX\",\"DLSS\")," \
    "\"dxmt\"===b&&T(\"DXMT_ENABLE_NVEXT\",\"DLSS\")," \
    "!fex&&D(\"ROSETTA_ADVERTISE_AVX\",npL(\"Advertise AVX2 to Rosetta\",\"向 Rosetta 声明 AVX2 支持\",\"Segnala AVX2 a Rosetta\"))," \
    "T(\"WINEMSYNC\",\"MSync\")," \
    "T(\"NOTPROTON_RETINA\",npL(\"High Resolution\",\"高分辨率\",\"Alta risoluzione\"))," \
    /* On writes 0, the run script's opt-out, and off writes 1 only to beat a default of 0. */ \
    "(0," RT ".jsx)(" BARREL ".Yh,{className:\"MSCXRow\",label:npL(\"Don't Scale Windows DPI (Fixes games that only offer low resolutions when High Resolution is on)\",\"Don't Scale Windows DPI (Fixes games that only offer low resolutions when High Resolution is on)\",\"Don't Scale Windows DPI (Fixes games that only offer low resolutions when High Resolution is on)\")," \
    "checked:\"0\"===G(\"NOTPROTON_RETINA_DPI\"),onChange:v=>s([[\"NOTPROTON_RETINA_DPI\",w(\"NOTPROTON_RETINA_DPI\",v?\"0\":\"1\",\"1\")]])},\"NOTPROTON_RETINA_DPI\")" \
    "].concat(npGfx.map(npGR))},\"gfx\")," \
    "npCx&&dx&&(0," RT ".jsx)(" BARREL ".XY," \
    "{label:npL(\"MetalFX Upscaling (Samples from the resolution the game is set to)\"," \
    "\"MetalFX 超分辨率（以游戏设置的分辨率为采样来源）\",\"Upscaling MetalFX (ingrandisce l'immagine dalla risoluzione del gioco)\")," \
    "children:(0," RT ".jsx)(" BARREL ".m,{rgOptions:U," \
    "selectedOption:sw?(U.find(u=>u.data&&+u.data===fn)||{data:String(fn)}).data:\"\"," \
    "onChange:v=>s(dflt&&v.data===pick(k=>dflt(k)||\"\")" \
    "?[[\"DXMT_METALFX_SPATIAL_SWAPCHAIN\",\"\"],[\"DXMT_CONFIG\",fx(\"\")]]" \
    ":[[\"DXMT_METALFX_SPATIAL_SWAPCHAIN\",v.data?\"1\":\"0\"],[\"DXMT_CONFIG\",fx(v.data)]])})},\"usf\")," \
    "npCx&&dx&&(0," RT ".jsx)(" BARREL ".XY," \
    "{label:npL(\"DXMT Frame Rate Limit\"," \
    "\"DXMT Frame Rate Limit\",\"DXMT Frame Rate Limit\")," \
    "children:(0," RT ".jsx)(" BARREL ".m,{rgOptions:FPS," \
    "selectedOption:(FPS.find(u=>u.data===fnFps)||{data:fnFps}).data," \
    "onChange:v=>s(dflt&&v.data===pickFps(k=>dflt(k)||\"\")" \
    "?[[\"DXMT_CONFIG\",fxFps(\"\")]]" \
    ":[[\"DXMT_CONFIG\",fxFps(v.data||(dflt?\"0\":\"\"))]])})},\"fps\")," \
    "npCx&&(0," RT ".jsxs)(" BARREL ".XY,{label:npL(\"Display\",\"显示\",\"Schermo\"),children:[" \
    "D(\"NOTPROTON_GAME_SPACE\",npL(\"Use macOS Full Screen\",\"使用 macOS 全屏模式\",\"Usa lo schermo intero di macOS\"))," \
    "npSpace&&D(\"NOTPROTON_INVADE_NOTCH\",npL(\"Invade Notch\",\"使用摄像头两侧区域\",\"Usa l’area ai lati del notch\")," \
    "npL(\"Extend the game around the camera. The notch may hide content at the top center.\"," \
    "\"将画面延伸到摄像头两侧。屏幕顶部中央的内容可能被遮挡。\",\"Estende il gioco ai lati della fotocamera. Il notch può coprire la parte centrale in alto.\"))," \
    "npSpace&&(0," RT ".jsx)(" BARREL ".Vb,{label:npL(\"Full Screen Resolution\",\"全屏分辨率\",\"Risoluzione a schermo intero\")," \
    "bMatchWidth:!1,rgOptions:" NP_TABULAR_OPTIONS(RT, "npSizes") ",selectedOption:npSizeOK?npSize:\"auto\"," \
    "description:!npSizeOK?npL(\"Saved size unavailable. Using the desktop resolution.\"," \
    "\"保存的分辨率不可用，已改用桌面分辨率。\",\"Risoluzione salvata non disponibile. Verrà usata quella del desktop.\")" \
    ":\"auto\"===npSize?npL(\"Uses the desktop resolution, or the maximum with High Resolution.\"," \
    "\"默认使用桌面分辨率，开启高分辨率后使用最高分辨率。\",\"Usa la risoluzione del desktop o la massima con Alta risoluzione.\")" \
    ":\"max\"===npSize?npL(\"Uses the largest size on the main display.\"," \
    "\"使用主显示器的最高分辨率。\",\"Usa la risoluzione massima dello schermo principale.\")" \
    ":npL(\"Overrides High Resolution.\",\"此设置优先于高分辨率。\",\"Ha la priorità su Alta risoluzione.\")," \
    "onChange:v=>s([[\"NOTPROTON_FULLSCREEN_RESOLUTION\",w(\"NOTPROTON_FULLSCREEN_RESOLUTION\",v.data,\"auto\")]])},\"NOTPROTON_FULLSCREEN_RESOLUTION\")]},\"display\")," \
    "npCx&&(0," RT ".jsxs)(" BARREL ".XY,{label:npL(\"Controllers\",\"控制器\",\"Controller\"),children:[" \
    "T(\"NOTPROTON_RAW_CONTROLLERS\",npL(\"Let Games Read Controllers Directly (May break Steam Input. Not recommended)\"," \
    "\"允许游戏直接读取控制器（可能导致 Steam Input 失效，不推荐）\"," \
    "\"Lascia che i giochi leggano direttamente i controller (pu\\u00f2 interferire con Steam Input, sconsigliato)\"))," \
    "T(\"NOTPROTON_DISABLE_HIDRAW\",npL(\"Disable hidraw\",\"停用 hidraw\",\"Disattiva hidraw\"))" \
    "]},\"ctl\")," \
    "npCx&&(0," RT ".jsxs)(" BARREL ".XY,{label:npL(\"Miscellaneous\",\"Miscellaneous\",\"Miscellaneous\"),children:[" \
    "(0," RT ".jsx)(" BARREL ".Yh,{className:\"MSCXRow\",label:npL(\"Disable macOS Game Mode\",\"Disable macOS Game Mode\",\"Disable macOS Game Mode\")," \
    "checked:\"0\"===G(\"NOTPROTON_GAME_MODE\"),onChange:v=>s([[\"NOTPROTON_GAME_MODE\",w(\"NOTPROTON_GAME_MODE\",v?\"0\":\"1\",\"1\")]])},\"NOTPROTON_GAME_MODE\")," \
    "app>=2147483648&&(0," RT ".jsx)(" BARREL ".Yh,{className:\"MSCXRow\",label:npL(\"Assign External Drives a Drive Letter (Some game launchers will not install to a drive that does not have a drive letter)\",\"Assign External Drives a Drive Letter (Some game launchers will not install to a drive that does not have a drive letter)\",\"Assign External Drives a Drive Letter (Some game launchers will not install to a drive that does not have a drive letter)\")," \
    "checked:\"0\"!==G(\"NOTPROTON_EXTERNAL_DRIVES\"),onChange:v=>s([[\"NOTPROTON_EXTERNAL_DRIVES\",v?\"\":\"0\"]])},\"NOTPROTON_EXTERNAL_DRIVES\")" \
    "]},\"misc\")," \
    "exe," \
    "dev&&(npIn(\"\").length||vids.length)?(0," RT ".jsx)(" BARREL ".J1,{children:(0," RT ".jsx)(" BARREL ".XY," \
    "{label:npL(\"Developer\",\"开发者\",\"Developer\")," \
    "children:vids.map(V).concat(npIn(\"\").map(npR))})},\"dev\"):null," \
    "dev&&npGs.length?[...new Set(npGs.map(npTop))].map(t=>(0," RT ".jsx)(" BARREL ".J1,{children:(0," RT ".jsx)(" BARREL ".XY," \
    "{label:npD.get(t),children:npGs.filter(g=>npTop(g)===t).flatMap((g,i,a)=>{const p=g.split(\" / \"),q=(a[i-1]||\"\").split(\" / \")," \
    "h=(c,x)=>(0," RT ".jsx)(\"div\",{className:c,children:x},c+g)," \
    "d=n=>npD.get(p.slice(0,n).join(\" / \"));" \
    "return(p[1]&&p[1]!==q[1]?[h(\"MSCXSub\",d(2))]:[]).concat(p[2]?[h(\"MSCXSub MSCXSub2\",p.slice(2).map((x,j)=>d(j+3)).join(\" / \"))]:[],npIn(g).map(npR))})})},\"gr:\"+t)):null,foot" \
    "].filter(Boolean);" \
    /* A tool of someone else's with nothing of ours to offer gets no page at all. */ \
    "if(!npBody.length)return null;" \
    "return(0," RT ".jsx)(\"div\",{className:\"MSCXPanel\",children:(0," RT ".jsxs)(" RT ".Fragment," \
    "{children:[(0," RT ".jsx)(\"style\",{children:" NP_CX_OPTIONS_CSS "})].concat(npBody)})})}"

#define NP_CX_OPTIONS_BODY(RT, BARREL) \
    "np=>{" \
    /* For non-Steam games, Steam's details can still show the previous tool. */ \
    "const t=np.details,o=t.strLaunchOptions||\"\",tc=globalThis.MSCXActive?.get(t.unAppID)?" "?(t.strCompatToolName||\"\")," \
    "tn=tc||\"" NP_FALLBACK_TOOL "\"," \
    "fex=" NP_FEX_TOOLS ".indexOf(tn)>=0,ot=" NP_OUR_TOOLS ".find(x=>x[0]===tn)," \
    "L=MSCXLaunch(o,t.unAppID),g=L.g,has=k=>L.k.includes(k)," \
    "bd=" NP_CX_BUILDS ".find(x=>x.id===tn)" \
    "||ot&&" NP_CX_BUILDS ".find(x=>x.build===ot[1]&&x.runner===(fex?\"fex\":\"rosetta\"))||{}," \
    "lost=globalThis.MSCXDefaultsLost,DF=lost||!(tn===\"" NP_FALLBACK_TOOL "\"||ot)?{}:" \
    "bd.override||" NP_CX_DEFAULTS "[fex?\"fex\":\"rosetta\"]||{}," \
    "fk=" NP_CX_FACTOR_ENTRY ",fpk=" NP_CX_FPS_ENTRY "," \
    "own=g(\"DXMT_CONFIG\").split(\";\").filter(e=>e.trim())," \
    "dfe=(DF[\"DXMT_CONFIG\"]||\"\").split(\";\").filter(e=>e.trim())," \
    "mergedDxmt=[own.filter(fk).pop()||dfe.filter(fk).pop(),own.filter(fpk).pop()||dfe.filter(fpk).pop()].concat(own.filter(e=>!fk(e)&&!fpk(e))).filter(Boolean).join(\";\")," \
    "G=k=>\"DXMT_CONFIG\"===k?mergedDxmt:has(k)?g(k):DF[k]||\"\";" \
    "if(!tc&&(t.unAppID<2147483648?(t.vecPlatforms||[]).indexOf(\"osx\")>=0" \
    ":!/\\.exe\"?$/i.test(t.strShortcutExe||\"\")))return null;" \
    "return MSCXPanel({fex,d3dm:!fex||!!bd.dm,xa:fex&&!!bd.xa,get:G,saved:g,set:L.s,clearUnused:1,dev:1,tool:tn,app:t.unAppID," \
    "ours:tn===\"" NP_FALLBACK_TOOL "\"||!!ot,pd:1," \
    "dflt:lost?null:k=>DF[k],target:(" NP_CX_TARGET ")(o,t.unAppID,t.strInstallFolder||\"\"),head:" \
    "typeof MSCXPrefixRow==\"function\"&&(0," RT ".jsx)(\"div\",{className:\"MSCXRow\",ref:e=>e&&MSCXPrefixRow(e,t.unAppID)},\"npstate\")" \
    "})}"

// React breaks if the hook count changes between renders, so the hooks wait in their own component
// until Steam's globals exist.
#define NP_CX_DEFAULTS_PAGE_BODY(RT, BARREL) \
    "(()=>{let Q=Promise.resolve(),gen=0,warned=0,lost=0;" \
    "const ser=d=>Object.keys(d).map(k=>k+\"=\"+d[k]).join(\"\\n\"),I=()=>{" \
    "const use=globalThis.MSCXUseState,eff=globalThis.MSCXUseEffect,send=globalThis.MSCXSpecifyRoute;" \
    "const BL=" NP_CX_BUILDS ",only=BL.length&&BL.every(x=>x.runner===BL[0].runner)?BL[0].runner:\"\"," \
    "d0=BL.find(x=>x.id===globalThis.MSCXDefaultTool)||BL[0]," \
    "[r,sr]=use(d0&&\"fex\"===d0.runner?1:0),[id,si]=use(d0?d0.id:\"\"),[,bump]=use(0),[ok,sok]=use(\"\"),all=" NP_CX_DEFAULTS "," \
    "fex=1===r,n=fex?\"fex\":\"rosetta\",b=BL.find(x=>x.id===id)," \
    "set=(nn,c)=>c?c.override||all[nn]||{}:all[nn]||{},DF=set(n,b),G=k=>DF[k]||\"\"," \
    "q=f=>{Q=Q.then(f).catch(e=>console.error(\"NotProton: the defaults were not saved\",e))}," \
    "clr=()=>{gen++;sok(\"\")}," \
    "done=(x,f)=>{if(x.BSuccess()){f();bump(c=>c+1);return 1}" \
    "console.error(\"NotProton: the defaults were not saved, result \"+x.GetEResult());return 0}," \
    "put=(rv,nn,c,d)=>(c?send(\"NotProton.SetToolDefaults#1\",0,c.id+\"\\n\"+ser(d))" \
    ":send(\"NotProton.SetDefaults#1\",rv,ser(d))).then(x=>done(x,()=>{c?c.override=d:all[nn]=d}))," \
    "s=ps=>{const rv=r,nn=n,c=b;clr();q(()=>{const d=Object.assign({},set(nn,c));" \
    "ps.forEach(p=>{p[1]&&\"auto\"!==p[1]?d[p[0]]=p[1]:delete d[p[0]]});return put(rv,nn,c,d)})}," \
    "kind=only===n?\"CrossOver\":fex?\"ARM64\":\"Rosetta\"," \
    "apply=()=>{const nn=n,c=b,kk=kind;clr();const my=gen;" \
    "q(()=>{const d=Object.assign({},c.override||all[nn]||{});" \
    "return send(\"NotProton.ApplyToolDefaults#1\",0,c.id).then(x=>{" \
    "if(" NP_STR(NP_COMPATSVC_PARTLY_APPLIED) "===x.GetEResult()){all[nn]=d;lost=1;globalThis.MSCXDefaultsLost=1;bump(c=>c+1);console.error(\"NotProton: Apply left some versions " \
    "with their own settings, so Default Compatibility Settings are hidden until Steam restarts\");return}" \
    "done(x,()=>{all[nn]=d;BL.forEach(y=>{y.runner===nn&&(y.override=null)})})" \
    "&&my===gen&&sok(" NP_WEB_IS_IT "?\"Applicate. Ora tutti gli strumenti di compatibilit\\u00e0 \"+kk+\" usano queste impostazioni.\":\"Applied. Every \"+kk+\" Compatibility Tool now uses these settings.\")})})}," \
    "pickTool=t=>{const p=BL.find(x=>x.id===t);if(p){si(p.id);sr(\"fex\"===p.runner?1:0);clr()}}," \
    "btn=(k,l,t,f,dsc)=>(0," RT ".jsx)(" BARREL ".D0,{label:l,description:dsc," \
    "childrenContainerWidth:\"min\",children:(0," RT ".jsx)(" BARREL ".$n,{className:\"MSCXSetBtn\"," \
    "onClick:f,children:t})},k);" \
    "eff(()=>{const on=e=>pickTool(e.detail);globalThis.addEventListener?.(\"mscxdefaulttool\",on);" \
    "return()=>globalThis.removeEventListener?.(\"mscxdefaulttool\",on)},[]);if(lost)return null;" \
    "const NPS=(0," RT ".jsx)(" BARREL ".J1,{children:(0," RT ".jsx)(" BARREL ".XY,{label:" NP_WEB_TEXT("NotProton", "NotProton", "NotProton") "," \
    "children:[(0," RT ".jsx)(" BARREL ".y4,{label:" NP_WEB_TEXT("Game-Specific Plugins Are Shown as Available for Every Game", "Game-Specific Plugins Are Shown as Available for Every Game", "Game-Specific Plugins Are Shown as Available for Every Game") "," \
    "checked:!!" NP_CX_SHOW_ALL ",onChange:v=>q(()=>send(\"NotProton.SetShowAllPlugins#1\",v?1:0,\"\")" \
    ".then(x=>done(x,()=>{globalThis.MSCXShowAllPlugins=!!v})))},\"showall\")," \
    "...[[1,\"fixalert\"," NP_WEB_TEXT("Hide the \\u201cFixes for This Game\\u201d Alert", "Hide the \\u201cFixes for This Game\\u201d Alert", "Hide the \\u201cFixes for This Game\\u201d Alert") "]," \
    "[2,\"fixmark\"," NP_WEB_TEXT("Hide Alerts on Individual Plugins", "Hide Alerts on Individual Plugins", "Hide Alerts on Individual Plugins") "," \
    NP_WEB_TEXT(NP_FIX_MARK_DESC, NP_FIX_MARK_DESC, NP_FIX_MARK_DESC) "]]" \
    ".map(([bit,k,l,d])=>(0," RT ".jsx)(" BARREL ".y4,{label:l,description:d," \
    "checked:!!(+" NP_CX_FIX_NOTICES "&bit),onChange:v=>q(()=>{const h=v?+" NP_CX_FIX_NOTICES "|bit:+" NP_CX_FIX_NOTICES "&~bit;" \
    "return send(\"NotProton.SetFixNotices#1\",h,\"\").then(x=>done(x,()=>{globalThis.MSCXFixNotices=h}))})},k))," \
    NP_CX_REFUSED_ROW(RT, BARREL) "]})},\"plugins\");" \
    "const LV=globalThis.MSCXLive,PR=LV?LV.r:" NP_READY ",PD=" NP_CX_PLUGIN_DEFAULTS ",PT=" NP_WEB_TR "," \
    "PL=f=>{const t=PT(f.tr);return t?{...f,l:t.l??f.l,d:t.d??f.d,gr:t.gr??f.gr}:f}," \
    "PF=(LV?LV.f:" NP_FEATS ").filter(f=>f.de&&PR[f.k]!==0).map(PL)," \
    "pdSet=(f,bit,v)=>q(()=>{const m=globalThis.MSCXPluginDefaults||(globalThis.MSCXPluginDefaults={}),n=v?PD(f)|bit:PD(f)&~bit;" \
    "return send(\"NotProton.SetPluginDefault#1\",n,f.k).then(x=>done(x,()=>{m[f.k]=n}))})," \
    "NPD=[[1," NP_WEB_EN("Enable Plugins for All Windows Games") "]," \
    "[2," NP_WEB_EN("Enable Plugins for All macOS Games") "]]" \
    ".map(([bit,l])=>{const gone=(LV&&LV.o||[]).map(([k,b])=>({k,l:k,pd:b})).concat((LV?LV.f:" NP_FEATS ").filter(f=>PR[f.k]===0).map(PL))" \
    ".filter(f=>PD(f)&bit),rs=PF.filter(f=>f.de&bit).concat(gone);return rs.length?(0," RT ".jsx)(" BARREL ".J1,{children:(0," RT ".jsx)(" BARREL ".XY,{label:l," \
    "children:rs.map(f=>{const g=gone.includes(f);return(0," RT ".jsx)(" BARREL ".y4,{label:g?f.l+" NP_WEB_EN(" (Not Installed)") ":f.l," \
    "description:f.gr||f.d||undefined,indentLevel:f.dep&&!g?1:undefined,disabled:g&&!(PD(f)&bit)," \
    "checked:!!(PD(f)&bit),onChange:v=>pdSet(f,bit,v)},f.k)})})},\"pd\"+bit):null});" \
    "return MSCXPanel({fex,d3dm:!fex||!!(b?b.dm:BL.some(x=>\"fex\"===x.runner&&x.dm)),xa:fex&&!!(b?b.xa:BL.some(x=>\"fex\"===x.runner&&x.xa)),get:G,saved:G,set:s,foot:(0," RT ".jsxs)(" RT ".Fragment,{children:[NPS,...NPD]}),head:(0," RT ".jsxs)(" RT ".Fragment,{children:[(0," RT ".jsxs)(" BARREL ".XY,{label:" NP_WEB_TEXT("Default Compatibility Settings", "Default Compatibility Settings", "Impostazioni di compatibilit\\u00e0 predefinite") ",children:[" \
    "BL.length?(0," RT ".jsx)(" BARREL ".Vb,{label:" NP_WEB_TEXT("CrossOver version", "CrossOver version", "Versione di CrossOver") "," \
    "bMatchWidth:!1,rgOptions:" NP_TABULAR_OPTIONS(RT, "BL.map(x=>({data:x.id,label:x.label}))") "," \
    "selectedOption:b?b.id:\"\",onChange:v=>{const p=BL.find(x=>x.id===v.data);if(!p)return;" \
    "si(p.id);sr(p.runner===\"fex\"?1:0);clr()}},\"version\"):null," \
    "b?btn(\"apply\",(" NP_WEB_IS_IT "?\"Applica come predefinite a tutti gli strumenti di compatibilit\\u00e0 \"+kind:\"Apply as defaults for all \"+kind+\" Compatibility Tools\")," NP_WEB_TEXT("Apply", "Apply", "Applica") ",apply,ok||void 0):null" \
    "]},\"defaults\")]})})};" \
    "return()=>{const up=typeof globalThis.MSCXUseState==\"function\"&&typeof globalThis.MSCXUseEffect==\"function\"" \
    "&&typeof globalThis.MSCXSpecifyRoute==\"function\";" \
"const dd=" NP_CX_DEFAULTS ";if(null===dd.rosetta||null===dd.fex){" \
    "warned||(warned=1,console.error(\"NotProton: the saved defaults could not be read, so Default Compatibility Settings are hidden\"));" \
    "return null}" \
    "if(up&&" NP_CX_BARREL_READY(BARREL) ")return(0," RT ".jsx)(I,{});" \
    "up&&!warned&&(warned=1,console.error(\"NotProton: Steam renamed its settings components, so Default Compatibility Settings are hidden\"));" \
    "return null}})()"
#define NP_CX_CAPTURE(BODY, RT, BARREL) \
    "((npReact,npUI)=>" BODY("npReact()", "npUI()") ")(()=>" RT ",()=>" BARREL ")"

#define NP_CX_PRESENT \
    "(a=>{const g=globalThis,c=g.MSCXPresent||(g.MSCXPresent={}),e=c[a]||(c[a]={k:[],t:0});" \
    "if(!e.b&&Date.now()-e.t>5000&&typeof g.MSCXRoute===\"function\"){e.b=1;" \
    "g.MSCXRoute(\"NotProton.PluginPresent#1\",a).then(j=>{const k=JSON.parse(j||\"[]\");" \
    "e.t=Date.now();if(JSON.stringify(k)!==JSON.stringify(e.k)){e.k=k;g.dispatchEvent?.(new CustomEvent(\"mscxplugins\"))}})" \
    ".catch(x=>{e.t=Date.now();console.error(\"NotProton: present rows were not read\",x)}).finally(()=>{e.b=0})}" \
    "return e.k})"

#define NP_CX_LIVE_FETCH \
    "(()=>{const g=globalThis;if(g.MSCXLiveBusy||typeof g.MSCXRoute!==\"function\")return;g.MSCXLiveBusy=1;" \
    "g.MSCXRoute(\"NotProton.GetPlugins#1\",0).then(j=>{if(!j||j===g.MSCXLiveRaw)return;const d=JSON.parse(j);" \
    "g.MSCXLiveRaw=j;g.MSCXLive=d;g.MSCXShowAllPlugins=!!d.s;g.MSCXFixNotices=+d.h||0;delete g.MSCXPluginDefaults;g.dispatchEvent?.(new CustomEvent(\"mscxplugins\"))})" \
    ".catch(e=>console.error(\"NotProton: the plugin list was not refreshed\",e)).finally(()=>{g.MSCXLiveBusy=0})})"

#define NP_CX_LIVE_WRAP(RT, C) \
    "((npR,C)=>{const W=p=>{const[,b]=globalThis.MSCXUseState(0);" \
    "globalThis.MSCXUseEffect(()=>{const on=()=>b(x=>x+1);globalThis.addEventListener?.(\"mscxplugins\",on);" \
    "globalThis.addEventListener?.(\"mscxtool\",on);" \
    NP_CX_LIVE_FETCH "();return()=>{globalThis.removeEventListener?.(\"mscxplugins\",on);" \
    "globalThis.removeEventListener?.(\"mscxtool\",on)}},[]);return C(p)};" \
    "return p=>typeof globalThis.MSCXUseState===\"function\"&&typeof globalThis.MSCXUseEffect===\"function\"" \
    "?(0,npR().jsx)(W,p):C(p)})(()=>" RT "," C ")"

#define NP_CX_OPTIONS_COMPONENT \
    "MSCXLaunch=" NP_CX_LAUNCH ",MSCXPick=" NP_CX_PICK "," \
    "MSCXPanel=" NP_CX_CAPTURE(NP_CX_PANEL, NP_C4, NP_C5) "," \
    "MSCXOpts=" NP_CX_LIVE_WRAP(NP_C4, NP_CX_CAPTURE(NP_CX_OPTIONS_BODY, NP_C4, NP_C5)) ","

// Valve is testing a new compatibility page UI, this logic relates to supporting that
#define NP_CX_OPTIONS_STATEMENT_FOR(RT, BARREL, OPTS) \
    "var MSCXLaunch=" NP_CX_LAUNCH ";" \
    "var MSCXPick=" NP_CX_PICK ";" \
    "var MSCXToolQuery=" NP_CX_TOOL_QUERY ";" \
    "var MSCXPanel=" NP_CX_CAPTURE(NP_CX_PANEL, RT, BARREL) ";" \
    "var MSCXOpts=" OPTS(RT, NP_CX_LIVE_WRAP(RT, NP_CX_CAPTURE(NP_CX_OPTIONS_BODY, RT, BARREL))) ";" \
    "var MSCXDefaultsPage=" NP_CX_LIVE_WRAP(RT, NP_CX_CAPTURE(NP_CX_DEFAULTS_PAGE_BODY, RT, BARREL)) ";"
#define NP_CX_OPTS_AS_IS(RT, C) C
#define NP_CX_OPTIONS_STATEMENT NP_CX_OPTIONS_STATEMENT_FOR(NP_C3, NP_C4, NP_CX_OPTS_AS_IS)

#define NP_CX_UI "(globalThis.MSCXUI||{})"
#define NP_CX_OPTS_WHEN_READY(RT, C) \
    "(npO=>p=>" NP_CX_BARREL_READY(NP_CX_UI) "?npO(p):null)(" C ")"
#define NP_CX_OPTIONS_STATEMENT_UI NP_CX_OPTIONS_STATEMENT_FOR(NP_C3, NP_CX_UI, NP_CX_OPTS_WHEN_READY)
#define NP_UI_REG(K, N) \
    "Object.defineProperty(globalThis.MSCXUI||(globalThis.MSCXUI={}),\"" K "\",{get:()=>" N \
    ",configurable:!0,enumerable:!0})"

#define NP_LAUNCH_OWNER "globalThis.SteamUIStore?.ActiveWindowInstance?.BrowserWindow"

#define NP_PLUGIN_LAUNCH_JS \
    "(()=>{const A=globalThis.SteamClient?.Apps;if(!A||A.MSCXRunGame)return;" \
    "const run=A.RunGame,opts=A.GetLaunchOptionsForApp;A.MSCXRunGame=run;" \
    /* Details may still be loading when Play is pressed. */ \
    "const det=id=>new Promise(res=>{const S=globalThis.appDetailsStore;if(!S)return res(null);" \
    "let h,done=0;const end=d=>{if(done)return;done=1;clearTimeout(t);queueMicrotask(()=>h?.unregister());res(d)}," \
    "t=setTimeout(()=>end(null),3000);h=S.RegisterForAppData(id,d=>d&&end(d))});" \
    /* A row is on when its KEY=value is before %command%. */ \
    "const on=(o,k,v)=>{const c=o.search(/%command%/i);return(c<0?o:o.slice(0,c)).split(/\\s+/)" \
    ".some(w=>w===k+\"=\"+v||w===k+\"='\"+v+\"'\"||w===k+'=\"'+v+'\"')};" \
    "const pick=id=>id<2**31||typeof globalThis.MSCXRoute!==\"function\"?Promise.resolve(null):" \
    "Promise.all([det(id),globalThis.MSCXRoute(\"NotProton.PluginLaunch#1\",id)]).then(([d,j])=>{" \
    "const o=d?.strLaunchOptions||\"\",es=d?JSON.parse(j||\"[]\").filter(e=>on(o,e.k,e.on)):[];" \
    "return es.length?es:null}).catch(e=>(console.error(\"NotProton: no plugin launch choices\",e),null));" \
    "const tr=" NP_WEB_TR "," \
    "list=es=>es.map((e,i)=>({nIndex:i,strDescription:tr(e.tr)||e.l,strGameName:\"\",eType:0}));" \
    "A.GetLaunchOptionsForApp=function(id,...r){return pick(id).then(es=>es?.length>1?list(es):opts.call(A,id,...r))};" \
    "A.RunGame=function(g,x,n,...r){let id=0;try{id=Number(BigInt(g)>>32n)}catch(e){}" \
    "const go=()=>run.call(A,g,x,n,...r),L=globalThis.MSCXLaunchOptions,P=globalThis.MSCXSpecifyRoute;" \
    "if(id<2**31||x||n!==-1||typeof L!==\"function\"||typeof P!==\"function\")return go();" \
    "const use=e=>P(\"NotProton.PluginLaunchPick#1\",id,e?.a||\"\").then(y=>y.BSuccess()||Promise.reject(y.GetEResult()))" \
    ".catch(e=>console.error(\"NotProton: the launch choice was lost\",e)).then(go);" \
    "pick(id).then(es=>!es?go():es.length<2?use(es[0]):L({appid:id,continue:i=>use(es[i]),onCancel:()=>{}},list(es)))}})();"

// 1.0.x saved CrossOver settings without %command%, this migrates them.
#define NP_LAUNCH_MIGRATION_RULE \
    "o=>{const T=/(?:[^\\s\"'\\\\]|\\\\[^]|\"(?:[^\"\\\\]|\\\\[^])*\"|'[^']*')+/g," \
    "w=o.match(T)||[]," \
    "k=x=>/^(CX_GRAPHICS|D3DM_|DXMT_|DXVK_|MTL_|NOTPROTON_|ROSETTA_|WINE)\\w*=/.test(x)," \
    "e=w.filter(k);" \
    "if(/%command%/i.test(o)||o.replace(T,\"\").trim()||!e.length)return null;" \
    "return\"/usr/bin/env \"+e.map(x=>{const i=x.indexOf(\"=\"),v=x.slice(i+1);" \
    "return/[\"'\\\\]/.test(x)||/^[\\w.,:=\\/+@%-]*$/.test(v)?x:x.slice(0,i+1)+\"'\"+v+\"'\"})" \
    ".concat(\"%command%\",w.filter(x=>!k(x))).join(\" \")}"

#define NP_LAUNCH_MIGRATION \
    "(async()=>{try{" \
    "const K=\"NotProtonLaunchMigrated_\"+this.m_cm.steamid.GetAccountID();" \
    "if(localStorage.getItem(K))return;" \
    "const M=" NP_LAUNCH_MIGRATION_RULE ";" \
    "const A=[...window.appStore.m_mapApps.values()].filter(a=>a);let n=0;" \
    "for(let i=0;i<A.length;i+=20)await Promise.all(A.slice(i,i+20).map(async a=>{const id=a.appid;" \
    "const t=await Promise.race([window.appDetailsStore.RequestAppDetails(id)," \
    "new Promise(r=>setTimeout(r,5e3))]);" \
    "if(!t){console.warn(\"NotProton: no details for app \"+id+\", its launch options were not moved\");return}" \
    "if(!(id<2147483648&&(t.vecPlatforms||[]).indexOf(\"osx\")>=0&&!t.strCompatToolName)){" \
    "const r=M(t.strLaunchOptions||\"\");" \
    "if(r!==null){SteamClient.Apps.SetAppLaunchOptions(id,r);n++;" \
    "console.log(\"NotProton: moved the launch options of app \"+id)}}}));" \
    "console.log(\"NotProton: checked the launch options of \"+A.length+\" apps, moved \"+n);" \
    "localStorage.setItem(K,\"1\")" \
    "}catch(e){console.error(\"NotProton: launch options migration failed\",e)}})()"

static const np_gate_t g_gates_forcetool[] = {
    // SteamPlay settings section
    { "function " NP_C1 "(" NP_C2 "){return(0," NP_C3 ".CI)()?",
      "function " NP_C1 "(" NP_C2 "){return true?", 1, 0 },
    // AppProperties Compatibility tab (app and non-Steam-shortcut variants)
    { "(0," NP_C1 ".CI)()&&" NP_C2 ".push({title:(0," NP_C3 ".we)(\"#AppProperties_CompatibilityPage\")",
      "true&&" NP_C2 ".push({title:(0," NP_C3 ".we)(\"#AppProperties_CompatibilityPage\")", 2, 0 },
    // Settings page Compatibility entry, keeping the SteamOS exclusion (!rf())
    { "Compatibility:{visible:" NP_C1 "&&(0," NP_C2 ".CI)()&&!(0," NP_C2 ".rf)()",
      "Compatibility:{visible:" NP_C1 "&&true&&!(0," NP_C2 ".rf)()", 1, 0 },
    { "return(0," NP_C1 ".jsxs)(" NP_C1 ".Fragment,{children:[0!=" NP_C2 ".length&&(0," NP_C1 ".jsx)(" NP_C3 ",{label:(0," NP_C4 ".we)"
      "(\"#AppProperties_CompatilibityForceTool\"),checked:" NP_C5 ",onChange:" NP_C6 ",disabled:!" NP_C7 "||0===" NP_C2 ".length}),"
      NP_C5 "&&" NP_C2 ".length>0&&(0," NP_C1 ".jsx)(" NP_C8 ".m,{strClassName:" NP_C9 "().TopGap,rgOptions:" NP_C10 ","
      "selectedOption:" NP_C11 ".strCompatToolName,onChange:" NP_C12 "=>SteamClient.Apps.SpecifyCompatTool"
      "(" NP_C11 ".unAppID," NP_C12 ".data)})]})",
      "return(0," NP_C1 ".jsxs)(" NP_C1 ".Fragment,{children:[0!=" NP_C2 ".length&&(0," NP_C1 ".jsx)(" NP_C3 ",{label:(0," NP_C4 ".we)"
      "(\"#AppProperties_CompatilibityForceTool\"),checked:" NP_C5 ",onChange:" NP_C6 ",disabled:!" NP_C7 "||0===" NP_C2 ".length}),"
      NP_C5 "&&" NP_C2 ".length>0&&(0," NP_C1 ".jsx)(" NP_C8 ".m,{strClassName:" NP_C9 "().TopGap+\" MSCXNoBottomGap\",rgOptions:"
      NP_TABULAR_OPTIONS(NP_C1, NP_C10) ","
      "selectedOption:" NP_C11 ".strCompatToolName,onChange:" NP_C12 "=>{SteamClient.Apps.SpecifyCompatTool"
      "(" NP_C11 ".unAppID," NP_C12 ".data);MSCXPick(" NP_C11 "," NP_C12 ".data)}})]})", 1, 0 },
    // Compatibility page container
    { NP_C1 "=(0," NP_C2 ".PA)(" NP_C3 "=>(0," NP_C4 ".jsxs)(" NP_C5
      ".nB,{children:[(0," NP_C4 ".jsx)(\"div\",{className:" NP_C6
      "().HiddenIfNotLast,children:(0," NP_C7 ".we)(\"#AppProperties_CompatibilityNoOptions\")}),"
      "(0," NP_C4 ".jsx)(" NP_C8 ",{..." NP_C3 "}),(0," NP_C4 ".jsx)(" NP_C9
      ",{..." NP_C3 "})]}));",
      NP_CX_OPTIONS_COMPONENT
      NP_C1 "=(0," NP_C2 ".PA)(" NP_C3 "=>(0," NP_C4 ".jsxs)(" NP_C5
      ".nB,{children:[(0," NP_C4 ".jsx)(\"div\",{className:" NP_C6
      "().HiddenIfNotLast,children:(0," NP_C7 ".we)(\"#AppProperties_CompatibilityNoOptions\")}),"
      "(0," NP_C4 ".jsx)(" NP_C8 ",{..." NP_C3 "}),(0," NP_C4 ".jsx)(" NP_C9
      ",{..." NP_C3 "}),(0," NP_C4 ".jsx)(MSCXOpts,{..." NP_C3 "})]}));", 1, 0 },
    { "get is_invalid_os_type(){return this.most_available_per_client_data.is_invalid_os_type}",
      "get is_invalid_os_type(){return false}", 1, 0 },
    // Reminder banner for 32 bit Mac games
    { NP_C1 ".is_invalid_os_type&&(0," NP_C2 ".jsx)(" NP_C3 ",{})",
      "!" NP_C1 ".local_per_client_data?.installed&&"
      NP_C1 ".most_available_per_client_data?.is_invalid_os_type&&"
      "(0," NP_C2 ".jsx)(" NP_C3 ",{})", 1, 0 },
    { "(0," NP_C1 ".we)(\"#GameList_Entry_Invalid_OSType2\")",
      NP_COMPAT_HINT, 1, 0 },
};

// Support for new compatibility tab UI in the Steam beta
static const np_gate_t g_gates_selecttool[] = {
    // AppProperties Compatibility tab
    { "(0," NP_C1 ".CI)()&&" NP_C2 ".push({title:(0," NP_C3 ".we)"
      "(\"#AppProperties_CompatibilityPage\")",
      "true&&" NP_C2 ".push({title:(0," NP_C3 ".we)"
      "(\"#AppProperties_CompatibilityPage\")", 2, 0 },
    // Settings page Compatibility entry.
    { "Compatibility:{visible:" NP_C1 "&&(0," NP_C2 ".CI)(),title:",
      "Compatibility:{visible:" NP_C1 "&&true,title:", 1, 0 },
    { "(0," NP_C1 ".jsx)(" NP_C2 ".B,{feature:" NP_C3 ".OK,label:" NP_C4 ",rgOptions:" NP_C5
      ",selectedOption:" NP_C6 ".data.selected_tool_identifier,",
      "(0," NP_C1 ".jsx)(" NP_C2 ".B,{feature:" NP_C3 ".OK,label:" NP_C4 ",rgOptions:"
      NP_TABULAR_OPTIONS(NP_C1, NP_C5) ",selectedOption:" NP_C6 ".data.selected_tool_identifier,", 1, 1 },
    { "function " NP_C1 "(" NP_C2 "){return(0," NP_C3 ".jsxs)(" NP_C4 ".XY,{label:(0," NP_C5 ".we)"
      "(\"#Settings_SteamPlay_SteamPlay\"),children:[(0," NP_C3 ".jsx)(" NP_C6 ",{details:" NP_C2 ".details}),"
      "(0," NP_C3 ".jsx)(" NP_C7 ".G,{setting:\"compat_show_all_tools\",label:(0," NP_C5 ".we)"
      "(\"#Settings_SteamPlay_ShowAll\"),feature:" NP_C8 ".OK})]})}",
      NP_CX_OPTIONS_STATEMENT
      "function " NP_C1 "(" NP_C2 "){return(0," NP_C3 ".jsxs)(" NP_C3 ".Fragment,{children:["
      "(0," NP_C3 ".jsxs)(" NP_C4 ".XY,{label:(0," NP_C5 ".we)"
      "(\"#Settings_SteamPlay_SteamPlay\"),children:[(0," NP_C3 ".jsx)(" NP_C6 ",{details:" NP_C2 ".details}),"
      "(0," NP_C3 ".jsx)(" NP_C7 ".G,{setting:\"compat_show_all_tools\",label:(0," NP_C5 ".we)"
      "(\"#Settings_SteamPlay_ShowAll\"),feature:" NP_C8 ".OK})]}),"
      "(0," NP_C3 ".jsx)(MSCXOpts,{details:" NP_C2 ".details})]})}", 1, 0 },
    // SteamPlay settings section
    { "function " NP_C1 "(" NP_C2 "){return(0," NP_C3 ".jsxs)(" NP_C4 ".XY,{label:(0," NP_C5 ".we)"
      "(\"#Settings_SteamPlay_SteamPlay\"),children:[(0," NP_C3 ".jsx)(" NP_C6 ",{}),"
      "(0," NP_C3 ".jsx)(" NP_C7 ".G,{setting:\"compat_show_all_tools\",label:(0," NP_C5 ".we)"
      "(\"#Settings_SteamPlay_ShowAll\"),feature:" NP_C8 ".OK})]})}",
      "function " NP_C1 "(" NP_C2 "){return(0," NP_C3 ".jsxs)(" NP_C3 ".Fragment,{children:["
      "(0," NP_C3 ".jsxs)(" NP_C4 ".XY,{label:(0," NP_C5 ".we)"
      "(\"#Settings_SteamPlay_SteamPlay\"),children:[(0," NP_C3 ".jsx)(" NP_C6 ",{}),"
      "(0," NP_C3 ".jsx)(" NP_C7 ".G,{setting:\"compat_show_all_tools\",label:(0," NP_C5 ".we)"
      "(\"#Settings_SteamPlay_ShowAll\"),feature:" NP_C8 ".OK})]}),"
      "(0," NP_C3 ".jsx)(MSCXDefaultsPage,{})]})}", 1, NP_GATE_PAGE },
    // SpecifyCompatTool: hands its transport to MSCXSpecifyRoute for the defaults routes
    { "function " NP_C1 "(" NP_C2 "," NP_C3 "){return " NP_C3 "=" NP_C3 "||(0," NP_C4
      ".OI)().GetDefaultTransport()," NP_C3 "==null?new Promise((" NP_C5 "," NP_C6 ")=>{"
      "console.error(\"Transport Error: no transport is available for request\"),"
      NP_C6 "(\"Transport Error: no transport is available for request\")}):" NP_C3
      ".SendMsg(\"CompatManager.SpecifyCompatTool#1\",(0," NP_C7 ".I8)(" NP_C8 "," NP_C2 "),"
      NP_C9 ",{ePrivilege:1,eClientExecutionSite:2})}" NP_C10 ".SendMsgSpecifyCompatTool=" NP_C1 ",",
      "function " NP_C1 "(" NP_C2 "," NP_C3 "){return " NP_C3 "=" NP_C3 "||(0," NP_C4
      ".OI)().GetDefaultTransport()," NP_C3 "==null?new Promise((" NP_C5 "," NP_C6 ")=>{"
      "console.error(\"Transport Error: no transport is available for request\"),"
      NP_C6 "(\"Transport Error: no transport is available for request\")}):" NP_C3
      ".SendMsg(\"CompatManager.SpecifyCompatTool#1\",(0," NP_C7 ".I8)(" NP_C8 "," NP_C2 "),"
      NP_C9 ",{ePrivilege:1,eClientExecutionSite:2})}"
      "globalThis.MSCXSpecifyRoute=(npRt,npA,npX)=>{const npT=(0," NP_C4 ".OI)().GetDefaultTransport();"
      "return!/^NotProton\\./.test(npRt)?Promise.reject(\"not a NotProton route\"):"
      "npT==null?Promise.reject(\"Transport Error: no transport is available for request\"):"
      "npT.SendMsg(npRt,(0," NP_C7 ".I8)(" NP_C8 ",{appid:npA,tool_name:npX}),"
      NP_C9 ",{ePrivilege:1,eClientExecutionSite:2})},"
      NP_C10 ".SendMsgSpecifyCompatTool=" NP_C1 ",", 1, NP_GATE_PAGE },
    { "const " NP_C1 "=new " NP_C2 ";function " NP_C3 "(" NP_C4 "){const " NP_C5 "=" NP_C6
      ".useCallback(async()=>{const " NP_C7 "=await " NP_C8 ".GetCompatTools({appid:" NP_C4 "});",
      "const " NP_C1 "=new " NP_C2 ";globalThis.MSCXUseState=" NP_C6 ".useState;"
      "globalThis.MSCXUseEffect=" NP_C6 ".useEffect;function " NP_C3
      "(" NP_C4 "){const " NP_C5 "=" NP_C6
      ".useCallback(async()=>{const " NP_C7 "=await " NP_C8 ".GetCompatTools({appid:" NP_C4 "});", 1, NP_GATE_PAGE },
    // Compatibility Tool selector, wrapped to drop settings a FEX tool cannot use
    { "[" NP_C1 "," NP_C2 "]=(0," NP_C3 ".cT)(" NP_C4 ");if(" NP_C1 ".isLoading||!" NP_C1
      ".data?.tools?.length)return null;",
      "[" NP_C1 "," NP_C2 "]=(typeof MSCXToolQuery==\"function\"?MSCXToolQuery:r=>r)"
      "((0," NP_C3 ".cT)(" NP_C4 ")," NP_C4 ");if(" NP_C1
      ".isLoading||!" NP_C1 ".data?.tools?.length)return null;", 1, 1 },
    // CompatManager service: hands the page's transport to MSCXRoute for NotProton's own routes
    { NP_C7 "=" NP_C7 "||(0," NP_C8 ".OI)().GetDefaultTransport(),"
      NP_C7 "==null?new Promise((" NP_C9 "," NP_C10 ")=>{console.error(\"Transport Error: no transport is available for request\"),"
      NP_C10 "(\"Transport Error: no transport is available for request\")}):"
      NP_C7 ".SendMsg(\"CompatManager.GetCompatTools#1\",(0," NP_C1 ".I8)(" NP_C2 "," NP_C3 ")," NP_C4 ","
      "{ePrivilege:1,eClientExecutionSite:2})}" NP_C5 ".GetCompatTools=" NP_C6 ";",
      NP_C7 "=" NP_C7 "||(0," NP_C8 ".OI)().GetDefaultTransport(),"
      NP_C7 "==null?new Promise((" NP_C9 "," NP_C10 ")=>{console.error(\"Transport Error: no transport is available for request\"),"
      NP_C10 "(\"Transport Error: no transport is available for request\")}):"
      NP_C7 ".SendMsg(\"CompatManager.GetCompatTools#1\",(0," NP_C1 ".I8)(" NP_C2 "," NP_C3 ")," NP_C4 ","
      "{ePrivilege:1,eClientExecutionSite:2})}"
      "globalThis.MSCXRoute=(r,id)=>{const t=(0," NP_C8 ".OI)().GetDefaultTransport();"
      "return!/^NotProton\\./.test(r)?Promise.reject(\"not a NotProton route\"):t?t.SendMsg(r,(0," NP_C1 ".I8)(" NP_C2 ",{appid:id})," NP_C4 ",{ePrivilege:1,eClientExecutionSite:2})"
      ".then(x=>x.BSuccess()?x.Body().toObject().default_tool_identifier||\"\":Promise.reject(\"result \"+x.GetEResult()))"
      ":Promise.reject(\"no transport\")};" NP_CX_PREFIX_ROW NP_C5 ".GetCompatTools=" NP_C6 ";", 1, 1 },
    { "get is_invalid_os_type(){return this.most_available_per_client_data.is_invalid_os_type}",
      "get is_invalid_os_type(){return false}", 1, 0 },
    // Reminder banner for 32 bit Mac games
    { NP_C1 ".is_invalid_os_type&&(0," NP_C2 ".jsx)(" NP_C3 ",{})",
      "!" NP_C1 ".local_per_client_data?.installed&&"
      NP_C1 ".most_available_per_client_data?.is_invalid_os_type&&"
      "(0," NP_C2 ".jsx)(" NP_C3 ",{})", 1, 0 },
    { "(0," NP_C1 ".we)(\"#GameList_Entry_Invalid_OSType2\")",
      NP_COMPAT_HINT, 1, 0 },
};

static const np_gate_t g_gates_selecttool_ui[] = {
    { NP_C1 "()&&" NP_C2 ".push({title:" NP_C3 "(`#AppProperties_CompatibilityPage`)",
      "true&&" NP_C2 ".push({title:" NP_C3 "(`#AppProperties_CompatibilityPage`)", 2, 0 },
    { "Compatibility:{visible:" NP_C1 "&&" NP_C2 "(),title:",
      "Compatibility:{visible:" NP_C1 "&&true,title:", 1, 0 },
    { "(0," NP_C1 ".jsx)(" NP_C2 ",{feature:7,label:" NP_C3 ",rgOptions:" NP_C4
      ",selectedOption:" NP_C5 ".data.selected_tool_identifier,",
      "(0," NP_C1 ".jsx)(" NP_C2 ",{feature:7,label:" NP_C3 ",rgOptions:"
      NP_TABULAR_OPTIONS(NP_C1, NP_C4) ",selectedOption:" NP_C5 ".data.selected_tool_identifier,", 1, 1 },
    { "function " NP_C1 "(" NP_C2 "){return(0," NP_C3 ".jsxs)(" NP_C4 ",{label:" NP_C5
      "(`#Settings_SteamPlay_SteamPlay`),children:[(0," NP_C3 ".jsx)(" NP_C6 ",{details:" NP_C2 ".details}),"
      "(0," NP_C3 ".jsx)(" NP_C7 ",{setting:`compat_show_all_tools`,label:" NP_C5
      "(`#Settings_SteamPlay_ShowAll`),feature:7})]})}",
      NP_CX_OPTIONS_STATEMENT_UI
      "function " NP_C1 "(" NP_C2 "){return(0," NP_C3 ".jsxs)(" NP_C3 ".Fragment,{children:["
      "(0," NP_C3 ".jsxs)(" NP_C4 ",{label:" NP_C5
      "(`#Settings_SteamPlay_SteamPlay`),children:[(0," NP_C3 ".jsx)(" NP_C6 ",{details:" NP_C2 ".details}),"
      "(0," NP_C3 ".jsx)(" NP_C7 ",{setting:`compat_show_all_tools`,label:" NP_C5
      "(`#Settings_SteamPlay_ShowAll`),feature:7})]}),"
      "(0," NP_C3 ".jsx)(MSCXOpts,{details:" NP_C2 ".details})]})}", 1, 0 },
    { "function " NP_C1 "(" NP_C2 "){return(0," NP_C3 ".jsxs)(" NP_C4 ",{label:" NP_C5
      "(`#Settings_SteamPlay_SteamPlay`),children:[(0," NP_C3 ".jsx)(" NP_C6 ",{}),"
      "(0," NP_C3 ".jsx)(" NP_C7 ",{setting:`compat_show_all_tools`,label:" NP_C5
      "(`#Settings_SteamPlay_ShowAll`),feature:7})]})}",
      "function " NP_C1 "(" NP_C2 "){return(0," NP_C3 ".jsxs)(" NP_C3 ".Fragment,{children:["
      "(0," NP_C3 ".jsxs)(" NP_C4 ",{label:" NP_C5
      "(`#Settings_SteamPlay_SteamPlay`),children:[(0," NP_C3 ".jsx)(" NP_C6 ",{}),"
      "(0," NP_C3 ".jsx)(" NP_C7 ",{setting:`compat_show_all_tools`,label:" NP_C5
      "(`#Settings_SteamPlay_ShowAll`),feature:7})]}),"
      "(0," NP_C3 ".jsx)(MSCXDefaultsPage,{})]})}", 1, NP_GATE_PAGE },
    { "function " NP_C1 "(" NP_C2 "," NP_C3 "){return " NP_C3 "||=" NP_C4 "().GetDefaultTransport()," NP_C3
      "==null?new Promise((" NP_C5 "," NP_C6 ")=>{console.error(`Transport Error: no transport is available for request`)," NP_C6 "(`Transport Error: no transport is available for request`)}):" NP_C3
      ".SendMsg(`CompatManager.SpecifyCompatTool#1`," NP_C7 "(" NP_C8 "," NP_C2 ")," NP_C9
      ",{ePrivilege:1,eClientExecutionSite:2})}" NP_C10 ".SendMsgSpecifyCompatTool=" NP_C1 ",",
      "function " NP_C1 "(" NP_C2 "," NP_C3 "){return " NP_C3 "||=" NP_C4 "().GetDefaultTransport()," NP_C3
      "==null?new Promise((" NP_C5 "," NP_C6 ")=>{console.error(`Transport Error: no transport is available for request`)," NP_C6 "(`Transport Error: no transport is available for request`)}):" NP_C3
      ".SendMsg(`CompatManager.SpecifyCompatTool#1`," NP_C7 "(" NP_C8 "," NP_C2 ")," NP_C9
      ",{ePrivilege:1,eClientExecutionSite:2})}"
      "globalThis.MSCXSpecifyRoute=(npRt,npA,npX)=>{const npT=" NP_C4 "().GetDefaultTransport();"
      "return!/^NotProton\\./.test(npRt)?Promise.reject(\"not a NotProton route\"):"
      "npT==null?Promise.reject(\"Transport Error: no transport is available for request\"):"
      "npT.SendMsg(npRt," NP_C7 "(" NP_C8 ",{appid:npA,tool_name:npX}),"
      NP_C9 ",{ePrivilege:1,eClientExecutionSite:2})},"
      NP_C10 ".SendMsgSpecifyCompatTool=" NP_C1 ",", 1, NP_GATE_PAGE },
    { "var " NP_C1 "=new " NP_C2 ";function " NP_C3 "(" NP_C4 "){let " NP_C5 "=" NP_C6
      ".useCallback(async()=>{let " NP_C7 "=await " NP_C8 ".GetCompatTools({appid:" NP_C4 "});",
      "var " NP_C1 "=new " NP_C2 ";globalThis.MSCXUseState=" NP_C6 ".useState;"
      "globalThis.MSCXUseEffect=" NP_C6 ".useEffect;function " NP_C3 "(" NP_C4 "){let " NP_C5 "=" NP_C6
      ".useCallback(async()=>{let " NP_C7 "=await " NP_C8 ".GetCompatTools({appid:" NP_C4 "});", 1, NP_GATE_PAGE },
    { "[" NP_C1 "," NP_C2 "]=" NP_C3 "(" NP_C4 ");if(" NP_C1 ".isLoading||!" NP_C1
      ".data?.tools?.length)return null;",
      "[" NP_C1 "," NP_C2 "]=(typeof MSCXToolQuery==\"function\"?MSCXToolQuery:r=>r)"
      "(" NP_C3 "(" NP_C4 ")," NP_C4 ");if(" NP_C1
      ".isLoading||!" NP_C1 ".data?.tools?.length)return null;", 1, 1 },
    { NP_C7 "||=" NP_C8 "().GetDefaultTransport()," NP_C7 "==null?new Promise((" NP_C9 "," NP_C10
      ")=>{console.error(`Transport Error: no transport is available for request`)," NP_C10 "(`Transport Error: no transport is available for request`)}):" NP_C7 ".SendMsg(`CompatManager.GetCompatTools#1`,"
      NP_C1 "(" NP_C2 "," NP_C3 ")," NP_C4 ",{ePrivilege:1,eClientExecutionSite:2})}" NP_C5 ".GetCompatTools=" NP_C6 ";",
      NP_C7 "||=" NP_C8 "().GetDefaultTransport()," NP_C7 "==null?new Promise((" NP_C9 "," NP_C10
      ")=>{console.error(`Transport Error: no transport is available for request`)," NP_C10 "(`Transport Error: no transport is available for request`)}):" NP_C7 ".SendMsg(`CompatManager.GetCompatTools#1`,"
      NP_C1 "(" NP_C2 "," NP_C3 ")," NP_C4 ",{ePrivilege:1,eClientExecutionSite:2})}"
      "globalThis.MSCXRoute=(r,id)=>{const t=" NP_C8 "().GetDefaultTransport();"
      "return!/^NotProton\\./.test(r)?Promise.reject(\"not a NotProton route\"):t?t.SendMsg(r," NP_C1 "(" NP_C2 ",{appid:id})," NP_C4 ",{ePrivilege:1,eClientExecutionSite:2})"
      ".then(x=>x.BSuccess()?x.Body().toObject().default_tool_identifier||\"\":Promise.reject(\"result \"+x.GetEResult()))"
      ":Promise.reject(\"no transport\")};" NP_CX_PREFIX_ROW NP_C5 ".GetCompatTools=" NP_C6 ";", 1, 1 },
    { "get is_invalid_os_type(){return this.most_available_per_client_data.is_invalid_os_type}",
      "get is_invalid_os_type(){return false}", 1, 0 },
    { NP_C1 ".is_invalid_os_type&&(0," NP_C2 ".jsx)(" NP_C3 ",{})",
      "!" NP_C1 ".local_per_client_data?.installed&&"
      NP_C1 ".most_available_per_client_data?.is_invalid_os_type&&"
      "(0," NP_C2 ".jsx)(" NP_C3 ",{})", 1, 0 },
    { NP_C1 "(`#GameList_Entry_Invalid_OSType2`)",
      NP_COMPAT_HINT, 1, 0 },
};

#define NP_PLATFORM_LISTS "window.__NOTPROTON_NATIVE_PLATFORM__"
#define NP_MAC_64(APP) \
    "(" NP_PLATFORM_LISTS ".mac.has(" APP ".appid)&&!" APP ".most_available_per_client_data?.is_invalid_os_type)"
#define NP_MAC_CHECK_ON(MAC, APP) \
    MAC "&&" NP_PLATFORM_LISTS ".mac.has(" APP ".appid)?!" APP \
    ".most_available_per_client_data?.is_invalid_os_type:" MAC "&&" \
    NP_WINDOWS(APP) "?!1:" MAC "?" \
    APP ".is_available_on_current_platform&&!" APP ".most_available_per_client_data?.is_invalid_os_type:"
#define NP_MAC_CHECK(OS, APP) NP_MAC_CHECK_ON("(0," OS ".Pr)()", APP)
// .exe shortcuts = Windows
#define NP_RUNS_EXE "window.__NOTPROTON_RUNS_EXE__"
#define NP_RUNS_EXE_JS \
    NP_RUNS_EXE "=a=>{if(!a.BIsShortcut?.())return!1;const s=window.appDetailsStore,e=s?.m_mapAppData?.get(a.appid);" \
    "s&&!e?.cRegistered&&queueMicrotask(()=>s.m_mapAppData.get(a.appid)?.cRegistered||s.RegisterForAppData(a.appid));" \
    "return/\\.exe\"?$/i.test(e?.details?.strShortcutExe??\"\")};\n"
#define NP_WINDOWS(APP) \
    "(" NP_PLATFORM_LISTS ".windows.has(" APP ".appid)||" NP_RUNS_EXE "(" APP "))"
#define NP_WINDOWS_ONLY_CASE_ON(MAC, APP) \
    "case\"notprotonWindows\":return " MAC "&&" NP_WINDOWS(APP) "&&!" \
    NP_MAC_64(APP) ";"
#define NP_WINDOWS_ONLY_CASE(OS, APP) \
    "case\"notprotonWindows\":return(0," OS ".Pr)()&&" NP_WINDOWS(APP) "&&!" \
    NP_MAC_64(APP) ";"

// Ignore the launcher's temporary 100-pixel-wide surface in both overlay
// browsers. Its scale can survive a resize and inflate minimum window sizes
// (226 * 20.56 on a 2056-wide display). Keep the existing browser registered
// until its real dimensions arrive. Let Steam restore normal layouts itself.
#define NP_OVERLAY_LAYOUT(INFO, KEY) \
    "if((({nScreenWidth:w,nScreenHeight:h,flDisplayScale:d})=>{" \
    "console.info('NotProton overlay viewport '+w+'x'+h+' scale='+d);" \
    "if(!(w>0&&h>0))return false;" \
    "if(w<200||h<120||d>4)return true;" \
    "const k=" KEY ",p=globalThis.g_PopupManager;" \
    "try{const a=new URLSearchParams(p?.GetRestoreDetails?.(k)||'')," \
    "x=Number(a.get('w')),y=Number(a.get('h'));" \
    "if(x>w||y>h||(x===w&&y===h))p.SetRestoreDetails(k,'',false)" \
    "}catch{}return false})(" INFO "))continue;"

static const np_gate_t g_fixes[] = {
    { "for(let " NP_C1 " of " NP_C2 "){" NP_C3 ".delete(" NP_C1 ".unPID);let " NP_C4 "={m_unPID:" NP_C1 ".unPID,",
      "for(let " NP_C1 " of " NP_C2 "){" NP_C3 ".delete(" NP_C1 ".unPID);"
      NP_OVERLAY_LAYOUT(NP_C1, "'Overlay_'+w+'x'+h+'_PopupFriendsListDimensions'")
      "let " NP_C4 "={m_unPID:" NP_C1 ".unPID,", 1, 0 },
    { "m_gameID:" NP_C1 ".gameID,m_eUIMode:" NP_C1 ".eUIMode}," NP_C2 "=" NP_C3 "(" NP_C4 ");"
      NP_C5 ".delete(" NP_C2 ");let " NP_C6 "=this.m_mapBrowserInfo.get(" NP_C2 ");",
      "m_gameID:" NP_C1 ".gameID,m_eUIMode:" NP_C1 ".eUIMode}," NP_C2 "=" NP_C3 "(" NP_C4 ");"
      NP_C5 ".delete(" NP_C2 ");"
      NP_OVERLAY_LAYOUT(NP_C1, "'OverlayPopup_GameOverview'")
      "let " NP_C6 "=this.m_mapBrowserInfo.get(" NP_C2 ");", 1, 0 },
    { "(\"#AddNonSteam_Filter_Exe_MacOS\"),rFilePatterns:[\"*.app\"]",
      "(\"#AddNonSteam_Filter_Exe_MacOS\"),rFilePatterns:[\"*.app\",\"*.exe\"]", 1, 0 },
    { "{strFileTypeName:\"Image Files (*.tga,*.png)\",rFilePatterns:[\"*.tga\",\"*.png\"]}",
      "{strFileTypeName:" NP_IMAGE_FILES_LABEL ","
      "rFilePatterns:[\"*.tga\",\"*.png\",\"*.exe\"]}", 1, 0 },
    // Makes Steam's default compatibility tool setting work
    { "r=(0,s.q3)(()=>u.rV.settings.bCompatEnabled),a=function(e,t){const[r,i]=n.useState([]);"
      "return n.useEffect(()=>{SteamClient.Apps.GetAvailableCompatTools(e).then(i)},[e,t]),r}"
      "(t.unAppID,r),o=r&&!!t.strCompatToolName&&t.nCompatToolPriority==h.JN,"
      "l=a.length?a[0].strToolName:\"\"",
      "r=(0,s.q3)(()=>u.rV.settings.bCompatEnabled),a=function(e,t){const[r,i]=n.useState([]);"
      "return n.useEffect(()=>{SteamClient.Apps.GetAvailableCompatTools(e).then(i)},[e,t]),r}"
      "(t.unAppID,r),o=r&&!!t.strCompatToolName&&t.nCompatToolPriority==h.JN,"
      "l=a.length?(a.find(e=>e.strToolName===u.rV.settings.strCompatTool)||a[0]).strToolName:\"\"",
      1, 0 },
    // Shows the default tool picker before a default has been saved
    { "return " NP_C1 "?(0," NP_C2 ".jsx)(" NP_C3 ".B,{feature:" NP_C4 ".OK,label:(0," NP_C5 ".we)"
      "(\"#Settings_SteamPlay_DefaultTool\"),rgOptions:" NP_C6 ",disabled:0==" NP_C6 ".length,"
      "selectedOption:" NP_C1 ",",
      "return(globalThis.MSCXDefaultTool!==(" NP_C1 "||\"" NP_FALLBACK_TOOL "\")&&(globalThis.MSCXDefaultTool="
      NP_C1 "||\"" NP_FALLBACK_TOOL "\",queueMicrotask(()=>globalThis.dispatchEvent?.(new CustomEvent(\"mscxdefaulttool\","
      "{detail:globalThis.MSCXDefaultTool})))),"
      NP_C1 "||" NP_C6 ".some(e=>e.data===\"" NP_FALLBACK_TOOL "\"))?(0," NP_C2 ".jsx)("
      NP_C3 ".B,{feature:" NP_C4 ".OK,label:(0," NP_C5 ".we)"
      "(\"#Settings_SteamPlay_DefaultTool\"),rgOptions:" NP_TABULAR_OPTIONS(NP_C2, NP_C6) ",disabled:0==" NP_C6 ".length,"
      "selectedOption:" NP_C1 "||\"" NP_FALLBACK_TOOL "\",",
      1, 0 },
    { "this.m_bServicesInitialized=!0,SteamClient.UI.NotifyAppInitialized()",
      "this.m_bServicesInitialized=!0," NP_LAUNCH_MIGRATION ",SteamClient.UI.NotifyAppInitialized()", 1, 0 },
    // Steam's launch option picker
    { "async function " NP_C1 "(" NP_C2 "," NP_C3 "){" NP_GAP "showing launch options",
      "globalThis.MSCXLaunchOptions=(t,l)=>" NP_C1 "({ownerWindow:" NP_LAUNCH_OWNER ",...t},l);"
      NP_PLUGIN_LAUNCH_JS "async function  " NP_C1 "(" NP_C2 "," NP_C3 "){" NP_GAP "showing launch options", 1, 0 },
    // Steam's default launch option setting, shown on the shortcut page too
    { "function " NP_C1 "(" NP_C2 "){" NP_GAP "{details:" NP_C3 "}=" NP_C2 ",[" NP_C4 "," NP_C5 "]="
      NP_C6 ".useState()," NP_GAP "(" NP_C3 ".unAppID," NP_C4 "),",
      NP_UI_REG("DefaultLaunchOption", "(d=>" NP_C6 ".createElement(" NP_C1 ",{details:d}))")
      ";function  " NP_C1 "(" NP_C2 "){" NP_GAP "{details:" NP_C3 "}=" NP_C2 ",[" NP_C4 "," NP_C5 "]="
      NP_C6 ".useState()," NP_GAP "(" NP_C3 ".unAppID," NP_C4 "),", 1, 0 },
    { ",value:" NP_C1 ".strLaunchOptions,setValue:" NP_C2 "=>SteamClient.Apps.SetShortcutLaunchOptions("
      NP_C3 "," NP_C2 "),title:" NP_GAP "#AppProperties_LaunchOptionsSection" NP_GAP "}),",
      ",value: " NP_C1 ".strLaunchOptions,setValue:" NP_C2 "=>SteamClient.Apps.SetShortcutLaunchOptions("
      NP_C3 "," NP_C2 "),title:" NP_GAP "#AppProperties_LaunchOptionsSection" NP_GAP
      "}),globalThis.MSCXUI?.DefaultLaunchOption?.(" NP_C1 ")??null,", 1, 0 },
    { "(\"small_mode\")," NP_C1 "=!" NP_C2 "||" NP_C3 "," NP_C4 "=" NP_C1 "," NP_C5 "=200,",
      "(\"small_mode\")," NP_C1 "=!" NP_C2 "||" NP_C3 "," NP_C4 "=!!0," NP_C5 "=200,", 1, 0 },
    { "function " NP_C1 "(" NP_C2 "){let{label:" NP_C3 ",className:" NP_C4 ",children:" NP_C5 ",..." NP_C6
      "}=" NP_C2 "," NP_C7 "=" NP_C8 ".useId();return(0," NP_C9 ".jsx)(" NP_C10 ",{className:" NP_C11
      "(`DialogSettingsSection`,",
      NP_UI_REG("XY", NP_C1) ";function  " NP_C1 "(" NP_C2 "){let{label:" NP_C3 ",className:" NP_C4
      ",children:" NP_C5 ",..." NP_C6 "}=" NP_C2 "," NP_C7 "=" NP_C8 ".useId();return(0," NP_C9 ".jsx)("
      NP_C10 ",{className:" NP_C11 "(`DialogSettingsSection`,", 1, 0 },
    { "function " NP_C1 "(" NP_C2 "){return(0," NP_C3 ".jsx)(" NP_C4 ".Provider,{value:{PagedSettings:" NP_C5
      ",Content:" NP_C6 ",DropDownControlButton:" NP_C7 ",DropDownField:" NP_C8 ",DropDownMenu:" NP_C9
      ",ToggleField:" NP_C10 ",",
      NP_UI_REG("J1", NP_C1) ";" NP_UI_REG("Si", NP_C4) ";" NP_UI_REG("y4", NP_C10) ";function  " NP_C1 "(" NP_C2 "){return(0," NP_C3
      ".jsx)(" NP_C4 ".Provider,{value:{PagedSettings:" NP_C5 ",Content:" NP_C6 ",DropDownControlButton:" NP_C7
      ",DropDownField:" NP_C8 ",DropDownMenu:" NP_C9 ",ToggleField:" NP_C10 ",", 1, 0 },
    { "function " NP_C1 "(" NP_C2 "){let{label:" NP_C3 ",description:" NP_C4 ",tabIndex:" NP_C5 ",className:" NP_C6
      ",showValue:" NP_C7 ",renderValue:" NP_C8 ",valueSuffix:" NP_C9 ",validValues:",
      NP_UI_REG("d3", NP_C1) ";function  " NP_C1 "(" NP_C2 "){let{label:" NP_C3 ",description:" NP_C4
      ",tabIndex:" NP_C5 ",className:" NP_C6 ",showValue:" NP_C7 ",renderValue:" NP_C8 ",valueSuffix:" NP_C9
      ",validValues:", 1, 0 },
    { "," NP_C1 "=" NP_C2 ".forwardRef(function(" NP_C3 "," NP_C4 "){return(0," NP_C5 ".jsx)(" NP_C6
      ",{type:`button`,..." NP_C3 ",ref:" NP_C4 ",className:" NP_C7 "(" NP_C3
      ".className,`DialogButton`,`_DialogLayout`,`Secondary`)})})",
      ", " NP_C1 "=" NP_C2 ".forwardRef(function(" NP_C3 "," NP_C4 "){return(0," NP_C5 ".jsx)(" NP_C6
      ",{type:`button`,..." NP_C3 ",ref:" NP_C4 ",className:" NP_C7 "(" NP_C3
      ".className,`DialogButton`,`_DialogLayout`,`Secondary`)})}),MSCXuiButton=" NP_UI_REG("$n", NP_C1), 1, 0 },
    { "function " NP_C1 "(" NP_C2 "){let " NP_C3 "=" NP_C4 "(`DropDownField`," NP_C5 ");return(0," NP_C6
      ".jsx)(" NP_C3 ",{..." NP_C2 "})}",
      NP_UI_REG("m", NP_C1) ";function  " NP_C1 "(" NP_C2 "){let " NP_C3 "=" NP_C4 "(`DropDownField`," NP_C5
      ");return(0," NP_C6 ".jsx)(" NP_C3 ",{..." NP_C2 "})}", 1, 0 },
    { "function " NP_C1 "(" NP_C2 "){let{label:" NP_C3 ",icon:" NP_C4 ",tooltip:" NP_C5 ",explainer:" NP_C6
      ",explainerTitle:" NP_C7 ",disabled:" NP_C8 ",strClassName:" NP_C9 ",dropDownControlRef:",
      NP_UI_REG("Vb", NP_C1) ";function  " NP_C1 "(" NP_C2 "){let{label:" NP_C3 ",icon:" NP_C4 ",tooltip:" NP_C5
      ",explainer:" NP_C6 ",explainerTitle:" NP_C7 ",disabled:" NP_C8 ",strClassName:" NP_C9
      ",dropDownControlRef:", 1, 0 },
    { "function " NP_C1 "(" NP_C2 "){let{rValues:" NP_C3 ",onChange:" NP_C4 ",onChangeComplete:" NP_C5
      ",value:" NP_C6 ",renderValue:" NP_C7 ",showBookendLabels:" NP_C8 "=!1,",
      NP_UI_REG("gz", NP_C1) ";function  " NP_C1 "(" NP_C2 "){let{rValues:" NP_C3 ",onChange:" NP_C4
      ",onChangeComplete:" NP_C5 ",value:" NP_C6 ",renderValue:" NP_C7 ",showBookendLabels:" NP_C8 "=!1,", 1, 0 },
    { "function " NP_C1 "(" NP_C2 "," NP_C3 "){let{accessibilityId:" NP_C4 ",label:" NP_C5 ",description:" NP_C6
      ",icon:" NP_C7 ",children:" NP_C8 ",childrenLayout:",
      NP_UI_REG("D0", NP_C1) ";function  " NP_C1 "(" NP_C2 "," NP_C3 "){let{accessibilityId:" NP_C4
      ",label:" NP_C5 ",description:" NP_C6 ",icon:" NP_C7 ",children:" NP_C8 ",childrenLayout:", 1, 0 },
    { "function " NP_C1 "(" NP_C2 "){let{children:" NP_C3 ",alignItems:" NP_C4 ",spacing:" NP_C5 ",itemMaxSize:" NP_C6
      ",fullWidth:" NP_C7 ",..." NP_C8 "}=" NP_C2 ",",
      NP_UI_REG("ct", NP_C1) ";function  " NP_C1 "(" NP_C2 "){let{children:" NP_C3 ",alignItems:" NP_C4 ",spacing:" NP_C5
      ",itemMaxSize:" NP_C6 ",fullWidth:" NP_C7 ",..." NP_C8 "}=" NP_C2 ",", 1, 1 },
    { "var " NP_C1 "=class extends " NP_C2 "{render(){let " NP_C3 "=`DialogCheckbox`+",
      NP_UI_REG("Yh", NP_C1) ";var  " NP_C1 "=class extends " NP_C2 "{render(){let " NP_C3 "=`DialogCheckbox`+", 1, 0 },
    { "(`#AddNonSteam_Filter_Exe_MacOS`),rFilePatterns:[`*.app`]",
      "(`#AddNonSteam_Filter_Exe_MacOS`),rFilePatterns:[`*.app`,`*.exe`]", 1, 0 },
    { "{strFileTypeName:`Image Files (*.tga,*.png)`,rFilePatterns:[`*.tga`,`*.png`]}",
      "{strFileTypeName:" NP_IMAGE_FILES_LABEL ",rFilePatterns:[`*.tga`,`*.png`,`*.exe`]}", 1, 0 },
    { "(`small_mode`)," NP_C1 "=!" NP_C2 "||" NP_C3 "," NP_C4 "=" NP_C1 "," NP_C5 "=" NP_C6 ".useRef(void 0),",
      "(`small_mode`)," NP_C1 "=!" NP_C2 "||" NP_C3 "," NP_C4 "=!!0," NP_C5 "=" NP_C6 ".useRef(void 0),", 1, 0 },
    { "function " NP_C1 "(" NP_C2 "){return(0," NP_C3 ".jsxs)(`svg`,{version:`1.1`,xmlns:`http://www.w3.org/2000/svg`,"
      "x:`0px`,y:`0px`,className:`SVGIcon_Button SVGIcon_WindowsLogo`",
      NP_UI_REG("WindowsLogo", NP_C1) ";function  " NP_C1 "(" NP_C2 "){return(0," NP_C3 ".jsxs)(`svg`,{version:`1.1`,"
      "xmlns:`http://www.w3.org/2000/svg`,x:`0px`,y:`0px`,className:`SVGIcon_Button SVGIcon_WindowsLogo`", 1, 0 },
    // Pr means macOS, td means Windows.
    // Steam Play makes every game count as available, so the Apple filter goes by oslist.
    // Games missing from appinfo.vdf, and other platforms, keep Steam's check.
    // NotProton forces is_invalid_os_type to false, so 32-bit Mac games are found through the per-client copy.
    { "case " NP_C1 "." NP_C2 ":return!!(0," NP_C3 ".td)()||" NP_C4
      ".is_available_on_current_platform&&!" NP_C4 ".is_invalid_os_type;",
      NP_WINDOWS_ONLY_CASE(NP_C3, NP_C4) "case " NP_C1 "." NP_C2 ":return " NP_MAC_CHECK(NP_C3, NP_C4)
      "!!(0," NP_C3 ".td)()||" NP_C4 ".is_available_on_current_platform&&!" NP_C4 ".is_invalid_os_type;", 1, 0 },
    { "case " NP_C1 "." NP_C2 ":return(0," NP_C3 ".CI)()&&!(0," NP_C3 ".mP)()?"
      NP_C4 "(" NP_C5 "):(0," NP_C3 ".td)()?!0:" NP_C5
      ".is_available_on_current_platform&&!" NP_C5 ".is_invalid_os_type;",
      NP_WINDOWS_ONLY_CASE(NP_C3, NP_C5) "case " NP_C1 "." NP_C2 ":return " NP_MAC_CHECK(NP_C3, NP_C5)
      "(0," NP_C3 ".CI)()&&!(0," NP_C3 ".mP)()?" NP_C4 "(" NP_C5 "):(0,"
      NP_C3 ".td)()?!0:" NP_C5 ".is_available_on_current_platform&&!" NP_C5 ".is_invalid_os_type;", 1, 0 },
    { "return " NP_C1 "()&&!" NP_C2 "()?" NP_C3 "(" NP_C4 "):" NP_C5 "()?!0:" NP_C4
      ".is_available_on_current_platform&&!" NP_C4 ".is_invalid_os_type;",
      "return " NP_MAC_CHECK_ON("!0", NP_C4) NP_C1 "()&&!" NP_C2 "()?" NP_C3 "(" NP_C4 "):" NP_C5 "()?!0:" NP_C4
      ".is_available_on_current_platform&&!" NP_C4 ".is_invalid_os_type;" NP_WINDOWS_ONLY_CASE_ON("!0", NP_C4), 1, 0 },
};
#define NP_FIX_COUNT (sizeof(g_fixes) / sizeof(g_fixes[0]))

#define NP_NATIVE_MAC_FILTER_FIX (NP_FIX_COUNT - 3)
#define NP_UPDATED_NATIVE_MAC_FILTER_FIX (NP_FIX_COUNT - 2)
#define NP_UI_NATIVE_MAC_FILTER_FIX (NP_FIX_COUNT - 1)

#define NP_PLATFORM_TIP "\"#GameList_View_Platform_Linux\":\"#GameList_View_Platform_Apple\""
#define NP_LOCALIZED_PLATFORM_TIP "(0," NP_C12 ".we)(\"#GameList_View_Platform_Linux\"):(0," NP_C12 \
    ".we)(\"#GameList_View_Platform_Apple\")"
#define NP_PLATFORM_BUTTON(tip) \
    NP_C1 "&&(0," NP_C2 ".jsxs)(" NP_C3 ".he,{direction:\"top\",nDelayShowMS:240,toolTipContent:" NP_C4 \
    "?" tip ",className:(0," NP_C5 ".A)(" NP_C6 "().CheckboxWithImage," NP_C7 "&&" NP_C6 "().Disabled," \
    NP_C8 "&&" NP_C6 "().Active),onClick:()=>" NP_C7 "||" NP_C9 "(" NP_C10 ".W6," NP_C10 ".Pu,!" NP_C8 \
    "),children:[" NP_C4 "&&(0," NP_C2 ".jsx)(" NP_C11 ".Wy0,{}),!" NP_C4 "&&(0," NP_C2 ".jsx)(" NP_C11 ".kPc,{})]})"
#define NP_WINDOWS_BUTTON \
    NP_C1 "&&!" NP_C4 "&&" NP_C11 ".Xz0&&(0," NP_C2 ".jsxs)(" NP_C3 ".he,{direction:\"top\",nDelayShowMS:240," \
    "toolTipContent:" NP_LIBRARY_WINDOWS_HINT ",className:(0," NP_C5 ".A)(" NP_C6 "().CheckboxWithImage," \
    NP_C7 "&&" NP_C6 "().Disabled,npWindows&&" NP_C6 "().Active,`npWindowsFilter`),onClick:()=>" NP_C7 \
    "||npStore.SelectCollectionsAppFilterOption(\"notprotonWindows\",null,!npWindows)," \
    "children:[(0," NP_C2 ".jsx)(\"style\",{children:\".npWindowsFilter .SVGIcon_WindowsLogo{width:13px;height:13px}" \
    ".npWindowsFilter .SVGIcon_WindowsLogo rect{fill:inherit}\"}),(0," NP_C2 ".jsx)(" NP_C11 ".Xz0,{})]})"

static const np_gate_t g_library_filters[] = {
    // Library list and search
    { "if(!" NP_C1 "(" NP_C2 "[" NP_C3 ".W6]," NP_C4 "(" NP_C5 "))||!" NP_C1 "(" NP_C2 "[" NP_C3 ".sc],",
      "if(!(this.m_filterSpec.notprotonWindows?((npGroup,npCheck)=>{"
      "const npApple=npGroup.rgOptions.includes(" NP_C3 ".Pu);return " NP_C1 "({...npGroup,"
      "rgOptions:[...npGroup.rgOptions.filter(npOption=>npOption!==" NP_C3 ".Pu),\"notprotonWindows\"]},"
      "npOption=>npOption===\"notprotonWindows\"?npCheck(npOption)||npApple&&npCheck(" NP_C3 ".Pu):npCheck(npOption))"
      "})(" NP_C2 "[" NP_C3 ".W6]," NP_C4 "(" NP_C5 ")):" NP_C1 "(" NP_C2 "[" NP_C3 ".W6]," NP_C4 "(" NP_C5 ")))||!"
      NP_C1 "(" NP_C2 "[" NP_C3 ".sc],", 2, 0 },
    // Saved library filter
    { ",strSearchText:" NP_C1 "&&" NP_C1 ".strSearchText||\"\",filterGroups:",
      ",strSearchText:" NP_C1 "&&" NP_C1 ".strSearchText||\"\","
      "notprotonWindows:!!" NP_C1 "?.notprotonWindows,filterGroups:", 1, 0 },
    { "SelectOption(" NP_C1 "," NP_C2 "," NP_C3 "){let " NP_C4 "=this.m_filterSpec.filterGroups[" NP_C1 "].rgOptions;",
      "SelectOption(" NP_C1 "," NP_C2 "," NP_C3 "){if(" NP_C1 "===\"notprotonWindows\"){"
      "this.m_filterSpec.notprotonWindows=!!" NP_C3 ";return}let " NP_C4 "=this.m_filterSpec.filterGroups[" NP_C1 "].rgOptions;", 1, 0 },
    { "Reset(){this.m_filterSpec.strSearchText=\"\",",
      "Reset(){this.m_filterSpec.notprotonWindows=!1,this.m_filterSpec.strSearchText=\"\",", 1, 0 },
    { "get bIsEmpty(){return this.searchText.length==0&&",
      "get bIsEmpty(){return!this.m_filterSpec.notprotonWindows&&this.searchText.length==0&&", 1, 0 },
    { "let " NP_C1 "=this.GetSelectedOptions(" NP_C2 ".W6);" NP_C1 ".length>0&&" NP_C3 ".push(" NP_C1 ".map("
      NP_C4 "=>{if(" NP_C4 "==" NP_C2 ".Pu){",
      "let " NP_C1 "=this.GetSelectedOptions(" NP_C2 ".W6);this.m_filterSpec.notprotonWindows&&(" NP_C1 "=[..."
      NP_C1 ",\"notprotonWindows\"]);" NP_C1 ".length>0&&" NP_C3 ".push(" NP_C1 ".map(" NP_C4 "=>{if(" NP_C4
      "===\"notprotonWindows\")return " NP_LIBRARY_WINDOWS_SUMMARY ";if(" NP_C4 "==" NP_C2 ".Pu){", 1, 0 },
    // Library toolbar
    { "," NP_C1 "=" NP_C2 ".n6.currentAppFilter.BIsSelected(" NP_C3 ".W6," NP_C3 ".Pu);return(0,"
      NP_C4 ".jsxs)(\"div\",{className:" NP_C5 "().Bar,",
      "," NP_C1 "=" NP_C2 ".n6.currentAppFilter.BIsSelected(" NP_C3 ".W6," NP_C3 ".Pu),npStore=" NP_C2 ".n6,"
      "npWindows=!!" NP_C2 ".n6.currentAppFilter.m_filterSpec.notprotonWindows;return(0,"
      NP_C4 ".jsxs)(\"div\",{className:" NP_C5 "().Bar,", 1, 0 },
    { "children:[" NP_PLATFORM_BUTTON(NP_PLATFORM_TIP), "children:[" NP_WINDOWS_BUTTON "," NP_PLATFORM_BUTTON(NP_PLATFORM_TIP), 1, 0 },
    // 1792192922 passes the tooltip through Steam's localize call.
    { "children:[" NP_PLATFORM_BUTTON(NP_LOCALIZED_PLATFORM_TIP),
      "children:[" NP_WINDOWS_BUTTON "," NP_PLATFORM_BUTTON(NP_LOCALIZED_PLATFORM_TIP), 1, 0 },
};
#define NP_LIBRARY_FILTER_COUNT (sizeof(g_library_filters) / sizeof(g_library_filters[0]))

#define NP_WINDOWS_BUTTON_UI \
    NP_C1 "&&!" NP_C4 "&&globalThis.MSCXUI?.WindowsLogo&&(0," NP_C2 ".jsxs)(" NP_C3 ",{direction:`top`,nDelayShowMS:240," \
    "toolTipContent:" NP_LIBRARY_WINDOWS_HINT ",className:" NP_C5 "(`" NP_S1 "`," NP_C7 "&&`" NP_S2 "`," \
    "npWindows&&`" NP_S3 "`,`npWindowsFilter`),onClick:()=>" NP_C7 "||npStore.SelectCollectionsAppFilterOption(\"notprotonWindows\",null,!npWindows)," \
    "children:[(0," NP_C2 ".jsx)(\"style\",{children:\".npWindowsFilter .SVGIcon_WindowsLogo{width:13px;height:13px}" \
    ".npWindowsFilter .SVGIcon_WindowsLogo rect{fill:inherit}\"}),(0," NP_C2 ".jsx)(globalThis.MSCXUI.WindowsLogo,{})]})"
#define NP_PLATFORM_BUTTON_UI \
    NP_C1 "&&(0," NP_C2 ".jsxs)(" NP_C3 ",{direction:`top`,nDelayShowMS:240,toolTipContent:" NP_C12 "(" NP_C4 \
    "?`#GameList_View_Platform_Linux`:`#GameList_View_Platform_Apple`),className:" NP_C5 "(`" NP_S1 "`," NP_C7 \
    "&&`" NP_S2 "`," NP_C8 "&&`" NP_S3 "`),onClick:()=>" NP_C7 "||" NP_C9 "(1,5,!" NP_C8 "),children:[" NP_C4 \
    "&&(0," NP_C2 ".jsx)(" NP_C10 ",{}),!" NP_C4 "&&(0," NP_C2 ".jsx)(" NP_C11 ",{})]})"

static const np_gate_t g_library_filters_ui[] = {
    { "if(!" NP_C1 "(" NP_C2 "[1]," NP_C4 "(" NP_C5 "))||!" NP_C1 "(" NP_C2 "[2],",
      "if(!(this.m_filterSpec.notprotonWindows?((npGroup,npCheck)=>{"
      "const npApple=npGroup.rgOptions.includes(5);return " NP_C1 "({...npGroup,"
      "rgOptions:[...npGroup.rgOptions.filter(npOption=>npOption!==5),\"notprotonWindows\"]},"
      "npOption=>npOption===\"notprotonWindows\"?npCheck(npOption)||npApple&&npCheck(5):npCheck(npOption))"
      "})(" NP_C2 "[1]," NP_C4 "(" NP_C5 ")):" NP_C1 "(" NP_C2 "[1]," NP_C4 "(" NP_C5 ")))||!"
      NP_C1 "(" NP_C2 "[2],", 2, 0 },
    { ",strSearchText:" NP_C1 "&&" NP_C1 ".strSearchText||``,filterGroups:",
      ",strSearchText:" NP_C1 "&&" NP_C1 ".strSearchText||``,"
      "notprotonWindows:!!" NP_C1 "?.notprotonWindows,filterGroups:", 1, 0 },
    { "SelectOption(" NP_C1 "," NP_C2 "," NP_C3 "){let " NP_C4 "=this.m_filterSpec.filterGroups[" NP_C1 "].rgOptions;",
      "SelectOption(" NP_C1 "," NP_C2 "," NP_C3 "){if(" NP_C1 "===\"notprotonWindows\"){"
      "this.m_filterSpec.notprotonWindows=!!" NP_C3 ";return}let " NP_C4 "=this.m_filterSpec.filterGroups[" NP_C1 "].rgOptions;", 1, 0 },
    { "Reset(){this.m_filterSpec.strSearchText=``,",
      "Reset(){this.m_filterSpec.notprotonWindows=!1,this.m_filterSpec.strSearchText=``,", 1, 0 },
    { "get bIsEmpty(){return this.searchText.length==0&&",
      "get bIsEmpty(){return!this.m_filterSpec.notprotonWindows&&this.searchText.length==0&&", 1, 0 },
    { "let " NP_C1 "=this.GetSelectedOptions(1);" NP_C1 ".length>0&&" NP_C3 ".push(" NP_C1 ".map("
      NP_C4 "=>{if(" NP_C4 "==5){",
      "let " NP_C1 "=this.GetSelectedOptions(1);this.m_filterSpec.notprotonWindows&&(" NP_C1 "=[..."
      NP_C1 ",\"notprotonWindows\"]);" NP_C1 ".length>0&&" NP_C3 ".push(" NP_C1 ".map(" NP_C4 "=>{if(" NP_C4
      "===\"notprotonWindows\")return " NP_LIBRARY_WINDOWS_SUMMARY ";if(" NP_C4 "==5){", 1, 0 },
    { "," NP_C1 "=" NP_C2 ".currentAppFilter.BIsSelected(1,5);return(0," NP_C4 ".jsxs)(`div`,{className:" NP_C5 ",",
      "," NP_C1 "=" NP_C2 ".currentAppFilter.BIsSelected(1,5),npStore=" NP_C2 ","
      "npWindows=!!" NP_C2 ".currentAppFilter.m_filterSpec.notprotonWindows;return(0,"
      NP_C4 ".jsxs)(`div`,{className:" NP_C5 ",", 1, 0 },
    { "children:[" NP_PLATFORM_BUTTON_UI, "children:[" NP_WINDOWS_BUTTON_UI "," NP_PLATFORM_BUTTON_UI, 1, 0 },
};
#define NP_LIBRARY_FILTER_UI_COUNT (sizeof(g_library_filters_ui) / sizeof(g_library_filters_ui[0]))

// Exactly one of the two toolbar anchors has to match.
#define NP_LIBRARY_TOOLBAR (NP_LIBRARY_FILTER_COUNT - 2)
#define NP_LOCALIZED_LIBRARY_TOOLBAR (NP_LIBRARY_FILTER_COUNT - 1)

typedef struct {
    const char     *name;
    const char     *probe;
    const np_gate_t *gates;
    size_t          count;
} np_ui_shape_t;

static const np_ui_shape_t g_shapes[] = {
    { NP_SHAPE_FORCETOOL,  "#AppProperties_CompatilibityForceTool",
      g_gates_forcetool,  sizeof(g_gates_forcetool) / sizeof(g_gates_forcetool[0]) },
    { NP_SHAPE_SELECTTOOL, "\"#AppProperties_Compat_SelectTool\"",
      g_gates_selecttool, sizeof(g_gates_selecttool) / sizeof(g_gates_selecttool[0]) },
    { NP_SHAPE_SELECTTOOL, "`#AppProperties_Compat_SelectTool`",
      g_gates_selecttool_ui, sizeof(g_gates_selecttool_ui) / sizeof(g_gates_selecttool_ui[0]) },
};
#define NP_SHAPE_COUNT (sizeof(g_shapes) / sizeof(g_shapes[0]))
_Static_assert(sizeof(g_gates_forcetool) / sizeof(np_gate_t) <= NP_GATE_MAX, "gate table too long");
_Static_assert(sizeof(g_gates_selecttool) / sizeof(np_gate_t) <= NP_GATE_MAX, "gate table too long");
_Static_assert(sizeof(g_gates_selecttool_ui) / sizeof(np_gate_t) <= NP_GATE_MAX, "gate table too long");

static int has_suffix(const char *s, const char *suf) {
    size_t ls = strlen(s), lf = strlen(suf);
    return ls >= lf && memcmp(s + ls - lf, suf, lf) == 0;
}

static const char *inside_steamui(const char *path) {
    const char *at = strstr(path, "/steamui/");
    if (at)
        return at + sizeof("/steamui/") - 1;
    if (strncmp(path, "steamui/", sizeof("steamui/") - 1) == 0)
        return path + sizeof("steamui/") - 1;
    return NULL;
}

// The compatibility UI has shipped in both chunk~*.js and sp.js.
// np_webpatch_transform rejects scripts without matching anchors.
int np_webpatch_should_patch(const char *path) {
    if (!path || !has_suffix(path, ".js"))
        return 0;

    const char *rest = inside_steamui(path);
    if (!rest)
        return 0;

    return strncmp(rest, "localization/", sizeof("localization/") - 1) != 0
        && strncmp(rest, "libraries/", sizeof("libraries/") - 1) != 0;
}

static const char *find_in(const char *s, size_t len, const char *want) {
    size_t n = strlen(want);
    for (size_t i = 0; n <= len && i <= len - n; i++)
        if (s[i] == want[0] && memcmp(s + i, want, n) == 0) return s + i;
    return NULL;
}

static const char *find_barrel(const char *s, size_t len, size_t *span) {
    static const char *const names[] = NP_CX_BARREL_NAMES;
    char anchor[16];
    snprintf(anchor, sizeof anchor, "%s:()=>", names[0]);
    for (const char *at = s; (at = find_in(at, len - (size_t)(at - s), anchor)); at++) {
        const char *open = at, *close = at;
        while (open > s && open[-1] != '{' && open[-1] != '}' && at - open < 16384) open--;
        while ((size_t)(close - s) < len && *close != '}' && close - at < 16384) close++;
        if (open == s || open[-1] != '{' || (size_t)(close - s) >= len || *close != '}') continue;
        int all = 1;
        for (size_t i = 0; all && i < sizeof names / sizeof names[0]; i++) {
            char lead[16], mid[16];
            snprintf(lead, sizeof lead, "{%s:()=>", names[i]);
            snprintf(mid, sizeof mid, ",%s:()=>", names[i]);
            all = find_in(open - 1, (size_t)(close - open) + 1, lead)
               || find_in(open - 1, (size_t)(close - open) + 1, mid);
        }
        if (all) {
            if (span) *span = (size_t)(close - open) + 2;
            return open - 1;
        }
    }
    return NULL;
}

int np_webpatch_has_shape(const uint8_t *src, size_t src_len) {
    for (size_t i = 0; i < NP_SHAPE_COUNT; i++)
        if (count_matches((const char *)src, src_len, g_shapes[i].probe) > 0) return 1;
    return 0;
}

static const char *settle_page(const np_ui_shape_t *shape, const char *s, size_t len,
                               int *gate_on, size_t *live) {
    int page_in = 0, page_missing = 0;
    for (size_t g = 0; g < shape->count; g++)
        if (shape->gates[g].optional == NP_GATE_PAGE) {
            if (gate_on[g]) page_in = 1;
            else page_missing = 1;
        }
    const char *why = !page_in ? NULL
                    : page_missing ? "one of its gates did not match"
                    : shape->gates != g_gates_selecttool_ui && !find_barrel(s, len, NULL)
                    ? "Steam's component barrel lacks a name it takes"
                    : NULL;
    for (size_t g = 0; why && g < shape->count; g++)
        if (shape->gates[g].optional == NP_GATE_PAGE && gate_on[g]) {
            gate_on[g] = 0;
            if (live) (*live)--;
        }
    return why;
}

char *np_webpatch_transform(const uint8_t *src, size_t src_len, size_t *out_len,
                            const char **out_shape) {
    const char *s = (const char *)src;

    if (out_shape)
        *out_shape = NULL;
    if (!g_feat_pinned)
        g_feat_ready_done = 0;
    if (!g_var_pinned)
        g_var_done = 0;

    const np_ui_shape_t *shape = NULL;
    for (size_t i = 0; i < NP_SHAPE_COUNT; i++) {
        if (count_matches(s, src_len, g_shapes[i].probe) == 0)
            continue;
        if (shape) {
            NP_WARN("webpatch: chunk carries both the '%s' and '%s' compat UI, "
                    "refusing to guess which one renders", shape->name, g_shapes[i].name);
            return NULL;
        }
        shape = &g_shapes[i];
    }
    int    fix_on[NP_FIX_COUNT];
    size_t fix_live = 0;
    char *native_mac_js = NULL;
    for (size_t f = 0; f < NP_FIX_COUNT; f++) {
        size_t n = count_matches(s, src_len, g_fixes[f].find);
        fix_on[f] = n == (size_t)g_fixes[f].expect;
        if ((f == NP_NATIVE_MAC_FILTER_FIX || f == NP_UPDATED_NATIVE_MAC_FILTER_FIX ||
             f == NP_UI_NATIVE_MAC_FILTER_FIX) && fix_on[f]) {
            free(native_mac_js);
            native_mac_js = np_nativeplatform_javascript();
        }
        if (fix_on[f]) { fix_live++; continue; }
        if (n)
            NP_WARN("webpatch: fix %zu expected %d occurrence(s), found %zu; "
                    "leaving it alone", f, g_fixes[f].expect, n);
    }
    if (!native_mac_js && (fix_on[NP_NATIVE_MAC_FILTER_FIX] || fix_on[NP_UPDATED_NATIVE_MAC_FILTER_FIX] ||
                           fix_on[NP_UI_NATIVE_MAC_FILTER_FIX])) {
        NP_WARN("webpatch: no platform list from appinfo.vdf, the Apple filter stays stock");
        fix_live -= fix_on[NP_NATIVE_MAC_FILTER_FIX] + fix_on[NP_UPDATED_NATIVE_MAC_FILTER_FIX] +
                    fix_on[NP_UI_NATIVE_MAC_FILTER_FIX];
        fix_on[NP_NATIVE_MAC_FILTER_FIX] = fix_on[NP_UPDATED_NATIVE_MAC_FILTER_FIX] = 0;
        fix_on[NP_UI_NATIVE_MAC_FILTER_FIX] = 0;
    }
    int lib_ui = fix_on[NP_UI_NATIVE_MAC_FILTER_FIX];
    const np_gate_t *lib = lib_ui ? g_library_filters_ui : g_library_filters;
    size_t lib_count = lib_ui ? NP_LIBRARY_FILTER_UI_COUNT : NP_LIBRARY_FILTER_COUNT;
    int library_filter = fix_on[NP_NATIVE_MAC_FILTER_FIX] || fix_on[NP_UPDATED_NATIVE_MAC_FILTER_FIX] || lib_ui;
    int library_on[NP_LIBRARY_FILTER_COUNT + NP_LIBRARY_FILTER_UI_COUNT] = {0};
    for (size_t g = 0; library_filter && g < lib_count; g++) {
        size_t n = count_matches(s, src_len, lib[g].find);
        library_on[g] = n == (size_t)lib[g].expect;
        if (library_on[g] || (!lib_ui && (g == NP_LIBRARY_TOOLBAR || g == NP_LOCALIZED_LIBRARY_TOOLBAR)))
            continue;
        NP_WARN("webpatch: library anchor %zu expected %d occurrence(s), found %zu; "
                "no Windows filter button", g, lib[g].expect, n);
        library_filter = 0;
    }
    if (library_filter && !lib_ui &&
        library_on[NP_LIBRARY_TOOLBAR] == library_on[NP_LOCALIZED_LIBRARY_TOOLBAR]) {
        NP_WARN("webpatch: %s; no Windows filter button",
                library_on[NP_LIBRARY_TOOLBAR] ? "both library toolbar anchors matched"
                                               : "no library toolbar anchor matched");
        library_filter = 0;
    }

    if (!shape && !fix_live) {
        free(native_mac_js);
        return NULL;   // Not the part carrying the compat UI.
    }

    int    gate_on[NP_GATE_MAX] = {0};
    size_t gate_live = 0;
    if (shape) {
        // Older Steam clients render the panel without the live refresh route.
        set_input(IN_DISPLAY_MODES, display_modes_json());
        if (out_shape)
            *out_shape = shape->name;

        int drifted = 0;
        for (size_t g = 0; g < shape->count; g++) {
            size_t n = count_matches(s, src_len, shape->gates[g].find);
            gate_on[g] = n == (size_t)shape->gates[g].expect;
            if (gate_on[g]) { gate_live++; continue; }
            if (shape->gates[g].optional) {
                NP_WARN("webpatch: [%s] optional gate %zu expected %d occurrence(s), "
                        "found %zu; skipping it", shape->name, g, shape->gates[g].expect, n);
            } else {
                NP_WARN("webpatch: [%s] gate %zu expected %d occurrence(s), found %zu",
                        shape->name, g, shape->gates[g].expect, n);
                drifted = 1;
            }
        }
        if (drifted) {
            NP_ERR("webpatch: [%s] compat UI left unpatched, a Steam update moved the "
                   "anchors", shape->name);
            free(native_mac_js);
            return NULL;
        }
        const char *page_out = settle_page(shape, s, src_len, gate_on, &gate_live);
        if (page_out)
            NP_ERR("webpatch: [%s] Default Compatibility Settings left out, %s", shape->name, page_out);
    }

    np_out_t out = {0};
    np_cap_t caps[NP_CAP_MAX];
    if (native_mac_js && (!out_put(&out, native_mac_js, strlen(native_mac_js)) ||
                          !out_put(&out, NP_RUNS_EXE_JS, sizeof(NP_RUNS_EXE_JS) - 1))) {
        free(out.buf);
        free(native_mac_js);
        return NULL;
    }
    free(native_mac_js);
    unsigned char can_start[256] = {0};
    for (size_t g = 0; shape && g < shape->count; g++)
        if (gate_on[g]) mark_start(can_start, shape->gates[g].find);
    for (size_t f = 0; f < NP_FIX_COUNT; f++)
        if (fix_on[f]) mark_start(can_start, g_fixes[f].find);
    for (size_t g = 0; library_filter && g < lib_count; g++)
        if (library_on[g]) mark_start(can_start, lib[g].find);
    for (size_t i = 0; i < src_len; ) {
        size_t plain = i;
        while (plain < src_len && !can_start[(unsigned char)s[plain]]) plain++;
        if (plain > i) {
            if (!out_put(&out, s + i, plain - i)) { free(out.buf); return NULL; }
            i = plain;
            continue;
        }
        const np_gate_t *hit = NULL;
        size_t used = 0;
        for (size_t g = 0; shape && g < shape->count; g++) {
            if (!gate_on[g]) continue;
            used = match_at(s, src_len, i, shape->gates[g].find, caps);
            if (used) { hit = &shape->gates[g]; break; }
        }
        for (size_t f = 0; !hit && f < NP_FIX_COUNT; f++) {
            if (!fix_on[f]) continue;
            used = match_at(s, src_len, i, g_fixes[f].find, caps);
            if (used) { hit = &g_fixes[f]; break; }
        }
        for (size_t g = 0; !hit && library_filter && g < lib_count; g++) {
            if (!library_on[g]) continue;
            used = match_at(s, src_len, i, lib[g].find, caps);
            if (used) { hit = &lib[g]; break; }
        }
        int ok = hit ? out_expand(&out, hit->replace, caps)
                     : out_put(&out, s + i, 1);
        if (!ok) { free(out.buf); return NULL; }
        i += hit ? used : 1;
    }

    if (!out_reserve(&out, 0)) { free(out.buf); return NULL; }
    out.buf[out.len] = '\0';
    *out_len = out.len;
    if (library_filter) NP_LOG("webpatch: Windows library filter button added");
    NP_LOG("webpatch: [%s] %zu gates, %zu fixes applied",
           shape ? shape->name : "no compat UI", gate_live, fix_live);
    return out.buf;
}
