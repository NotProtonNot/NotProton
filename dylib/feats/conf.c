#include "conf.h"

#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct {
    const char   *name;
    unsigned char most;      // how many times it may be given
    unsigned char required;
} np_conf_spec_t;

// Cardinality lives here and nowhere else, so the tables are the schema.
static const np_conf_spec_t kPlugin[] = {
    { "label", 1, 1 },     { "description", 1, 0 }, { "description_on", 16, 0 },
    { "section", 1, 0 },   { "on", 1, 0 },          { "off", 1, 0 },
    { "depends", 1, 0 },   { "requires", 4, 0 },    { "inject", 1, 0 },
    { "env", 16, 0 },      { "overrides", 1, 0 },   { "stage", 1, 0 },
    { "stage32", 1, 0 },
    { "compatible_with", 8, 0 }, { "tools", 8, 0 }, { "type", 1, 0 },
    { "choice", 16, 0 },
    { "min", 1, 0 },
    { "max", 1, 0 },       { "step", 1, 0 },        { "default", 1, 0 },
    { "suffix", 1, 0 },    { "hide_crossover", 1, 0 }, { "apps", 128, 0 },
    { "patch", 16, 0 },    { "variants", 8, 0 },    { "group", 1, 0 },
    { "improves", 128, 0 }, { "needed_for", 128, 0 }, { "launcher", 1, 0 },
    { "launch", 16, 0 },     { "present", 16, 0 },
    { "prelaunch", 1, 0 },   { "postexit", 1, 0 },    { "name", 1, 0 },
    { "graphics_backends", 1, 0 }, { "processes", 8, 0 },
    { "open", 4, 0 },        { "run", 4, 0 },         { "button", 4, 0 },
    { "missing", 4, 0 },
    { NULL, 0, 0 }
};

// choice = tl = Superior esquerdo relabels the conf's tl choice. launch, improves and needed_for work the same way.
static const np_conf_spec_t kLang[] = {
    { "name", 1, 0 },    { "label", 1, 0 },  { "description", 1, 0 }, { "description_on", 16, 0 },
    { "group", 1, 0 },   { "suffix", 1, 0 }, { "choice", 16, 0 },     { "launch", 16, 0 },
    { "improves", 128, 0 }, { "needed_for", 128, 0 }, { "button", 4, 0 },
    { NULL, 0, 0 }
};

// label and variant fall back to the record's id, so a variant that is the only one in
// its group says its name once.
static const np_conf_spec_t kVariant[] = {
    { "label", 1, 0 }, { "variant", 1, 0 }, { "src", 1, 1 }, { "dst", 1, 1 },
    { "build", 8, 0 }, { "remove", 32, 0 }, { "apps", 16, 0 }, { NULL, 0, 0 }
};

static int conf_space(char c) { return c == ' ' || (c >= '\t' && c <= '\r'); }

static void conf_trim(char *v) {
    size_t n = strlen(v);
    while (n && conf_space(v[n - 1])) v[--n] = 0;
}

static const np_conf_spec_t *conf_spec(np_conf_kind kind, const char *name) {
    const np_conf_spec_t *s = kind == NP_CONF_PLUGIN ? kPlugin : kind == NP_CONF_LANG ? kLang : kVariant;
    for (; s->name; s++)
        if (strcmp(s->name, name) == 0) return s;
    return NULL;
}

int np_conf_rec_copy(np_conf_rec_t *dst, const np_conf_rec_t *src) {
    memset(dst, 0, sizeof(*dst));
    if (src->kvlen && !(dst->kv = malloc((size_t)src->kvlen))) return 0;
    memcpy(dst->id, src->id, sizeof(dst->id));
    if (src->kvlen) memcpy(dst->kv, src->kv, (size_t)src->kvlen);
    dst->nkv = src->nkv;
    dst->kvlen = dst->kvcap = src->kvlen;
    return 1;
}

static void conf_rec_free(np_conf_rec_t *rec) {
    free(rec->kv);
    memset(rec, 0, sizeof(*rec));
}

void np_conf_recs_free(np_conf_rec_t *list, int count) {
    if (!list) return;
    for (int i = 0; i < count; i++) free(list[i].kv);
    free(list);
}

// *iter is a byte offset into kv.
int np_conf_next(const np_conf_rec_t *rec, int *iter, const char **name, const char **value) {
    if (*iter < 0 || *iter >= rec->kvlen) return 0;
    const char *p = rec->kv + *iter;
    *name = p;
    *value = p + strlen(p) + 1;
    *iter = (int)(*value + strlen(*value) + 1 - rec->kv);
    return 1;
}

static const char *conf_room(np_conf_rec_t *rec, size_t need) {
    size_t want = (size_t)rec->kvlen + need;
    if (want > NP_CONF_ROW_MAX) return NP_CONF_ROW_LONG;
    if (want <= (size_t)rec->kvcap) return NULL;
    size_t cap = rec->kvcap ? (size_t)rec->kvcap : 512;
    while (cap < want) cap *= 2;
    if (cap > NP_CONF_ROW_MAX) cap = NP_CONF_ROW_MAX;
    char *grown = realloc(rec->kv, cap);
    if (!grown) return NP_CONF_NO_MEMORY;
    rec->kv = grown;
    rec->kvcap = (int)cap;
    return NULL;
}

const char *np_conf_get(const np_conf_rec_t *rec, const char *name) {
    const char *n, *v;
    int it = 0;
    while (np_conf_next(rec, &it, &n, &v))
        if (strcmp(n, name) == 0) return v;
    return NULL;
}

int np_conf_count(const np_conf_rec_t *rec, const char *name) {
    const char *n, *v;
    int it = 0, count = 0;
    while (np_conf_next(rec, &it, &n, &v))
        if (strcmp(n, name) == 0) count++;
    return count;
}

static int conf_tool_match(const char *pat, const char *name) {
    size_t n = strlen(pat);
    if (!name || !*name) return 0;
    if (n && pat[n - 1] == '*') return strncmp(name, pat, n - 1) == 0;
    return strcmp(name, pat) == 0;
}

int np_conf_tools_rec(const np_conf_rec_t *list, int count, int r) {
    for (int depth = 0; r >= 0 && r < count && depth <= 32; depth++) {
        if (np_conf_get(&list[r], "compatible_with") || np_conf_get(&list[r], "tools")) return r;
        const char *dep = np_conf_get(&list[r], "depends");
        if (!dep) break;
        int next = -1;
        for (int i = 0; i < count && next < 0; i++)
            if (strcmp(list[i].id, dep) == 0) next = i;
        r = next;
    }
    return -1;
}

int np_conf_for_tool(const np_conf_rec_t *list, int count, int r, const char *tool, const char *flavor) {
    int t = np_conf_tools_rec(list, count, r);
    if (t >= 0) {
        const char *n, *v;
        for (int it = 0; np_conf_next(&list[t], &it, &n, &v);) {
            if (strcmp(n, "compatible_with") != 0 && strcmp(n, "tools") != 0) continue;
            if (conf_tool_match(v, tool) || conf_tool_match(v, flavor)) return 1;
        }
        return 0;
    }
    static const char *const fallback[] = { "rosetta", "fex" };
    for (int i = 0; i < 2; i++)
        if (conf_tool_match(fallback[i], tool) || conf_tool_match(fallback[i], flavor)) return 1;
    return 0;
}

static int conf_id_ok(np_conf_kind kind, const char *id) {
    if (strlen(id) >= NP_CONF_ID_MAX) return 0;
    if (kind != NP_CONF_VARIANT) {
        if (strncmp(id, "NOTPROTON_", 10) != 0 || !id[10]) return 0;
        for (const char *p = id + 10; *p; p++)
            if (!((*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '_')) return 0;
        return 1;
    }
    if (strlen(id) > 64 || !*id) return 0;
    if (!((id[0] >= 'A' && id[0] <= 'Z') || (id[0] >= 'a' && id[0] <= 'z') ||
          (id[0] >= '0' && id[0] <= '9'))) return 0;
    for (const char *p = id; *p; p++)
        if (!((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') ||
              (*p >= '0' && *p <= '9') || *p == '.' || *p == '_' || *p == '-')) return 0;
    return 1;
}

// Deliberately narrower than strtod, which also takes hex, inf and nan: this is the
// same grammar the awk in compat_run.sh matches. 1e999 is grammatical but would reach
// the panel as inf, which is not a number JavaScript can parse.
int np_conf_num(const char *v) {
    const char *start = v;
    int digits = 0;
    if (*v == '+' || *v == '-') v++;
    while (*v >= '0' && *v <= '9') { v++; digits++; }
    if (*v == '.') {
        v++;
        while (*v >= '0' && *v <= '9') { v++; digits++; }
    }
    if (!digits) return 0;
    if (*v == 'e' || *v == 'E') {
        v++;
        if (*v == '+' || *v == '-') v++;
        if (!(*v >= '0' && *v <= '9')) return 0;
        while (*v >= '0' && *v <= '9') v++;
    }
    return !*v && isfinite(strtod(start, NULL));
}

static double conf_dbl(const char *v) { return strtod(v, NULL); }

size_t np_conf_choice(const char *v, const char **label) {
    const char *eq = strchr(v, '=');
    size_t vlen = eq ? (size_t)(eq - v) : strlen(v);
    while (vlen && conf_space(v[vlen - 1])) vlen--;
    if (label) {
        const char *l = eq ? eq + 1 : "";
        while (conf_space(*l)) l++;
        *label = *l ? l : NULL;
    }
    return vlen;
}

// A choice is "<value> = <label>"; the value is what has to be matched.
static int conf_choice_has(const np_conf_rec_t *rec, const char *want) {
    const char *n, *v;
    int it = 0;
    size_t len = strlen(want);
    while (np_conf_next(rec, &it, &n, &v)) {
        if (strcmp(n, "choice") != 0) continue;
        if (np_conf_choice(v, NULL) == len && strncmp(v, want, len) == 0) return 1;
    }
    return 0;
}

static int conf_tool_ok(const char *v) {
    size_t n = strlen(v);
    if (!n) return 0;
    if (v[n - 1] == '*') n--;
    if (!n) return strcmp(v, "*") == 0;
    for (size_t i = 0; i < n; i++)
        if (!((v[i] >= 'A' && v[i] <= 'Z') || (v[i] >= 'a' && v[i] <= 'z') ||
              (v[i] >= '0' && v[i] <= '9') || v[i] == '.' || v[i] == '_' || v[i] == '-'))
            return 0;
    return 1;
}

static int conf_app_ok(const char *v) {
    size_t n = strlen(v);
    if (!n || n > 10 || v[0] == '0') return 0;
    for (size_t i = 0; i < n; i++)
        if (v[i] < '0' || v[i] > '9') return 0;
    return strtoull(v, NULL, 10) <= 4294967295ULL;
}

static size_t conf_for_app(const char *v) {
    const char *sp = strchr(v, ' ');
    return sp ? (size_t)(sp - v) : strlen(v);
}

// "<appid>" or "<appid> <what it fixes in that game>"
static int conf_for_ok(const char *v) {
    char app[16];
    size_t n = conf_for_app(v);
    if (!n || n >= sizeof(app)) return 0;
    memcpy(app, v, n);
    app[n] = 0;
    if (!conf_app_ok(app)) return 0;
    const char *t = v + n;
    while (*t == ' ') t++;
    if (strlen(t) > 200) return 0;
    for (; *t; t++)
        if ((unsigned char)*t < 0x20 || *t == 0x7f) return 0;
    return 1;
}

static int conf_has_app(const np_conf_rec_t *rec, const char *field, const char *want) {
    const char *n, *v;
    int it = 0;
    size_t len = conf_for_app(want);
    while (np_conf_next(rec, &it, &n, &v))
        if (strcmp(n, field) == 0 && conf_for_app(v) == len && strncmp(v, want, len) == 0) return 1;
    return 0;
}

static int conf_name_ok(const char *v) {
    size_t n = strlen(v);
    if (!n || n > 64) return 0;
    for (size_t i = 0; i < n; i++)
        if ((unsigned char)v[i] < 0x20 || v[i] == 0x7f) return 0;
    return 1;
}

static int conf_process_ok(const char *v) {
    size_t n = strlen(v);
    if (!n || n > 64) return 0;
    for (size_t i = 0; i < n; i++)
        if ((unsigned char)v[i] < 0x20 || v[i] == 0x7f || strchr("/\\,|:", v[i])) return 0;
    return 1;
}

// The values CX_GRAPHICS_BACKEND takes, space separated, each once.
static int conf_backends_ok(const char *v) {
    static const char *const known[] = { "auto", "d3dmetal", "dxmt", "dxvk", "wined3d" };
    unsigned seen = 0;
    while (*v) {
        size_t len = strcspn(v, " "), k;
        if (len) {
            for (k = 0; k < sizeof known / sizeof *known; k++)
                if (strlen(known[k]) == len && strncmp(v, known[k], len) == 0) break;
            if (k == sizeof known / sizeof *known || (seen & (1u << k))) return 0;
            seen |= 1u << k;
        }
        v += len;
        while (*v == ' ') v++;
    }
    return seen != 0;
}

static int conf_group_ok(const char *v) {
    size_t n = strlen(v), level = 0;
    if (!n || n > 64) return 0;
    for (size_t i = 0; i <= n; i++) {
        if (i == n || v[i] == '/') {
            if (!level) return 0;
            level = 0;
        } else if ((unsigned char)v[i] < 0x20 || v[i] == 0x7f) {
            return 0;
        } else if (v[i] != ' ') {
            level++;
        }
    }
    return 1;
}

int np_conf_home_path(char *out, size_t size, const char *home, const char *rel) {
    if (!rel || !*rel) return 0;
    if (*rel == '/') return snprintf(out, size, "%s", rel) < (int)size;
    if (strncmp(rel, "~/", 2) == 0) rel += 2;
    else if (strncmp(rel, "$HOME/", 6) == 0) rel += 6;
    return snprintf(out, size, "%s/%s", home, rel) < (int)size;
}

int np_conf_launch(const char *v, np_conf_launch_t *out) {
    const char *eq = strchr(v, '=');
    if (!eq) return 0;
    const char *end = eq;
    while (end > v && conf_space(end[-1])) end--;
    out->label_len = (size_t)(end - v);

    const char *f = eq + 1;
    while (conf_space(*f)) f++;
    eq = strchr(f, '=');
    end = eq ? eq : f + strlen(f);
    out->args = eq ? eq + 1 : end;
    while (conf_space(*out->args)) out->args++;
    while (end > f && conf_space(end[-1])) end--;
    out->file = f;
    out->file_len = (size_t)(end - f);
    return out->label_len && out->file_len && *f != '/' && !memmem(f, out->file_len, "..", 2);
}

static int conf_present_ok(const char *v) {
    size_t n = strlen(v);
    if (!n || n > 255 || *v == '/' || strstr(v, "..")) return 0;
    for (size_t i = 0; i < n; i++)
        if ((unsigned char)v[i] < 0x20 || v[i] == 0x7f) return 0;
    return 1;
}

// The open field takes an https page or a local path. The run and missing fields take only a local path.
static int conf_open_ok(const char *v, int pages) {
    size_t n = strlen(v);
    int web = strncmp(v, "https://", 8) == 0;
    if (web && !pages) return 0;
    if (n > (web ? 2047u : 1023u) || (web ? n == 8 : !n) || (!web && (strstr(v, "..") || strstr(v, "://"))))
        return 0;
    for (size_t i = 0; i < n; i++)
        if ((unsigned char)v[i] < 0x20 || v[i] == 0x7f || (web && v[i] == ' ')) return 0;
    return 1;
}

static int conf_button_ok(const char *v) {
    size_t n = strlen(v);
    if (n > 64) return 0;
    for (size_t i = 0; i < n; i++)
        if ((unsigned char)v[i] < 0x20 || v[i] == 0x7f) return 0;
    return 1;
}

// nothing on a button row turns on, so no env, inject and so on
static const char *const kButtonFields[] = {
    "label", "description", "type", "open", "run", "button", "missing", "depends", "group", "section",
    "compatible_with", "tools", "apps", "present", "graphics_backends", "hide_crossover", "name", NULL
};

static int conf_env_ok(const char *v) {
    const char *eq = strchr(v, '=');
    if (!eq || eq == v) return 0;
    if (!((*v >= 'A' && *v <= 'Z') || *v == '_')) return 0;
    for (const char *p = v; p < eq; p++)
        if (!((*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '_')) return 0;
    return 1;
}

static int conf_hex(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

// Same rules as parse_patch in plugin_host.c and patchok in compat_run.sh
static int conf_patch_ok(const char *v) {
    const char *colon = strchr(v, ':'), *p = v;
    size_t mod = 0;
    if (!colon) return 0;
    while (p < colon && *p == ' ') p++;
    for (; p < colon && *p != ' ' && *p != '/'; p++, mod++)
        if (!((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') ||
              *p == '_' || *p == '.' || *p == '+' || *p == '-')) return 0;
    if (*p == '/') {
        const char *a = ++p;
        while (p < colon && *p != ' ') p++;
        size_t n = (size_t)(p - a);
        if (!((n == 6 && !memcmp(a, "x86_64", 6)) || (n == 5 && !memcmp(a, "arm64", 5)) ||
              (n == 4 && !memcmp(a, "i386", 4)))) return 0;
    }
    while (p < colon && *p == ' ') p++;
    if (!mod || mod > 63 || p != colon) return 0;
    int forms = 0;
    for (p = colon + 1;;) {
        int bytes = 0, fixed = 0, writes = 0;
        for (;;) {
            while (*p == ' ') p++;
            if (!*p || *p == '|') break;
            if (p[0] == '?' && p[1] == '?') {
                p += 2;
            } else if (conf_hex(p[0]) && conf_hex(p[1])) {
                fixed++;
                p += 2;
                if (*p == '=') {
                    if (!conf_hex(p[1]) || !conf_hex(p[2])) return 0;
                    writes++;
                    p += 3;
                }
            } else {
                return 0;
            }
            if (*p && *p != ' ' && *p != '|') return 0;
            bytes++;
        }
        if (++forms > 4 || bytes > 128 || !writes || fixed < 4) return 0;
        if (!*p) return 1;
        p++;
    }
}

// dst may be the CrossOver folder itself, a remove has to name something under it.
static int conf_rel_ok(const char *v, int may_be_top) {
    int named = 0;
    if (v[0] == '/' || strstr(v, "..")) return 0;
    for (const char *p = v; *p; p++)
        if (*p != '/' && *p != '.') named = 1;
    return may_be_top || named;
}

// The charset compat_run.sh allows in np_build, so a build that can never match is refused.
static int conf_build_ok(const char *v) {
    for (const char *p = v; *p; p++)
        if (!((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') ||
              (*p >= '0' && *p <= '9') || *p == '.' || *p == '-')) return 0;
    return 1;
}

// What a record needs beyond the grammar: the fields the tables mark required, and the
// rules a value has to keep. Returns a code, with *detail set when it names a field.
static const char *conf_schema(const np_conf_rec_t *rec, np_conf_kind kind,
                               const char **detail) {
    const np_conf_spec_t *s = kind == NP_CONF_PLUGIN ? kPlugin : kind == NP_CONF_LANG ? kLang : kVariant;
    const char *type, *mn, *mx, *step, *dflt, *n, *v;
    int it = 0, values;

    for (; s->name; s++)
        if (s->required && !np_conf_get(rec, s->name)) {
            *detail = s->name;
            return NP_CONF_REQUIRED;
        }

    if (kind == NP_CONF_LANG) {
        while (np_conf_next(rec, &it, &n, &v)) {
            const char *lab = NULL;
            if (strcmp(n, "choice") == 0 && (!np_conf_choice(v, &lab) || !lab)) {
                *detail = "choice";
                return NP_CONF_BAD_VALUE;
            }
            if (strcmp(n, "launch") == 0 && !np_conf_launch(v, &(np_conf_launch_t){0})) {
                *detail = "launch";
                return NP_CONF_BAD_VALUE;
            }
            if (strcmp(n, "group") == 0 && !conf_group_ok(v)) {
                *detail = "group";
                return NP_CONF_BAD_VALUE;
            }
            if (strcmp(n, "name") == 0 && !conf_name_ok(v)) {
                *detail = "name";
                return NP_CONF_BAD_VALUE;
            }
            // A game with no reason has nothing to translate.
            if ((strcmp(n, "improves") == 0 || strcmp(n, "needed_for") == 0)
                && (!conf_for_ok(v) || !strchr(v, ' '))) {
                *detail = n;
                return NP_CONF_BAD_VALUE;
            }
        }
        return NULL;
    }

    if (kind == NP_CONF_VARIANT) {
        const char *dst = np_conf_get(rec, "dst");
        if (!conf_rel_ok(dst, 1)) {
            *detail = "dst";
            return NP_CONF_BAD_VALUE;
        }
        while (np_conf_next(rec, &it, &n, &v)) {
            if (strcmp(n, "remove") == 0 && !conf_rel_ok(v, 0)) {
                *detail = "remove";
                return NP_CONF_BAD_VALUE;
            }
            if (strcmp(n, "build") == 0 && !conf_build_ok(v)) {
                *detail = "build";
                return NP_CONF_BAD_VALUE;
            }
            if (strcmp(n, "apps") == 0 && !conf_app_ok(v)) {
                *detail = "apps";
                return NP_CONF_BAD_VALUE;
            }
        }
        return NULL;
    }

    while (np_conf_next(rec, &it, &n, &v)) {
        if (strcmp(n, "env") == 0 && !conf_env_ok(v)) {
            *detail = "env";
            return NP_CONF_BAD_VALUE;
        }
        if (strcmp(n, "choice") == 0 && !np_conf_choice(v, NULL)) {
            *detail = "choice";
            return NP_CONF_BAD_VALUE;
        }
        if ((strcmp(n, "compatible_with") == 0 || strcmp(n, "tools") == 0) && !conf_tool_ok(v)) {
            *detail = n[0] == 't' ? "tools" : "compatible_with";
            return NP_CONF_BAD_VALUE;
        }
        if (strcmp(n, "apps") == 0 && !conf_app_ok(v)) {
            *detail = "apps";
            return NP_CONF_BAD_VALUE;
        }
        if (strcmp(n, "improves") == 0 && (!conf_for_ok(v) || np_conf_get(rec, "type"))) {
            *detail = "improves";
            return NP_CONF_BAD_VALUE;
        }
        if (strcmp(n, "needed_for") == 0 && (!conf_for_ok(v) || np_conf_get(rec, "type"))) {
            *detail = "needed_for";
            return NP_CONF_BAD_VALUE;
        }
        if (strcmp(n, "present") == 0 && !conf_present_ok(v)) {
            *detail = "present";
            return NP_CONF_BAD_VALUE;
        }
        if (strcmp(n, "launch") == 0 && !np_conf_launch(v, &(np_conf_launch_t){0})) {
            *detail = "launch";
            return NP_CONF_BAD_VALUE;
        }
        if (strcmp(n, "hide_crossover") == 0 && strcmp(v, "1") != 0) {
            *detail = "hide_crossover";
            return NP_CONF_BAD_VALUE;
        }
        if (strcmp(n, "patch") == 0 && !conf_patch_ok(v)) {
            *detail = "patch";
            return NP_CONF_BAD_VALUE;
        }
        if (strcmp(n, "variants") == 0 && !conf_id_ok(NP_CONF_VARIANT, v)) {
            *detail = "variants";
            return NP_CONF_BAD_VALUE;
        }
        if (strcmp(n, "group") == 0 && !conf_group_ok(v)) {
            *detail = "group";
            return NP_CONF_BAD_VALUE;
        }
        if (strcmp(n, "name") == 0 && !conf_name_ok(v)) {
            *detail = "name";
            return NP_CONF_BAD_VALUE;
        }
        if (strcmp(n, "processes") == 0 && !conf_process_ok(v)) {
            *detail = "processes";
            return NP_CONF_BAD_VALUE;
        }
        if (strcmp(n, "graphics_backends") == 0 && !conf_backends_ok(v)) {
            *detail = "graphics_backends";
            return NP_CONF_BAD_VALUE;
        }
        if (strcmp(n, "open") == 0 && !conf_open_ok(v, 1)) {
            *detail = "open";
            return NP_CONF_BAD_VALUE;
        }
        if ((strcmp(n, "run") == 0 || strcmp(n, "missing") == 0) && !conf_open_ok(v, 0)) {
            *detail = n;
            return NP_CONF_BAD_VALUE;
        }
        if (strcmp(n, "button") == 0 && !conf_button_ok(v)) {
            *detail = "button";
            return NP_CONF_BAD_VALUE;
        }
    }
    // Checked last ala compat_run.sh
    for (it = 0; np_conf_next(rec, &it, &n, &v);) {
        if (strcmp(n, "needed_for") == 0 && conf_has_app(rec, "improves", v)) {
            *detail = "needed_for";
            return NP_CONF_BAD_VALUE;
        }
    }
    if (np_conf_get(rec, "hide_crossover") && !np_conf_get(rec, "compatible_with")
        && !np_conf_get(rec, "tools")) {
        *detail = "compatible_with";
        return NP_CONF_REQUIRED;
    }
    // plugin-host's names are 64 bytes
    if (np_conf_get(rec, "patch") && strlen(rec->id) >= 64) return NP_CONF_BAD_ID;
    // A parent is looked up by id at launch, so it has to be one.
    v = np_conf_get(rec, "depends");
    if (v && !conf_id_ok(NP_CONF_PLUGIN, v)) {
        *detail = "depends";
        return NP_CONF_BAD_VALUE;
    }
    v = np_conf_get(rec, "section");
    if (v && strcmp(v, "dev") != 0) {
        *detail = "section";
        return NP_CONF_BAD_VALUE;
    }

    type = np_conf_get(rec, "type");
    if (!type || strcmp(type, "button") != 0) {
        if (np_conf_get(rec, "open") || np_conf_get(rec, "run") || np_conf_get(rec, "button")
            || np_conf_get(rec, "missing")) {
            *detail = np_conf_get(rec, "open") ? "open" : np_conf_get(rec, "run") ? "run"
                    : np_conf_get(rec, "button") ? "button" : "missing";
            return NP_CONF_NOT_FOR_TYPE;
        }
    }
    if (!type) return NULL;
    if (strcmp(type, "button") == 0) {
        for (it = 0; np_conf_next(rec, &it, &n, &v);) {
            const char *const *ok = kButtonFields;
            while (*ok && strcmp(*ok, n) != 0) ok++;
            if (!*ok) {
                *detail = n;
                return NP_CONF_NOT_FOR_TYPE;
            }
        }
        int actions = np_conf_count(rec, "open") + np_conf_count(rec, "run");
        int labels = np_conf_count(rec, "button");
        if (!actions) {
            *detail = "open";
            return NP_CONF_REQUIRED;
        }
        // Each button needs text if there's more than one.
        if (actions > 4 || (labels != actions && !(actions == 1 && !labels))) return NP_CONF_BUTTON_SHAPE;
        return NULL;
    }
    values = np_conf_count(rec, "choice");
    mn = np_conf_get(rec, "min");
    mx = np_conf_get(rec, "max");
    step = np_conf_get(rec, "step");
    dflt = np_conf_get(rec, "default");

    if (strcmp(type, "choice") == 0) {
        if (!values) {
            *detail = "choice";
            return NP_CONF_REQUIRED;
        }
        return NULL;
    }
    if (strcmp(type, "slider") != 0) {
        *detail = type;
        return NP_CONF_BAD_TYPE;
    }
    // A slider is a range or a ladder, never both, never neither, never one notch.
    if ((values && (mn || mx)) || (!values && !(mn && mx)) || values == 1)
        return NP_CONF_SLIDER_SHAPE;
    if (values) {
        if (dflt && !conf_choice_has(rec, dflt)) return NP_CONF_BAD_DEFAULT;
        return NULL;
    }
    if (!np_conf_num(mn)) { *detail = "min"; return NP_CONF_BAD_VALUE; }
    if (!np_conf_num(mx) || conf_dbl(mx) <= conf_dbl(mn)) { *detail = "max"; return NP_CONF_BAD_VALUE; }
    if (step && (!np_conf_num(step) || conf_dbl(step) <= 0)) { *detail = "step"; return NP_CONF_BAD_VALUE; }
    if (dflt && (!np_conf_num(dflt) || conf_dbl(dflt) < conf_dbl(mn) || conf_dbl(dflt) > conf_dbl(mx)))
        return NP_CONF_BAD_DEFAULT;
    return NULL;
}

// Ids and the record cap are per directory, counted across its files.
typedef struct {
    char ids[NP_CONF_RECORDS_MAX][NP_CONF_ID_MAX];
    int  count;
} conf_seen_t;

static const char *conf_admit(conf_seen_t *seen, const char *id) {
    for (int i = 0; i < seen->count; i++)
        if (strcmp(seen->ids[i], id) == 0) return NP_CONF_DUP_ID;
    if (seen->count >= NP_CONF_RECORDS_MAX) return NP_CONF_LIMIT;
    snprintf(seen->ids[seen->count++], NP_CONF_ID_MAX, "%s", id);
    return NULL;
}

static void conf_emit(np_conf_rec_t *rec, np_conf_kind kind, const char *code,
                      const char *detail, const np_conf_sink_t *sink, void *ctx,
                      conf_seen_t *seen) {
    if (*rec->id) {
        if (!code) code = conf_schema(rec, kind, &detail);
        if (!code && (code = conf_admit(seen, rec->id))) detail = NULL;
        if (!code && sink->record) code = sink->record(rec, ctx, &detail);
        if (code && sink->refused) sink->refused(rec->id, code, detail, ctx);
    }
    rec->id[0] = 0;
    rec->nkv = rec->kvlen = 0;
}

static void conf_read_file(const char *path, const char *shown, np_conf_kind kind,
                           const np_conf_sink_t *sink, void *ctx, conf_seen_t *seen) {
    char line[NP_CONF_LINE + 2];
    char unknown[64];
    np_conf_rec_t rec;
    const char *code = NULL, *detail = NULL;
    int seen_header = 0, dropped = 0;
    FILE *fp;

    if (!(fp = fopen(path, "r"))) {
        if (sink->refused) sink->refused(shown, NP_CONF_UNREADABLE, NULL, ctx);
        return;
    }
    // awk never sees a file with no lines, so neither does a sink.
    {
        int c = fgetc(fp);
        if (c == EOF) { fclose(fp); return; }
        ungetc(c, fp);
    }
    if (sink->file) sink->file(shown, ctx);
    memset(&rec, 0, sizeof(rec));
    while (fgets(line, sizeof(line), fp)) {
        char *eq, *v, *k = line;
        const np_conf_spec_t *spec;
        size_t len = strcspn(line, "\n");

        if (len >= NP_CONF_LINE) {
            if (sink->refused) sink->refused(shown, NP_CONF_LINE_LONG, NULL, ctx);
            dropped = 1;
            break;
        }
        line[len] = 0;
        while (conf_space(*k)) k++;
        if (!*k || *k == '#') continue;

        if (*k == '[') {
            char *close = strrchr(k, ']');
            if (!close) {
                // Not a header at all, so it is a field line with no "=".
                continue;
            }
            *close = 0;
            conf_emit(&rec, kind, code, detail, sink, ctx, seen);
            code = NULL;
            detail = NULL;
            k++;
            while (conf_space(*k)) k++;
            conf_trim(k);
            seen_header = 1;
            if (!*k) {
                if (sink->refused) sink->refused(shown, NP_CONF_BAD_ID, NULL, ctx);
            } else if (snprintf(rec.id, sizeof(rec.id), "%s", k) >= (int)sizeof(rec.id) ||
                       !conf_id_ok(kind, rec.id)) {
                code = NP_CONF_BAD_ID;
            }
            continue;
        }
        if (!(eq = strchr(k, '='))) continue;
        if (!seen_header) {
            if (sink->refused) sink->refused(shown, NP_CONF_NO_HEADER, NULL, ctx);
            dropped = 1;
            break;
        }
        if (code) continue;   // record already refused, skip to the next header
        *eq = 0;
        v = eq + 1;
        conf_trim(k);
        while (conf_space(*v)) v++;
        conf_trim(v);
        if (!(spec = conf_spec(kind, k))) {
            // k points into line, which the next read overwrites.
            snprintf(unknown, sizeof(unknown), "%s", k);
            // An unknown field drops only itself, so a newer .lang file still loads.
            if (kind == NP_CONF_LANG) {
                if (sink->refused) sink->refused(rec.id, NP_CONF_UNKNOWN, *unknown ? unknown : NULL, ctx);
                continue;
            }
            code = NP_CONF_UNKNOWN;
            detail = *unknown ? unknown : NULL;
            continue;
        }
        if (!*v) { code = NP_CONF_EMPTY; detail = spec->name; continue; }
        if (strchr(v, '\t')) { code = NP_CONF_TAB; detail = spec->name; continue; }
        if (np_conf_count(&rec, spec->name) >= spec->most) {
            code = spec->most == 1 ? NP_CONF_DUP_FIELD : NP_CONF_LIMIT;
            detail = spec->name;
            continue;
        }
        if ((code = conf_room(&rec, strlen(spec->name) + strlen(v) + 2))) {
            detail = spec->name;
            continue;
        }
        memcpy(rec.kv + rec.kvlen, spec->name, strlen(spec->name) + 1);
        rec.kvlen += (int)strlen(spec->name) + 1;
        memcpy(rec.kv + rec.kvlen, v, strlen(v) + 1);
        rec.kvlen += (int)strlen(v) + 1;
        rec.nkv++;
    }
    if (!dropped) conf_emit(&rec, kind, code, detail, sink, ctx, seen);
    conf_rec_free(&rec);
    fclose(fp);
}

static int conf_cmp(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static int conf_has_suffix(const char *s, const char *suf) {
    size_t n = strlen(s), m = strlen(suf);
    return n >= m && strcmp(s + n - m, suf) == 0;
}

#define CONF_LANG_FILES_MAX 64

// Caller frees.
static char **conf_list(const char *dir, const char *suffix, int *count) {
    char **names = NULL;
    struct dirent *de;
    DIR *d = opendir(dir);

    *count = 0;
    if (!d) return NULL;
    while ((de = readdir(d))) {
        char **grown;
        if (de->d_name[0] == '.' || !conf_has_suffix(de->d_name, suffix)) continue;
        // A tab or a newline in the name would break the normalised lines.
        if (strchr(de->d_name, '\t') || strchr(de->d_name, '\n')) continue;
        if (!(grown = realloc(names, (size_t)(*count + 1) * sizeof(*names)))) break;
        names = grown;
        if (!(names[*count] = strdup(de->d_name))) break;
        (*count)++;
    }
    closedir(d);
    if (names) qsort(names, (size_t)*count, sizeof(*names), conf_cmp);
    return names;
}

static int conf_is_file(const char *dir, const char *name) {
    char path[2048];
    struct stat st;
    return snprintf(path, sizeof(path), "%s/%s", dir, name) < (int)sizeof(path)
        && stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static int conf_same_dir(const char *a, const char *b) {
    struct stat x, y;
    return stat(a, &x) == 0 && stat(b, &y) == 0 && x.st_dev == y.st_dev && x.st_ino == y.st_ino;
}

static void conf_read_both(const char *dir, const char *over, const char *shown_dir, np_conf_kind kind,
                           const np_conf_sink_t *sink, void *ctx) {
    const char *suffix = kind == NP_CONF_LANG ? ".lang" : ".conf";
    int nb = 0, no = 0, ib = 0, io = 0, langs = 0;
    if (over && (!*over || conf_same_dir(dir, over))) over = NULL;
    char **base = conf_list(dir, suffix, &nb);
    char **over_names = over ? conf_list(over, suffix, &no) : NULL;
    conf_seen_t *seen = calloc(1, sizeof(*seen));
    while (ib < nb || io < no) {
        int from_base = io == no || (ib < nb && strcmp(base[ib], over_names[io]) < 0);
        char *name = from_base ? base[ib++] : over_names[io++];
        const char *from = from_base ? dir : over;
        char path[2048], shown[2048];
        if (from_base && over && conf_is_file(over, name)) {
            free(name);
            continue;
        }
        snprintf(path, sizeof(path), "%s/%s", from, name);
        snprintf(shown, sizeof(shown), "%s%s%s", shown_dir ? shown_dir : "",
                 shown_dir && *shown_dir ? "/" : "", name);
        // Ids only clash within one .lang file.
        if (seen && kind == NP_CONF_LANG) {
            memset(seen, 0, sizeof(*seen));
            const char *code = !np_conf_lang_of(name, NULL, 0) ? NP_CONF_BAD_NAME
                             : langs == CONF_LANG_FILES_MAX ? NP_CONF_LIMIT : NULL;
            if (code) {
                if (sink->refused) sink->refused(shown, code, NULL, ctx);
                free(name);
                continue;
            }
            langs++;
        }
        if (seen) conf_read_file(path, shown, kind, sink, ctx, seen);
        free(name);
    }
    free(seen);
    free(base);
    free(over_names);
}

void np_conf_read_dir(const char *dir, const char *shown_dir, np_conf_kind kind,
                      const np_conf_sink_t *sink, void *ctx) {
    conf_read_both(dir, NULL, shown_dir, kind, sink, ctx);
}

void np_conf_read_dirs(const char *dir, const char *over, np_conf_kind kind,
                       const np_conf_sink_t *sink, void *ctx) {
    conf_read_both(dir, over, NULL, kind, sink, ctx);
}

// A language of 2 or 3 letters, then subtags of up to 8 letters and digits: pt-br, zh-hant-tw.
static int conf_tag_ok(const char *tag) {
    size_t n = 0;
    int first = 1;
    for (const char *p = tag;; p++) {
        if (*p == '-' || !*p) {
            if (first ? n < 2 || n > 3 : n < 1 || n > 8) return 0;
            if (!*p) return 1;
            first = 0;
            n = 0;
        } else if ((*p >= 'a' && *p <= 'z') || (!first && *p >= '0' && *p <= '9')) {
            n++;
        } else {
            return 0;
        }
    }
}

int np_conf_lang_of(const char *path, char *lang, size_t size) {
    // zh regions map to a script. Plain zh is Simplified.
    static const char *const kChinese[][2] = {
        { "zh-cn", "zh-hans" }, { "zh-sg", "zh-hans" },
        { "zh-tw", "zh-hant" }, { "zh-hk", "zh-hant" }, { "zh-mo", "zh-hant" },
    };
    const char *name = strrchr(path, '/') ? strrchr(path, '/') + 1 : path;
    size_t len = strlen(name);
    char tag[NP_CONF_LANG_MAX];

    if (!conf_has_suffix(name, ".lang") || len == 5 || len - 5 >= sizeof(tag)) return 0;
    len -= 5;
    for (size_t i = 0; i < len; i++) {
        char c = name[i];
        tag[i] = c == '_' ? '-' : (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
    }
    tag[len] = 0;
    if (!conf_tag_ok(tag)) return 0;
    if (!lang) return 1;

    const char *script = strcmp(tag, "zh") == 0 ? "zh-hans" : NULL, *rest = "";
    for (size_t i = 0; !script && i < sizeof(kChinese) / sizeof(kChinese[0]); i++) {
        size_t n = strlen(kChinese[i][0]);
        if (strncmp(tag, kChinese[i][0], n) == 0 && (tag[n] == 0 || tag[n] == '-')) {
            script = kChinese[i][1];
            rest = tag + n;
        }
    }
    return snprintf(lang, size, "%s%s", script ? script : tag, rest) < (int)size;
}

static int conf_is_dir(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

void np_conf_read_langs(const char *root, const char *shown_root, const char *plugins,
                        const char *replaced, const np_conf_sink_t *sink, void *ctx) {
    int count;
    char **names = conf_list(root, "", &count);

    for (int i = 0; i < count; i++) {
        char path[2048], shown[2048], conf[2048], own[512];
        snprintf(path, sizeof(path), "%s/%s", root, names[i]);
        snprintf(shown, sizeof(shown), "%s%s%s", shown_root ? shown_root : "",
                 shown_root && *shown_root ? "/" : "", names[i]);
        if (plugins) snprintf(conf, sizeof(conf), "%s/%s.conf", plugins, names[i]);
        snprintf(own, sizeof(own), "%s.conf", names[i]);
        if (conf_is_dir(path) && (!plugins || access(conf, R_OK) == 0)
            && !(replaced && conf_is_file(replaced, own)))
            np_conf_read_dir(path, shown, NP_CONF_LANG, sink, ctx);
        free(names[i]);
    }
    free(names);
}

typedef struct {
    char id[NP_CONF_ID_MAX];
    int  file;
} conf_owner_t;

typedef struct {
    conf_owner_t *list;
    int           count, size;
    char        **files;
    int           nfiles, oom;
} conf_owners_t;

static int conf_owner_cmp(const void *a, const void *b) {
    return strcmp(((const conf_owner_t *)a)->id, ((const conf_owner_t *)b)->id);
}

static void conf_owner_file(const char *path, void *ctx) {
    conf_owners_t *o = ctx;
    char **grown = realloc(o->files, (size_t)(o->nfiles + 1) * sizeof(*grown));
    if (!grown) {
        o->oom = 1;
        return;
    }
    o->files = grown;
    o->files[o->nfiles++] = strdup(path);
}

static const char *conf_owner_take(const np_conf_rec_t *rec, void *ctx, const char **detail) {
    conf_owners_t *o = ctx;
    (void)detail;
    if (o->oom || !o->nfiles) return NULL;
    if (o->count == o->size) {
        int size = o->size ? o->size * 2 : 64;
        conf_owner_t *grown = realloc(o->list, (size_t)size * sizeof(*grown));
        if (!grown) return NP_CONF_NO_MEMORY;
        o->list = grown;
        o->size = size;
    }
    memcpy(o->list[o->count].id, rec->id, sizeof(rec->id));
    o->list[o->count++].file = o->nfiles - 1;
    return NULL;
}

typedef struct {
    np_conf_tr_t      *list;
    int                count, size;
    char               lang[NP_CONF_LANG_MAX];
    char               plugin[256];
    char               langs[CONF_LANG_FILES_MAX][NP_CONF_LANG_MAX];
    int                nlangs;
    conf_owners_t      owners;
    np_conf_refused_fn refused;
    void              *ctx;
} conf_tr_ctx_t;

static void conf_tr_file(const char *path, void *ctx) {
    conf_tr_ctx_t *c = ctx;
    const char *slash = strchr(path, '/');
    size_t n = slash ? (size_t)(slash - path) : 0;
    if (n >= sizeof(c->plugin) || strncmp(c->plugin, path, n) != 0 || c->plugin[n]) {
        snprintf(c->plugin, sizeof(c->plugin), "%.*s", (int)n, path);
        c->nlangs = 0;
    }
    if (!np_conf_lang_of(path, c->lang, sizeof(c->lang))) c->lang[0] = 0;
    // First file per language wins, as in the app.
    for (int i = 0; c->lang[0] && i < c->nlangs; i++)
        if (strcmp(c->langs[i], c->lang) == 0) c->lang[0] = 0;
    if (c->lang[0] && c->nlangs < CONF_LANG_FILES_MAX) memcpy(c->langs[c->nlangs++], c->lang, sizeof(c->lang));
}

// Otherwise one plugin could relabel another's rows.
static int conf_tr_owned(const conf_tr_ctx_t *c, const char *id) {
    conf_owner_t key;
    const conf_owner_t *hit;
    const char *file;
    size_t n = strlen(c->plugin);
    snprintf(key.id, sizeof(key.id), "%s", id);
    hit = bsearch(&key, c->owners.list, (size_t)c->owners.count, sizeof(key), conf_owner_cmp);
    if (!hit) return 0;
    file = c->owners.files[hit->file];
    return file && strncmp(file, c->plugin, n) == 0 && strcmp(file + n, ".conf") == 0;
}

static const char *conf_tr_take(const np_conf_rec_t *rec, void *ctx, const char **detail) {
    conf_tr_ctx_t *c = ctx;
    (void)detail;
    if (!c->lang[0]) return NULL;
    if (!conf_tr_owned(c, rec->id)) return NP_CONF_NOT_OWN;
    if (c->count == c->size) {
        int size = c->size ? c->size * 2 : 64;
        np_conf_tr_t *grown = realloc(c->list, (size_t)size * sizeof(*grown));
        if (!grown) return NP_CONF_NO_MEMORY;
        c->list = grown;
        c->size = size;
    }
    if (!np_conf_rec_copy(&c->list[c->count].rec, rec)) return NP_CONF_NO_MEMORY;
    memcpy(c->list[c->count++].lang, c->lang, sizeof(c->lang));
    return NULL;
}

static void conf_tr_refused(const char *scope, const char *code, const char *detail, void *ctx) {
    conf_tr_ctx_t *c = ctx;
    if (c->refused) c->refused(scope, code, detail, c->ctx);
}

np_conf_tr_t *np_conf_read_tr(const char *dir, const char *over, int *count, np_conf_refused_fn refused, void *ctx) {
    const np_conf_sink_t sink = { conf_tr_take, conf_tr_refused, conf_tr_file };
    const np_conf_sink_t owners = { conf_owner_take, NULL, conf_owner_file };
    conf_tr_ctx_t c = { .refused = refused, .ctx = ctx };
    char root[2048], over_root[2048];
    int has_root, has_over;

    *count = 0;
    if (over && (!*over || conf_same_dir(dir, over))) over = NULL;
    has_root = snprintf(root, sizeof(root), "%s/" NP_CONF_TR_DIR, dir) < (int)sizeof(root) && conf_is_dir(root);
    has_over = over && snprintf(over_root, sizeof(over_root), "%s/" NP_CONF_TR_DIR, over) < (int)sizeof(over_root)
               && conf_is_dir(over_root);
    if (!has_root && !has_over) return NULL;
    np_conf_read_dirs(dir, over, NP_CONF_PLUGIN, &owners, &c.owners);
    if (c.owners.list)
        qsort(c.owners.list, (size_t)c.owners.count, sizeof(*c.owners.list), conf_owner_cmp);
    if (has_over) np_conf_read_langs(over_root, NULL, over, NULL, &sink, &c);
    if (has_root) np_conf_read_langs(root, NULL, dir, over, &sink, &c);
    for (int i = 0; i < c.owners.nfiles; i++) free(c.owners.files[i]);
    free(c.owners.files);
    free(c.owners.list);
    *count = c.count;
    return c.list;
}

void np_conf_trs_free(np_conf_tr_t *list, int count) {
    if (!list) return;
    for (int i = 0; i < count; i++) free(list[i].rec.kv);
    free(list);
}
