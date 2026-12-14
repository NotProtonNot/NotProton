#include "../feats/conf.h"
#include "../util/file.h"

#include <stdio.h>
#include <string.h>

static void print_tsv(const char *a, const char *b, const char *c, const char *detail) {
    printf("%s\t%s\t%s%s%s\n", a, b, c, detail ? ":" : "", detail ? detail : "");
}

static const char *on_record(const np_conf_rec_t *rec, void *ctx, const char **detail) {
    const char *n, *v;
    int it = 0;
    (void)ctx;
    (void)detail;
    while (np_conf_next(rec, &it, &n, &v))
        print_tsv(rec->id, n, v, NULL);
    return NULL;
}

static void on_refused(const char *scope, const char *code, const char *detail, void *ctx) {
    (void)ctx;
    print_tsv("!", scope, code, detail);
}

static void on_file(const char *path, void *ctx) {
    (void)ctx;
    printf("== %s\n", path);
}

static void on_lang_file(const char *path, void *ctx) {
    char lang[NP_CONF_LANG_MAX];
    (void)ctx;
    printf("== %s %s\n", path, np_conf_lang_of(path, lang, sizeof(lang)) ? lang : "?");
}

int main(int argc, char **argv) {
    const np_conf_sink_t sink = { on_record, on_refused, on_file };
    char dir[2048];
    if (argc == 3 && strcmp(argv[1], "--lang") == 0) {
        const np_conf_sink_t lang = { on_record, on_refused, on_lang_file };
        snprintf(dir, sizeof(dir), "%s/" NP_CONF_TR_DIR, argv[2]);
        np_conf_read_langs(dir, "", argv[2], NULL, &lang, NULL);
        return 0;
    }
    if (argc == 3 && strcmp(argv[1], "--config") == 0) {
        np_config_path(dir, sizeof(dir), argv[2], NULL);
        printf("%s\n", dir);
        return 0;
    }
    if (argc == 4 && strcmp(argv[1], "--dirs") == 0) {
        char over[2048];
        for (int i = 0; i < 2; i++) {
            const char *name = i ? "variants" : "plugins";
            snprintf(dir, sizeof(dir), "%s/%s", argv[2], name);
            snprintf(over, sizeof(over), "%s/%s", argv[3], name);
            np_conf_read_dirs(dir, over, i ? NP_CONF_VARIANT : NP_CONF_PLUGIN, &sink, NULL);
        }
        return 0;
    }
    if (argc == 4 && strcmp(argv[1], "--tr") == 0) {
        int count;
        np_conf_tr_t *tr = np_conf_read_tr(argv[2], argv[3], &count, on_refused, NULL);
        for (int i = 0; i < count; i++) {
            const char *n, *v;
            int it = 0;
            while (np_conf_next(&tr[i].rec, &it, &n, &v))
                printf("%s\t%s\t%s\t%s\n", tr[i].lang, tr[i].rec.id, n, v);
        }
        np_conf_trs_free(tr, count);
        return 0;
    }
    if (argc != 2) {
        fprintf(stderr, "usage: confdump <fixture-root> | --lang <plugins dir> | --dirs <root> <over-root>"
                        " | --tr <plugins dir> <over plugins dir> | --config <home>\n");
        return 2;
    }
    for (int i = 0; i < 2; i++) {
        const char *name = i ? "variants" : "plugins";
        snprintf(dir, sizeof(dir), "%s/%s", argv[1], name);
        np_conf_read_dir(dir, name, i ? NP_CONF_VARIANT : NP_CONF_PLUGIN, &sink, NULL);
    }
    return 0;
}
