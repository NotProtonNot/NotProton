#ifndef NP_CONF_H
#define NP_CONF_H

#include <stddef.h>

#define NP_FEAT_DIR      "Library/Application Support/notproton/plugins"
#define NP_CONF_LINE     2048
#define NP_CONF_ID_MAX    192
#define NP_CONF_ROW_MAX  65536  // a record's fields, names and values together
#define NP_CONF_RECORDS_MAX 512  // per directory, counted across its files

// translations/<plugin>/<lang>.lang translates <plugin>.conf. Older versions ignore it.
typedef enum { NP_CONF_PLUGIN, NP_CONF_VARIANT, NP_CONF_LANG } np_conf_kind;

#define NP_CONF_LANG_MAX   36
#define NP_CONF_TR_DIR     "translations"

// One record's fields in the order they were read, as "name\0value\0" pairs.
typedef struct {
    char  id[NP_CONF_ID_MAX];
    char *kv;
    int   nkv;
    int   kvlen;
    int   kvcap;
} np_conf_rec_t;

// Returns 0 when out of memory, leaving dst empty.
int np_conf_rec_copy(np_conf_rec_t *dst, const np_conf_rec_t *src);
void np_conf_recs_free(np_conf_rec_t *list, int count);

// Walks a record's fields. *iter starts at 0. Returns 0 when there are no more.
int np_conf_next(const np_conf_rec_t *rec, int *iter, const char **name, const char **value);
// The first value of a field, or NULL. Fields that may repeat have more than one.
const char *np_conf_get(const np_conf_rec_t *rec, const char *name);
int np_conf_count(const np_conf_rec_t *rec, const char *name);
// Whether a value is a number in the grammar's sense, which is finite as well.
int np_conf_num(const char *v);
// The length of a choice's value, and its label, or NULL when it names none.
size_t np_conf_choice(const char *v, const char **label);

// zh-Hans.lang gives zh-hans. Returns 0 for a name that isn't a language.
int np_conf_lang_of(const char *path, char *lang, size_t size);

typedef struct {
    char          lang[NP_CONF_LANG_MAX];
    np_conf_rec_t rec;
} np_conf_tr_t;
typedef void (*np_conf_refused_fn)(const char *scope, const char *code, const char *detail, void *ctx);
// refused can be NULL.
np_conf_tr_t *np_conf_read_tr(const char *dir, const char *over, int *count, np_conf_refused_fn refused, void *ctx);
void np_conf_trs_free(np_conf_tr_t *list, int count);

// Keep in sync with np_home_path in compat_run.sh.
int np_conf_home_path(char *out, size_t size, const char *home, const char *rel);

typedef struct {
    size_t      label_len;
    const char *file;
    size_t      file_len;
    const char *args;  // "" when it has none
} np_conf_launch_t;
// Returns 0 unless it has a label and a file below the shortcut's folder.
int np_conf_launch(const char *v, np_conf_launch_t *out);

// A file under dir matches at least one present pattern, or the row has no patterns.
int np_conf_present(const np_conf_rec_t *rec, const char *dir);

// Keep in sync with np_feat_for_tool in compat_run.sh.
int np_conf_for_tool(const np_conf_rec_t *list, int count, int r, const char *tool, const char *flavor);

typedef struct {
    // A record that passed the grammar, its own schema, and the directory's rules (a
    // repeated id, the record limit). Returning a code refuses it all the same.
    const char *(*record)(const np_conf_rec_t *rec, void *ctx, const char **detail);
    // A file, record or .lang field that was refused. scope is a path or an id.
    np_conf_refused_fn refused;
    // Called as each file is opened, for checks that report per file.
    void (*file)(const char *path, void *ctx);
} np_conf_sink_t;

// Every *.conf in dir, in LC_ALL=C name order. shown_dir prefixes the path a refusal
// names, so a check can report where EXPECTED says rather than an absolute path.
// NP_CONF_LANG reads *.lang instead.
void np_conf_read_dir(const char *dir, const char *shown_dir, np_conf_kind kind,
                      const np_conf_sink_t *sink, void *ctx);
void np_conf_read_dirs(const char *dir, const char *over, np_conf_kind kind,
                       const np_conf_sink_t *sink, void *ctx);
// Each plugin's .lang folder under root. With plugins set, only for plugins that exist.
void np_conf_read_langs(const char *root, const char *shown_root, const char *plugins,
                        const char *replaced, const np_conf_sink_t *sink, void *ctx);

#define NP_CONF_UNREADABLE    "unreadable"
#define NP_CONF_LINE_LONG     "line-too-long"
#define NP_CONF_NO_HEADER     "no-header"
#define NP_CONF_BAD_ID        "bad-id"
#define NP_CONF_DUP_ID        "duplicate-id"
#define NP_CONF_UNKNOWN       "unknown-field"
#define NP_CONF_DUP_FIELD     "duplicate-field"
#define NP_CONF_EMPTY         "empty-value"
#define NP_CONF_TAB           "tab-in-value"
#define NP_CONF_REQUIRED      "missing-required"
#define NP_CONF_BAD_VALUE     "bad-value"
#define NP_CONF_LIMIT         "limit"
#define NP_CONF_ROW_LONG      "row-too-long"
#define NP_CONF_BAD_TYPE      "bad-type"
#define NP_CONF_SLIDER_SHAPE  "slider-shape"
#define NP_CONF_BAD_DEFAULT   "bad-default"
#define NP_CONF_NO_MEMORY     "out-of-memory"
#define NP_CONF_BAD_NAME      "bad-name"
#define NP_CONF_NOT_OWN       "not-in-plugin"

#endif
