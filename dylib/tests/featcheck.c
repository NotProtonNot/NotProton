#include "../feats/webpatch.c"

#include <stdarg.h>
#include <stdio.h>
#include <unistd.h>

int   np_log_level = NP_LVL_WARN;
FILE *np_log_file;

char *np_nativeplatform_javascript(void) {
    return NULL;
}

static int g_failed;
static char g_home[1024];
static char g_featdir[1200];
static char g_vardir[1200];

static void ok(int cond, const char *what) {
    printf("  %s  %s\n", cond ? "ok  " : "FAIL", what);
    if (!cond) g_failed++;
}

static void shout(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    putchar('\n');
}

static void write_desc(const char *name, const char *body) {
    char path[2048];
    FILE *f;
    snprintf(path, sizeof(path), "%s/%s", g_featdir, name);
    if (!(f = fopen(path, "w"))) { shout("cannot write %s", path); g_failed++; return; }
    fputs(body, f);
    fclose(f);
}

static void write_var(const char *name, const char *body) {
    char path[2048];
    FILE *f;
    snprintf(path, sizeof(path), "%s/%s", g_vardir, name);
    if (!(f = fopen(path, "w"))) { shout("cannot write %s", path); g_failed++; return; }
    fputs(body, f);
    fclose(f);
}

// Variants are offered per compat tool, and a tool is only a build whose runner is on
// disk, so a check has to build both sides of that.
static void make_dir(const char *fmt, const char *a, const char *b) {
    char cmd[4096];
    snprintf(cmd, sizeof(cmd), fmt, a, b);
    if (system(cmd) != 0) { shout("cannot run %s", cmd); g_failed++; }
}

static char *live_json(void) {
    const char *tools[]  = { "notproton", "notproton-26.3", "notproton-fex-rosetta" };
    const char *builds[] = { "27.0-fex", "26.3.0", "27.0-fex" };
    const char *archs[]  = { "aarch64", "x86_64", "x86_64" };
    const char *mac[] = { "fexmac", "odd\"name" };
    return np_webpatch_live_json(tools, builds, archs, 3, mac, 2);
}

static const char *vars_json(void) {
    g_var_done = 0;
    var_build();
    return input_text(IN_VARS);
}

static void clear_vars(void) {
    char cmd[2600];
    snprintf(cmd, sizeof(cmd), "rm -f '%s'/*.conf", g_vardir);
    if (system(cmd) != 0) { shout("cannot clear %s", g_vardir); g_failed++; }
}

static void clear_descs(void) {
    char cmd[2600];
    snprintf(cmd, sizeof(cmd), "rm -f '%s'/*.conf", g_featdir);
    if (system(cmd) != 0) { shout("cannot clear %s", g_featdir); g_failed++; }
}

static void make_asset(const char *rel) {
    char path[2048], cmd[2200];
    FILE *f;
    snprintf(path, sizeof(path), "%s/%s", g_home, rel);
    snprintf(cmd, sizeof(cmd), "mkdir -p \"$(dirname '%s')\"", path);
    if (system(cmd) != 0) { shout("cannot make dirs for %s", path); g_failed++; return; }
    if (!(f = fopen(path, "w"))) { shout("cannot write %s", path); g_failed++; return; }
    fclose(f);
}

static void make_bytes(const char *rel, const unsigned char *b, size_t n) {
    char path[2048];
    FILE *f;
    make_asset(rel);
    snprintf(path, sizeof(path), "%s/%s", g_home, rel);
    if (!(f = fopen(path, "w")) || fwrite(b, 1, n, f) != n) { shout("cannot write %s", path); g_failed++; }
    if (f) fclose(f);
}

static void rebuild(void) {
    g_feat_ready_done = 0;
    feat_build();
}

static const char *ready_json(void) { rebuild(); return input_text(IN_READY); }
static const char *feats_json(void) { rebuild(); return input_text(IN_FEATS); }

static const char *arch_of(const unsigned char *b, size_t n) {
    static char row[256];
    clear_descs();
    make_bytes("assets/arch.dylib", b, n);
    write_desc("10-arch.conf", "[NOTPROTON_ARCH]\nlabel = Arch\ninject = 1\nrequires = assets/arch.dylib\n");
    const char *j = feats_json(), *at = strstr(j, ",ar:");
    snprintf(row, sizeof row, "%.5s", at ? at + 4 : "none");
    row[strcspn(row, ",}")] = 0;
    return row;
}

int main(void) {
    char tmpl[] = "/tmp/np-featcheck.XXXXXX";
    char cmd[2600];
    char *dir = mkdtemp(tmpl);

    if (!dir) { fputs("cannot make a temp directory\n", stderr); return 2; }
    snprintf(g_home, sizeof(g_home), "%s", dir);
    snprintf(g_featdir, sizeof(g_featdir),
             "%s/" NP_FEAT_DIR, g_home);
    np_support_path(g_vardir, sizeof(g_vardir), g_home, "variants");
    snprintf(cmd, sizeof(cmd), "mkdir -p '%s' '%s'", g_featdir, g_vardir);
    if (system(cmd) != 0) {
        fputs("cannot make the plugins and variants folders\n", stderr);
        return 2;
    }
    setenv("HOME", g_home, 1);

    puts("== an empty plugins folder");
    ok(strcmp(feats_json(), "[]") == 0, "renders no rows");
    ok(strcmp(ready_json(), "{}") == 0, "reports no readiness");

    puts("== a plugin with an unmet requires");
    write_desc("10-a.conf",
               "[NOTPROTON_A]\nlabel = Feature A\nsection = dev\n"
               "on = 1\noff = 0\nrequires = assets/a.dylib\n");
    ok(strstr(feats_json(),
              "{k:\"NOTPROTON_A\",l:\"Feature A\",on:\"1\",off:\"0\",dep:\"\",d:\"\",de:1}") != NULL,
       "renders with its label and values");
    ok(strcmp(ready_json(), "{\"NOTPROTON_A\":0}") == 0, "is not ready");

    puts("== once the asset exists");
    make_asset("assets/a.dylib");
    ok(strcmp(ready_json(), "{\"NOTPROTON_A\":1}") == 0, "is ready");

    puts("== repeated requires are any-of");
    clear_descs();
    write_desc("10-b.conf",
               "[NOTPROTON_B]\nlabel = Feature B\nsection = dev\n"
               "requires = assets/missing-one.dylib\nrequires = assets/a.dylib\n");
    ok(strcmp(ready_json(), "{\"NOTPROTON_B\":1}") == 0, "the second entry can satisfy it");

    puts("== a row that requires nothing");
    clear_descs();
    write_desc("10-c.conf", "[NOTPROTON_C]\nlabel = Feature C\nsection = dev\n");
    ok(strcmp(ready_json(), "{\"NOTPROTON_C\":1}") == 0,
       "is always offerable, having nothing that can be missing");
    ok(strstr(feats_json(), "on:\"1\"") != NULL, "defaults its on value to 1");

    puts("== an injected dylib carries the architectures it has");
    {
        static const unsigned char x86[] = { 0xcf, 0xfa, 0xed, 0xfe, 0x07, 0, 0, 0x01 };
        static const unsigned char arm[] = { 0xcf, 0xfa, 0xed, 0xfe, 0x0c, 0, 0, 0x01 };
        static const unsigned char fat[] = { 0xca, 0xfe, 0xba, 0xbe, 0, 0, 0, 2,
            0x01, 0, 0, 0x07, 0, 0, 0, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
            0x01, 0, 0, 0x0c, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
        static const unsigned char txt[] = "dylib\n";
        ok(strcmp(arch_of(x86, sizeof x86), "1") == 0, "x86_64");
        ok(strcmp(arch_of(arm, sizeof arm), "2") == 0, "arm64");
        ok(strcmp(arch_of(fat, sizeof fat), "3") == 0, "both, from a universal header");
        ok(strcmp(arch_of(txt, sizeof txt - 1), "0") == 0, "none from a file that is no Mach-O");

        unsigned char dll[0x60] = { 'M', 'Z' };
        dll[0x3c] = 0x40;
        memcpy(dll + 0x40, "PE\0\0\x64\x86", 6);
        dll[0x58] = 0x0b, dll[0x59] = 0x02;
        ok(strcmp(arch_of(dll, sizeof dll), "3") == 0, "a Windows DLL loads on Rosetta and FEX tools alike");
        const char *j = feats_json();
        ok(strstr(j, "rn:1") != NULL && strstr(j, "rq:") == NULL,
           "and only our runner delivers it, so it never goes into the shared dylib list");
        dll[0x44] = 0x4c, dll[0x45] = 0x01, dll[0x59] = 0x01;
        ok(strcmp(arch_of(dll, sizeof dll), "3") == 0, "so does a 32-bit one");
        dll[0x44] = 0x64, dll[0x45] = 0xaa, dll[0x59] = 0x02;
        ok(strcmp(arch_of(dll, sizeof dll), "0") == 0, "an arm64 one shows as not installed, as the run script skips it");
        ok(strstr(feats_json(), "rn:1") != NULL, "and is still kept off the shared dylib list");
        static const unsigned char bare[] = { 'M', 'Z', 0x90, 0 };
        ok(strcmp(arch_of(bare, sizeof bare), "0") == 0, "as is a file that only starts like one");
    }

    puts("== env paths are filled in as the run script fills them");
    clear_descs();
    write_desc("10-e.conf", "[NOTPROTON_E]\nlabel = E\nsection = dev\n"
               "env = HUD_CONFIG=~/hud.conf\nenv = HUD_DIR=$HOME/hud:$HOME/x\nenv = PLAIN=1\n");
    {
        char want[1024];
        snprintf(want, sizeof(want), "ev:[\"HUD_CONFIG=%s/hud.conf\",\"HUD_DIR=%s/hud:%s/x\",\"PLAIN=1\"]",
                 g_home, g_home, g_home);
        ok(strstr(feats_json(), want) != NULL, "~/ and $HOME expand");
    }

    puts("== file order decides row order");
    clear_descs();
    write_desc("30-z.conf", "[NOTPROTON_Z]\nlabel = Zed\nsection = dev\n");
    write_desc("10-a.conf", "[NOTPROTON_A]\nlabel = Ay\nsection = dev\n");
    write_desc("20-m.conf", "[NOTPROTON_M]\nlabel = Em\nsection = dev\n");
    {
        const char *j = feats_json();
        const char *a = strstr(j, "NOTPROTON_A");
        const char *m = strstr(j, "NOTPROTON_M");
        const char *z = strstr(j, "NOTPROTON_Z");
        ok(a && m && z && a < m && m < z, "rows follow the sorted file names");
    }

    puts("== rejections");
    clear_descs();
    write_desc("10-ok.conf", "[NOTPROTON_OK]\nlabel = Fine\nsection = dev\n");
    write_desc("20-badsection.conf", "[NOTPROTON_BAD]\nlabel = Bad\nsection = graphics\n");
    write_desc("30-nokey.conf", "label = No key\nsection = dev\n");
    write_desc("40-dup.conf", "[NOTPROTON_OK]\nlabel = Again\nsection = dev\n");
    {
        const char *j = feats_json();
        ok(strstr(j, "NOTPROTON_OK") != NULL, "a good plugin still loads");
        ok(strstr(j, "NOTPROTON_BAD") == NULL, "an unknown section is refused");
        ok(strstr(j, "No key") == NULL, "a plugin with no key is refused");
        ok(strstr(j, "Again") == NULL, "a repeated key is refused");
    }
    clear_descs();
    write_desc("10-evil.conf", "[NOTPROTON_A:-}$(touch x)${X]\nlabel = Evil\n");
    write_desc("20-lower.conf", "[NOTPROTON_low]\nlabel = Lower\n");
    write_desc("30-bare.conf", "[NOTPROTON_]\nlabel = Bare\n");
    write_desc("40-nolabel.conf", "[NOTPROTON_NOLABEL]\n");
    ok(strcmp(feats_json(), "[]") == 0, "an id that is not a NOTPROTON_ name is refused");
    ok(strcmp(ready_json(), "{}") == 0, "and so is a plugin with no label");

    puts("== a repeated field");
    clear_descs();
    write_desc("10-f.conf",
               "[NOTPROTON_F]\nlabel = First\nlabel = Second\n"
               "[NOTPROTON_G]\nlabel = Good\n");
    {
        const char *j = feats_json();
        ok(strstr(j, "NOTPROTON_F") == NULL, "loses its record");
        ok(strstr(j, "NOTPROTON_G") != NULL, "and the rest of the file is kept");
    }

    puts("== a field that is not in the schema");
    clear_descs();
    write_desc("10-k.conf", "[NOTPROTON_K]\nkey = NOTPROTON_K\nlabel = Key\n");
    ok(strcmp(feats_json(), "[]") == 0,
       "key is one of them now the header carries the id, so it is refused");

    puts("== limits shared with compat_run.sh");
    clear_descs();
    {
        char body[4096];
        memset(body, 'x', sizeof(body));
        memcpy(body, "[NOTPROTON_LONG]\nlabel = L\n# ", 29);
        memcpy(body + 2100, "\n", 2);
        write_desc("10-line.conf", body);
    }
    ok(strcmp(feats_json(), "[]") == 0, "a line too long loses the file");
    clear_descs();
    make_asset("assets/fifth.dylib");
    write_desc("10-five.conf",
               "[NOTPROTON_FIVE]\nlabel = Five\nrequires = m1\nrequires = m2\n"
               "requires = m3\nrequires = m4\nrequires = assets/fifth.dylib\n");
    ok(strcmp(ready_json(), "{}") == 0, "a fifth requires is past the cap, so the record goes");
    clear_descs();
    write_desc("10-vt.conf", "[NOTPROTON_VT]\nlabel\v=\fVt\n");
    ok(strstr(feats_json(), "k:\"NOTPROTON_VT\"") != NULL, "any blank counts as space");
    clear_descs();
    for (int i = 0; i < NP_CONF_RECORDS_MAX; i++) {
        char name[32], body[2048], fill[600];
        memset(fill, '"', sizeof(fill));
        snprintf(name, sizeof(name), "%03d.conf", i);
        snprintf(body, sizeof(body),
                 "[NOTPROTON_%0180d]\nlabel = %.190s\ndescription = %.510s\n"
                 "on = %.31s\noff = %.31s\ndepends = NOTPROTON_%0180d\n",
                 i, fill, fill, fill, fill, (i + 1) % NP_CONF_RECORDS_MAX);
        write_desc(name, body);
    }
    {
        const char *j = feats_json();
        int rows = 0;
        for (const char *p = j; (p = strstr(p, "{k:")); p++) rows++;
        ok(rows == NP_CONF_RECORDS_MAX, "the most plugins at their longest all render");
    }

    puts("== a transform");
    rebuild();
    vars_json();
    {
        size_t len = 0;
        free(np_webpatch_transform((const uint8_t *)"x", 1, &len, NULL));
    }
    ok(!g_feat_ready_done, "reads the plugins again");
    ok(!g_var_done, "and reads the variants again");

    puts("== an optional description");
    clear_descs();
    write_desc("10-d.conf",
               "[NOTPROTON_D]\nlabel = Dee\nsection = dev\n"
               "description = What this does, in a sentence.\n");
    ok(strstr(feats_json(), "d:\"What this does, in a sentence.\"") != NULL,
       "is carried through to the row");
    clear_descs();
    write_desc("10-e.conf", "[NOTPROTON_E]\nlabel = Ee\nsection = dev\n");
    ok(strstr(feats_json(), "d:\"\"") != NULL,
       "is empty when the plugin omits it");
    clear_descs();
    write_desc("10-longon.conf",
               "[NOTPROTON_LONGON]\nlabel = Long on\n"
               "on = 0123456789012345678901234567890123\n");
    ok(strstr(feats_json(), "on:\"0123456789012345678901234567890123\"") != NULL,
       "keeps a long on value intact");

    puts("== a choice row");
    clear_descs();
    write_desc("10-ch.conf",
               "[NOTPROTON_ENV_HUD_POS]\nlabel = HUD position\nsection = dev\n"
               "type = choice\n"
               "choice = tl = Top left\nchoice = tr = Top right\nchoice = br\n");
    write_desc("20-empty-ch.conf",
               "[NOTPROTON_ENV_EMPTY_CH]\nlabel = Empty\n"
               "type = choice\nchoice = = Missing value\n");
    {
        const char *j = feats_json();
        // The whole tail, so a mis-counted literal cannot drop a bracket and still pass.
        ok(strstr(j, ",ty:\"choice\",ch:[{v:\"tl\",l:\"Top left\"},"
                     "{v:\"tr\",l:\"Top right\"},{v:\"br\",l:\"br\"}]}") != NULL,
           "is marked as a choice, splits value from label, and defaults a missing label");
        ok(strstr(j, "NOTPROTON_ENV_EMPTY_CH") == NULL,
           "and refuses a choice with an empty value before '='");
    }

    puts("== a slider snapped to declared values");
    clear_descs();
    write_desc("10-ld.conf",
               "[NOTPROTON_ENV_HZ]\nlabel = Target\nsection = dev\n"
               "type = slider\ndefault = off\n"
               "choice = off = Off\nchoice = 60 = 60 Hz\n");
    ok(strstr(feats_json(),
              ",ty:\"slider\",ch:[{v:\"off\",l:\"Off\"},{v:\"60\",l:\"60 Hz\"}],"
              "df:\"off\"") != NULL,
       "carries its values and a default that stays one of them");
    clear_descs();
    write_desc("10-e1.conf", "[NOTPROTON_E1]\nlabel = Ee\nsection = dev\n"
                             "type = slider\nchoice = 30\n");
    write_desc("10-e2.conf", "[NOTPROTON_E2]\nlabel = Ee\nsection = dev\n"
                             "type = slider\nmin = 0\nmax = 1\nchoice = 30\n"
                             "choice = 60\n");
    write_desc("10-e3.conf", "[NOTPROTON_E3]\nlabel = Ee\nsection = dev\n"
                             "type = slider\ndefault = 45\nchoice = 30\nchoice = 60\n");
    {
        const char *j = feats_json();
        ok(strstr(j, "NOTPROTON_E1") == NULL, "one value cannot be moved, so it is refused");
        ok(strstr(j, "NOTPROTON_E2") == NULL, "values and a range together are refused");
        ok(strstr(j, "NOTPROTON_E3") == NULL,
           "and a default that is not one of the values is refused");
    }

    puts("== a slider that could not be drawn");
    clear_descs();
    write_desc("10-a.conf", "[NOTPROTON_A]\nlabel = Ay\nsection = dev\n"
                            "type = slider\nmax = 1\n");
    write_desc("10-b.conf", "[NOTPROTON_B]\nlabel = Bee\nsection = dev\n"
                            "type = slider\nmin = 1\nmax = 1\n");
    write_desc("10-c.conf", "[NOTPROTON_C]\nlabel = Cee\nsection = dev\n"
                            "type = slider\nmin = 0\nmax = 1\nstep = fast\n");
    write_desc("10-c2.conf", "[NOTPROTON_C2]\nlabel = Cee2\nsection = dev\n"
                             "type = slider\nmin = 0\nmax = 1\nstep = 0\n");
    write_desc("10-d2.conf", "[NOTPROTON_D2]\nlabel = Dee\nsection = dev\n"
                             "type = slider\nmin = 0\nmax = 1px\n");
    write_desc("10-d3.conf", "[NOTPROTON_D3]\nlabel = Dee3\nsection = dev\n"
                             "type = slider\nmin = 0\nmax = 1\ndefault = 2\n");
    {
        const char *j = feats_json();
        ok(strstr(j, "NOTPROTON_A") == NULL, "no min is refused");
        ok(strstr(j, "NOTPROTON_B") == NULL, "an empty range is refused");
        ok(strstr(j, "NOTPROTON_C") == NULL, "a step that is not a number is refused");
        ok(strstr(j, "NOTPROTON_C2") == NULL, "a non-positive step is refused");
        ok(strstr(j, "NOTPROTON_D2") == NULL, "a bound with trailing text is refused");
        ok(strstr(j, "NOTPROTON_D3") == NULL, "and a default outside the range is refused");
    }

    puts("== a slider row");
    clear_descs();
    write_desc("10-sl.conf",
               "[NOTPROTON_ENV_HUD_SCALE]\nlabel = HUD size\nsection = dev\n"
               "type = slider\nmin = 0.5\nmax = 2\nstep = 0.25\ndefault = 1\n"
               "suffix = x\n");
    ok(strstr(feats_json(),
              ",ty:\"slider\",mn:0.5,mx:2,st:0.25,df:1,sf:\"x\"") != NULL,
       "carries its range, step, default and suffix as numbers");
    clear_descs();
    write_desc("10-sl.conf",
               "[NOTPROTON_ENV_HUD_SCALE]\nlabel = HUD size\nsection = dev\n"
               "type = slider\nmin = 0\nmax = 1\n");
    ok(strstr(feats_json(), ",ty:\"slider\",mn:0,mx:1}") != NULL,
       "and leaves out a step, default and suffix it was not given");
    clear_descs();
    write_desc("10-sl.conf",
               "[NOTPROTON_ENV_BIG]\nlabel = Big\ntype = slider\n"
               "min = 1000000\nmax = 1000000.5\nstep = 0.1\ndefault = 100000025e-2\n");
    ok(strstr(feats_json(), ",mn:1000000,mx:1000000.5,st:0.1,df:1000000.25") != NULL,
       "keeps every digit a value has, and no more");
    clear_descs();
    write_desc("10-inf.conf",
               "[NOTPROTON_ENV_INF]\nlabel = Inf\ntype = slider\nmin = 0\nmax = 1e999\n");
    ok(strcmp(feats_json(), "[]") == 0,
       "a bound too large to be a number is refused, not written into the page as inf");
    clear_descs();
    write_desc("10-dep.conf", "[NOTPROTON_DEP]\nlabel = Dep\ndepends = == x.conf\n");
    ok(strcmp(feats_json(), "[]") == 0, "a depends that is not a plugin id is refused");

    puts("== what a plugin is compatible with");
    clear_descs();
    write_desc("10-cw.conf",
               "[NOTPROTON_PICKY]\nlabel = Picky\nsection = dev\n"
               "compatible_with = notproton-fex*\ncompatible_with = notproton-26.3\n");
    ok(strstr(feats_json(), ",cw:[\"notproton-fex*\",\"notproton-26.3\"]") != NULL,
       "each one is carried, in the order it was read");
    clear_descs();
    write_desc("10-cw.conf",
               "[NOTPROTON_FLAV]\nlabel = Flavoured\nsection = dev\n"
               "compatible_with = fex\ncompatible_with = native\n");
    ok(strstr(feats_json(), ",cw:[\"fex\",\"native\"]") != NULL,
       "a flavor is carried the same way as a tool's own name");
    clear_descs();
    write_desc("10-cw.conf", "[NOTPROTON_ANY]\nlabel = Any\nsection = dev\n"
                             "compatible_with = *\n");
    ok(strstr(feats_json(), ",cw:[\"*\"]") != NULL, "a bare star stands alone and is carried");
    clear_descs();
    write_desc("10-cw.conf", "[NOTPROTON_ALL]\nlabel = All\nsection = dev\n");
    ok(strstr(feats_json(), "cw:") == NULL, "saying nothing carries nothing");
    clear_descs();
    write_desc("10-cw.conf", "[NOTPROTON_OLD]\nlabel = Old\nsection = dev\n"
                             "tools = notproton-26.3\ncompatible_with = fex\n");
    ok(strstr(feats_json(), ",cw:[\"notproton-26.3\",\"fex\"]") != NULL,
       "tools is read as compatible_with");
    clear_descs();
    write_desc("10-star.conf", "[NOTPROTON_STAR]\nlabel = Star\nsection = dev\n"
                               "compatible_with = not*proton\n");
    ok(strcmp(feats_json(), "[]") == 0,
       "a star anywhere but the end is refused, since the two readers would disagree");

    puts("== a launcher");
    clear_descs();
    write_desc("10-l.conf", "[NOTPROTON_L]\nlabel = L\nsection = dev\nlauncher = lib/l.exe\n");
    ok(strstr(feats_json(), ",rn:1") != NULL, "is only offered where the run script starts the game");

    puts("== a row with no type, or one that does not exist");
    clear_descs();
    write_desc("10-t.conf", "[NOTPROTON_T]\nlabel = T\nsection = dev\n");
    write_desc("10-t2.conf", "[NOTPROTON_T2]\nlabel = T2\nsection = dev\n"
                             "type = dial\n");
    write_desc("10-t3.conf", "[NOTPROTON_T3]\nlabel = T3\nsection = dev\n"
                             "type = choice\n");
    {
        const char *j = feats_json();
        ok(strstr(j, "ty:") == NULL,
           "no type at all stays the toggle it has always been");
        ok(strstr(j, "NOTPROTON_T2") == NULL, "a type that does not exist is refused");
        ok(strstr(j, "NOTPROTON_T3") == NULL, "and so is a choice with no values");
    }

    puts("== lines for when a row is on");
    clear_descs();
    write_desc("10-dn.conf",
               "[NOTPROTON_DN]\nlabel = Dee\nsection = dev\n"
               "description = What it does.\n"
               "description_on = Ctrl+Opt+H hides it.\n"
               "description_on = Ctrl+Opt+G draws the graph.\n");
    ok(strstr(feats_json(),
              "d:\"What it does.\",dn:[\"Ctrl+Opt+H hides it.\","
              "\"Ctrl+Opt+G draws the graph.\"]") != NULL,
       "each line is carried separately, in the order it was read");
    clear_descs();
    write_desc("10-dn.conf", "[NOTPROTON_DN]\nlabel = Dee\nsection = dev\n");
    ok(strstr(feats_json(), "dn:") == NULL, "a row with none carries none");

    puts("== a label cannot break the page it renders into");
    clear_descs();
    write_desc("10-q.conf",
               "[NOTPROTON_Q]\nlabel = He said \"go\" \\ onwards\nsection = dev\n");
    ok(strstr(feats_json(), "l:\"He said \\\"go\\\" \\\\ onwards\"") != NULL,
       "quotes and backslashes are escaped");

    puts("== a missing plugins folder");
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", g_featdir);
    if (system(cmd) != 0) { shout("cannot remove %s", g_featdir); g_failed++; }
    ok(strcmp(feats_json(), "[]") == 0, "renders no rows, since nothing ships by default");
    ok(strcmp(ready_json(), "{}") == 0, "reports no readiness");

    puts("== runner variants");
    {
        const char *tools[]  = { "notproton", "notproton-26.3", "notproton-fex-rosetta" };
        const char *builds[] = { "27.0-fex", "26.3.0", "27.0-fex" };
        const char *archs[]  = { "aarch64", "x86_64", "x86_64" };
        np_webpatch_set_tool_builds(tools, builds, archs, 3);
    }
    // The 26.3 runner carries one slot. The FEX runner carries both, as a real one does,
    // which is why the slot a tool actually runs has to decide and not the directory.
    make_dir("mkdir -p '%s/Library/Application Support/notproton/runners/"
             "crossover-26.3.0/CrossOver/lib/dxmt/x86_64-windows'%s", g_home, "");
    make_dir("mkdir -p '%s/Library/Application Support/notproton/runners/"
             "crossover-27.0-fex/CrossOver/lib/dxmt/'{x86_64,aarch64}'-windows'%s",
             g_home, "");
    make_dir("mkdir -p '%s/trees/one/x86_64-windows'%s", g_home, "");
    make_asset("trees/one/x86_64-windows/d3d11.dll");

    ok(strcmp(vars_json(), "[]") == 0, "an empty directory offers nothing");

    write_var("one.conf",
               "[one]\n"
               "label   = A build\nvariant = Backend\n"
              "src     = trees/one\ndst     = lib/dxmt\n");
    ok(strcmp(vars_json(),
              "[{k:\"one\",l:\"A build\",v:\"Backend\",b:\"dxmt\","
              "t:[\"notproton-26.3\",\"notproton-fex-rosetta\"]}]") == 0,
       "an x86_64 tree is offered to the tools that run x86_64, and not to the arm64 one");

    puts("== a tree for the other architecture");
    clear_vars();
    make_dir("mkdir -p '%s/trees/otherarch/aarch64-windows'%s", g_home, "");
    make_asset("trees/otherarch/aarch64-windows/d3d11.dll");
    write_var("otherarch.conf",
               "[otherarch]\nlabel = Other\nvariant = Backend\n"
               "src = trees/otherarch\ndst = lib/dxmt\n");
    ok(strstr(vars_json(), "t:[\"notproton\"]") != NULL,
       "an arm64 tree is offered only to the tool that runs arm64 Wine");
    clear_vars();
    write_var("nolabel.conf", "[nolabel]\nsrc = trees/otherarch\ndst = lib/dxmt\n");
    {
        const char *j = vars_json();
        ok(strstr(j, "l:\"nolabel\"") != NULL,
           "a variant on its own is labelled with its id rather than saying it twice");
        ok(strstr(j, "v:\"nolabel\"") != NULL, "and is its own group");
    }

    puts("== a tree carrying both architectures");
    clear_vars();
    make_dir("mkdir -p '%s/trees/both/'{x86_64,aarch64}'-windows'%s", g_home, "");
    make_asset("trees/both/x86_64-windows/d3d11.dll");
    make_asset("trees/both/aarch64-windows/d3d11.dll");
    write_var("bothslots.conf",
               "[bothslots]\nlabel = Both\nvariant = Backend\n"
               "src = trees/both\ndst = lib/dxmt\n");
    // A cross build produces one architecture at a time but installs them into one
    // prefix, so a shared src holds both -- and the first runner has only the x86_64 slot.
    ok(strstr(vars_json(), "t:[\"notproton\",\"notproton-26.3\",\"notproton-fex-rosetta\"]")
       != NULL, "is offered everywhere, each runner taking the slot it has");

    puts("== an i386 slot the FEX runner loads itself");
    clear_vars();
    make_dir("mkdir -p '%s/Library/Application Support/notproton/runners/"
             "crossover-27.0-fex/CrossOver/lib/dxvk/'{i386,x86_64}'-windows'%s", g_home, "");
    make_dir("mkdir -p '%s/trees/dxvk/'{i386,x86_64}'-windows'%s", g_home, "");
    make_asset("trees/dxvk/i386-windows/d3d9.dll");
    make_asset("trees/dxvk/x86_64-windows/d3d9.dll");
    write_var("dxvkmac.conf",
               "[dxvkmac]\nlabel = Dxvk\nvariant = DXVK\n"
               "src = trees/dxvk\ndst = lib/dxvk\n");
    ok(strstr(vars_json(), "t:[\"notproton\",\"notproton-fex-rosetta\"]") != NULL,
       "a tree with i386 is offered to the FEX tool where its runner has no arm64 slot");
    ok(strstr(vars_json(), "v:\"DXVK\",b:\"dxvk\",") != NULL, "lib/dxvk is DXVK's folder");
    clear_vars();
    make_dir("mkdir -p '%s/trees/sixtyfour/x86_64-windows'%s", g_home, "");
    make_asset("trees/sixtyfour/x86_64-windows/d3d9.dll");
    write_var("sixtyfour.conf",
               "[sixtyfour]\nlabel = Sixtyfour\nvariant = DXVK\n"
               "src = trees/sixtyfour\ndst = lib/dxvk\n");
    ok(strstr(vars_json(), "t:[\"notproton-fex-rosetta\"]") != NULL,
       "and one with only x86_64 is not");
    clear_vars();
    make_dir("mkdir -p '%s/trees/old/'{i386,x86_64}'-windows'%s", g_home, "");
    make_asset("trees/old/i386-windows/d3d11.dll");
    make_asset("trees/old/x86_64-windows/d3d11.dll");
    make_dir("mkdir -p '%s/Library/Application Support/notproton/runners/"
             "crossover-27.0-fex/CrossOver/lib/dxmt/i386-windows'%s", g_home, "");
    write_var("oldx86.conf",
               "[oldx86]\nlabel = Old\nvariant = Backend\n"
               "src = trees/old\ndst = lib/dxmt\n");
    ok(strstr(vars_json(), "t:[\"notproton-26.3\",\"notproton-fex-rosetta\"]") != NULL,
       "an x86 tree with i386 in it is not offered to the FEX tool beside an arm64 slot");
    make_dir("rmdir '%s/Library/Application Support/notproton/runners/"
             "crossover-27.0-fex/CrossOver/lib/dxmt/i386-windows'%s", g_home, "");
    clear_vars();
    make_dir("mkdir -p '%s/Library/Application Support/notproton/runners/"
             "crossover-27.0-fex/CrossOver/lib/armonly/aarch64-windows'%s", g_home, "");
    make_dir("mkdir -p '%s/trees/armonly/aarch64-windows'%s", g_home, "");
    make_asset("trees/armonly/aarch64-windows/d3d11.dll");
    write_var("armonly.conf",
               "[armonly]\nlabel = Arm\nvariant = Backend\n"
               "src = trees/armonly\ndst = lib/armonly\n");
    ok(strstr(vars_json(), "t:[\"notproton\"]") != NULL,
       "an arm64 tree is not offered to the Rosetta tool, even with no x86_64 slot");
    ok(strstr(vars_json(), ",b:") == NULL, "a folder that is no graphics backend's names none");
    clear_vars();
    make_dir("mkdir -p '%s/Library/Application Support/notproton/runners/"
             "crossover-27.0-fex/CrossOver/lib/thirtytwo/i386-windows'%s", g_home, "");
    make_dir("mkdir -p '%s/trees/thirtytwo/i386-windows'%s", g_home, "");
    make_asset("trees/thirtytwo/i386-windows/d3d9.dll");
    write_var("thirtytwo.conf",
               "[thirtytwo]\nlabel = Thirtytwo\nvariant = DXVK\n"
               "src = trees/thirtytwo\ndst = lib/thirtytwo\n");
    ok(strstr(vars_json(), "t:[\"notproton\"]") != NULL,
       "an i386 tree is offered to the FEX tool and not the Rosetta tool");

    puts("== rejections");
    clear_vars();
    write_var("ok-one.conf",
               "[ok-one]\nlabel = Fine\nvariant = Backend\n"
               "src = trees/one\ndst = lib/dxmt\n");
    write_var("typo.conf",
               "[typo]\nlabel = Typo\nvariant = Backend\n"
               "src = trees/one\ndst = lib/dxmt\nsrcc = elsewhere\n");
    write_var("nowhere.conf",
               "[nowhere]\nlabel = No source\nvariant = Backend\n");
    write_var("escape.conf",
               "[escape]\nlabel = Escape\nvariant = Backend\n"
               "src = trees/one\ndst = ../../lib/wine\n");
    write_var("absolute.conf",
               "[absolute]\nlabel = Absolute\nvariant = Backend\n"
               "src = trees/one\ndst = /lib/wine\n");
    {
        const char *j = vars_json();
        ok(strstr(j, "ok-one") != NULL, "a good descriptor still loads");
        ok(strstr(j, "typo") == NULL, "an unknown field is refused");
        ok(strstr(j, "No source") == NULL, "a descriptor with no src is refused");
        ok(strstr(j, "escape") == NULL, "a dst that climbs out of the runner is refused");
        ok(strstr(j, "absolute") == NULL, "an absolute dst is refused");
    }

    puts("== replacing wine's own files needs a build");
    clear_vars();
    make_dir("mkdir -p '%s/Library/Application Support/notproton/runners/"
             "crossover-26.3.0/CrossOver/lib/wine/'{x86_64-windows,x86_64-unix}%s", g_home, "");
    make_dir("mkdir -p '%s/Library/Application Support/notproton/runners/"
             "crossover-27.0-fex/CrossOver/lib/wine/'{x86_64,aarch64}'-windows'%s", g_home, "");
    make_asset("trees/winefix/x86_64-windows/win32u.dll");
    write_var("winefix.conf", "[winefix]\nsrc = trees/winefix\ndst = lib/wine\n");
    ok(strstr(vars_json(), "t:[\"notproton-26.3\",\"notproton-fex-rosetta\"]") != NULL,
       "adding a file to lib/wine needs no build");
    make_asset("Library/Application Support/notproton/runners/crossover-26.3.0/CrossOver/lib/wine/"
               "x86_64-windows/win32u.dll");
    ok(strstr(vars_json(), "t:[\"notproton-fex-rosetta\"]") != NULL,
       "replacing one a runner ships is left out on that runner only");
    write_var("winefix.conf", "[winefix]\nsrc = trees/winefix\ndst = lib/wine\nbuild = 26.3.0\n");
    ok(strstr(vars_json(), "t:[\"notproton-26.3\"]") != NULL, "naming a build offers it to that build's tool");
    write_var("winefix.conf", "[winefix]\nsrc = trees/winefix\ndst = lib/wine\nbuild = 27.0-fex\n");
    ok(strstr(vars_json(), "t:[\"notproton-fex-rosetta\"]") != NULL,
       "and only to the tools on that build that run the tree's architecture");
    clear_vars();
    make_asset("trees/dotdst/lib/wine/x86_64-windows/WIN32U.DLL");
    write_var("dotdst.conf", "[dotdst]\nsrc = trees/dotdst\ndst = .\n");
    ok(strstr(vars_json(), "{k:\"dotdst\",l:\"dotdst\",v:\"dotdst\",t:[\"notproton\",\"notproton-fex-rosetta\"]}") != NULL,
       "a file reached from dst = . in another case is still Wine's");
    clear_vars();
    make_asset("Library/Application Support/notproton/runners/crossover-26.3.0/CrossOver/lib/dxmt/"
               "x86_64-windows/dxgi.dll");
    make_asset("trees/viaparent/dxmt/x86_64-windows/dxgi.dll");
    write_var("viaparent.conf", "[viaparent]\nsrc = trees/viaparent\ndst = lib\n");
    ok(strstr(vars_json(), "t:[\"notproton\",\"notproton-26.3\",\"notproton-fex-rosetta\"]") != NULL,
       "replacing a DXMT file needs no build");

    puts("== the steam bridge is not a variant's to change");
    clear_vars();
    make_asset("trees/bridge/x86_64-windows/win32u.dll");
    make_asset("trees/bridge/x86_64-unix/lsteamclient.so");
    write_var("bridge.conf", "[bridge]\nsrc = trees/bridge\ndst = lib/wine\nbuild = 26.3.0\n");
    ok(strstr(vars_json(), "bridge") == NULL, "a tree carrying lsteamclient is not offered");
    clear_vars();
    write_var("bridge2.conf", "[bridge2]\nsrc = trees/winefix\ndst = lib/wine\nbuild = 26.3.0\n"
                              "remove = ./x86_64-windows//ntdll.dll\n");
    ok(strstr(vars_json(), "bridge2") == NULL, "removing ntdll however it is spelled is not offered");
    clear_vars();
    write_var("bridge3.conf", "[bridge3]\nsrc = trees/winefix\ndst = Lib/Wine\nbuild = 26.3.0\n"
                              "remove = X86_64-Windows/NTDLL.DLL\n");
    ok(strstr(vars_json(), "bridge3") == NULL, "or in another case, which APFS takes for the same file");
    clear_vars();
    make_asset("trees/upper/x86_64-windows/win32u.dll");
    make_asset("trees/upper/x86_64-windows/NTDLL.DLL");
    write_var("upper.conf", "[upper]\nsrc = trees/upper\ndst = lib/wine\nbuild = 26.3.0\n");
    ok(strstr(vars_json(), "upper") == NULL, "nor a tree spelling it that way");

    puts("== an entitlement only Apple can sign for");
    clear_vars();
    make_dir("mkdir -p '%s/Library/Application Support/notproton/runners/"
             "crossover-26.3.0/CrossOver/bin'%s", g_home, "");
    make_dir("printf '\\317\\372\\355\\376<key>com.apple.developer.x</key>' > '%s/Library/Application Support/"
             "notproton/runners/crossover-26.3.0/CrossOver/bin/loader'%s", g_home, "");
    make_dir("printf 'plain' > '%s/Library/Application Support/notproton/runners/"
             "crossover-26.3.0/CrossOver/bin/script'%s", g_home, "");
    make_asset("trees/apple/bin/loader");
    write_var("apple.conf", "[apple]\nsrc = trees/apple\ndst = .\nbuild = 26.3.0\n");
    ok(strstr(vars_json(), "{k:\"apple\",l:\"apple\",v:\"apple\",t:[]}") != NULL,
       "replacing a file holding one is not offered");
    clear_vars();
    make_asset("trees/plain/bin/script");
    write_var("plain.conf", "[plain]\nsrc = trees/plain\ndst = .\nbuild = 26.3.0\n");
    ok(strstr(vars_json(), "{k:\"plain\",l:\"plain\",v:\"plain\",t:[\"notproton-26.3\"]}") != NULL,
       "replacing one that doesn't still is");

    puts("== links in a tree are not followed");
    clear_vars();
    make_asset("elsewhere/x86_64-windows/d3d11.dll");
    make_dir("mkdir -p '%s/trees/linked' && ln -s '%s/elsewhere/x86_64-windows' "
             "\"$HOME/trees/linked/x86_64-windows\"", g_home, g_home);
    write_var("linked.conf", "[linked]\nsrc = trees/linked\ndst = lib/dxmt\n");
    ok(strcmp(vars_json(), "[]") == 0, "a tree holding only a linked folder is not offered");

    puts("== removes");
    clear_vars();
    make_asset("Library/Application Support/notproton/runners/crossover-26.3.0/CrossOver/lib/dxmt/"
               "x86_64-windows/nvapi64.dll");
    make_dir("mkdir -p '%s/trees/emptytree'%s", g_home, "");
    write_var("onlyremove.conf",
              "[onlyremove]\nsrc = trees/emptytree\ndst = lib/dxmt\nremove = x86_64-windows/nvapi64.dll\n");
    ok(strstr(vars_json(), "{k:\"onlyremove\",l:\"onlyremove\",v:\"onlyremove\",b:\"dxmt\",t:[\"notproton-26.3\"]}") != NULL,
       "a variant that only removes is offered where the runner has the file");

    puts("== a tree holding nothing");
    clear_vars();
    make_dir("mkdir -p '%s/trees/empty/x86_64-windows'%s", g_home, "");
    write_var("hollow.conf",
               "[hollow]\nlabel = Hollow\nvariant = Backend\n"
               "src = trees/empty\ndst = lib/dxmt\n");
    ok(strcmp(vars_json(), "[]") == 0, "is not offered at all");

    puts("== a variant for some games");
    clear_vars();
    write_var("games.conf",
               "[games]\nvariant = Backend\nsrc = trees/one\ndst = lib/dxmt\n"
               "apps = 287700\napps = 631510\n");
    ok(strstr(vars_json(), ",ap:[\"287700\",\"631510\"]}") != NULL, "names its games");

    puts("== a label cannot break the page it renders into");
    clear_vars();
    write_var("quoted.conf",
               "[quoted]\nvariant = Backend\n"
               "label = He said \"go\" \\ onwards\nsrc = trees/one\ndst = lib/dxmt\n");
    ok(strstr(vars_json(), "l:\"He said \\\"go\\\" \\\\ onwards\"") != NULL,
       "quotes and backslashes are escaped");

    puts("== the list the page refetches");
    make_dir("mkdir -p '%s'%s", g_featdir, "");
    clear_descs();
    write_desc("50-live.conf",
               "[NOTPROTON_LIVE]\nlabel = Live \"one\", two: three\nsection = dev\n"
               "type = choice\nchoice = a = A\nchoice = b\napps = 2483190\n");
    {
        char *j = live_json();
        ok(j && strncmp(j, "{\"s\":0,\"h\":0,\"r\":{\"NOTPROTON_LIVE\":1},\"f\":[{\"k\":\"NOTPROTON_LIVE\","
                         "\"l\":\"Live \\\"one\\\", two: three\"", 93) == 0,
           "starts with the show-all flag, the notice flags, the readiness and the plugin row, keys quoted");
        ok(j && strstr(j, "\"ap\":[\"2483190\"]") && strstr(j, "\"ch\":[{\"v\":\"a\",\"l\":\"A\"},"),
           "lists and nested rows have their keys quoted too");
        ok(j && strstr(j, ",\"v\":[{\"k\":\"quoted\",\"l\":\"He said \\\"go\\\" \\\\ onwards\"") != NULL,
           "carries the variant rows");
        ok(j && !strstr(j, "{k:") && !strstr(j, ",l:"), "leaves no bare key");
        ok(j && strstr(j, ",\"modes\":[") != NULL, "refreshes available full-screen resolutions");
        ok(j && strstr(j, ",\"m\":[\"fexmac\",\"odd\\\"name\"]}") != NULL, "carries the tool list");
        free(j);
    }
    np_webpatch_set_tool_builds(NULL, NULL, NULL, 0);
    {
        char *j = live_json();
        ok(j && strstr(j, "\"t\":[\"notproton-26.3\",\"notproton-fex-rosetta\"]") != NULL,
           "variants survive a refresh");
        free(j);
    }
    np_webpatch_set_tool_builds(NULL, NULL, NULL, 0);
    {
        char *j = live_json();
        ok(j && strstr(j, "\"t\":[\"notproton-26.3\",\"notproton-fex-rosetta\"]") != NULL,
           "variants survive a refresh");
        free(j);
    }
    {
        char flag[1100];
        FILE *f;
        np_support_path(flag, sizeof(flag), g_home, NP_SHOW_ALL_PLUGINS_FILE);
        if ((f = fopen(flag, "w"))) fclose(f);
        char *j = live_json();
        ok(j && strncmp(j, "{\"s\":1,", 7) == 0, "reports the show-all flag as it is now");
        free(j);
        unlink(flag);
    }
    {
        char path[1100];
        FILE *f;
        write_desc("52-rec.conf", "[NOTPROTON_REC]\nlabel = Rec\nimproves = 631510\nneeded_for = 287700 It crashes.\n");
        np_support_path(path, sizeof(path), g_home, NP_DISMISSED_FIXES_FILE);
        if ((f = fopen(path, "w"))) {
            fputs("631510\tNOTPROTON_B\n287700\tNOTPROTON_C\n631510\tNOTPROTON_A\n"
                  "631510\tNOTPROTON_B\nnot a line\n1\t../evil\n", f);
            fclose(f);
        }
        char *j = live_json();
        ok(j && strstr(j, "\"im\":[\"631510\"]") != NULL, "carries the games a plugin improves");
        ok(j && strstr(j, "\"nf\":[\"287700 It crashes.\"]") != NULL, "carries the games a plugin is needed for, with what it fixes");
        ok(j && strstr(j, ",\"x\":{\"287700\":[\"NOTPROTON_C\"],\"631510\":[\"NOTPROTON_A\",\"NOTPROTON_B\"]},\"y\":{},\"e\":") != NULL,
           "carries what each game dismissed, once each, and nothing malformed");
        free(j);
        unlink(path);
        j = live_json();
        ok(j && strstr(j, ",\"x\":{},\"y\":{},\"e\":") != NULL, "an empty dismissal list without the file");
        free(j);
        np_support_path(path, sizeof(path), g_home, NP_DISMISSED_MARKS_FILE);
        if ((f = fopen(path, "w"))) { fputs("287700\tNOTPROTON_C\n", f); fclose(f); }
        j = live_json();
        ok(j && strstr(j, ",\"x\":{},\"y\":{\"287700\":[\"NOTPROTON_C\"]},\"e\":") != NULL,
           "carries the marks each game dismissed apart from its alerts");
        unlink(path);
        free(j);
        char flag[1100];
        np_support_path(flag, sizeof(flag), g_home, NP_HIDE_FIX_MARKS_FILE);
        if ((f = fopen(flag, "w"))) fclose(f);
        j = live_json();
        ok(j && strncmp(j, "{\"s\":0,\"h\":2,", 13) == 0, "reports the marks turned off");
        unlink(flag);
        free(j);
    }
    write_desc("51-late.conf", "[NOTPROTON_LATE]\nlabel = Late\n");
    {
        char *j = live_json();
        ok(j && strstr(j, "\"k\":\"NOTPROTON_LATE\"") != NULL, "a plugin added since is in the next answer");
        free(j);
    }

    puts("== refusals for the defaults page");
    clear_descs();
    write_desc("50-live.conf", "[NOTPROTON_LIVE]\nlabel = Live\n");
    {
        char *j = live_json();
        ok(j && strstr(j, ",\"e\":[],\"en\":0,") != NULL, "nothing refused, an empty list");
        free(j);
        write_desc("53-bad.conf", "[NOTPROTON_BAD]\nlabel = Bad\nnope = 1\n[bad id]\nlabel = X\n");
        write_var("zz-bad.conf", "[zz]\nsrc = trees/one\n");
        j = live_json();
        ok(j && strstr(j, ",\"e\":[{\"s\":\"NOTPROTON_BAD\",\"c\":\"unknown-field:nope\"},"
                          "{\"s\":\"53-bad.conf\",\"c\":\"bad-id\"},"
                          "{\"s\":\"zz\",\"c\":\"missing-required:dst\"}],\"en\":3,") != NULL,
           "each refusal with its reason, a bad id under its file, variants too");
        free(j);
        write_desc("53-bad.conf", "[NOTPROTON_B0]\nx = 1\n[NOTPROTON_B1]\nx = 1\n[NOTPROTON_B2]\nx = 1\n"
                                  "[NOTPROTON_B3]\nx = 1\n[NOTPROTON_B4]\nx = 1\n[NOTPROTON_B5]\nx = 1\n"
                                  "[NOTPROTON_B6]\nx = 1\n[NOTPROTON_B7]\nx = 1\n[NOTPROTON_B8]\nx = 1\n");
        j = live_json();
        ok(j && strstr(j, "\"NOTPROTON_B7\"") && !strstr(j, "\"NOTPROTON_B8\"") && strstr(j, "],\"en\":10,"),
           "eight are named, all are counted");
        free(j);
        {
            char body[1400];
            memset(body, 0, sizeof(body));
            strcpy(body, "[long]\ndst = lib/dxmt\nsrc = ");
            memset(body + strlen(body), 'a', 1100);
            strcat(body, "\n");
            clear_vars();
            write_desc("53-bad.conf", "# emptied\n");
            write_var("long.conf", body);
            j = live_json();
            ok(j && strstr(j, "{\"s\":\"long\",\"c\":\"bad-value:src\"}") != NULL, "a src too long to use is a bad src");
            free(j);
            clear_vars();
        }
        write_desc("53-bad.conf", "# emptied\n");
        clear_vars();
    }

    puts("== a plugin translated into other languages");
    {
        clear_descs();
        write_desc("60-tr.conf",
                   "[NOTPROTON_TR]\nlabel = Hud\ndescription = Draws a HUD.\ngroup = Tools\n"
                   "description_on = Ctrl+H hides it.\nimproves = 287700 Videos show.\nimproves = 631510\n"
                   "[NOTPROTON_ENV_TR_POS]\nlabel = Position\ntype = choice\ndepends = NOTPROTON_TR\n"
                   "choice = tl = Top left\nchoice = tr = Top right\n"
                   "[NOTPROTON_PLAIN]\nlabel = Plain\n");
        snprintf(cmd, sizeof(cmd), "mkdir -p '%s/translations/60-tr' '%s/translations/70-gone'", g_featdir, g_featdir);
        ok(system(cmd) == 0, "made the translations folders");
        write_desc("translations/60-tr/zh-Hans.lang",
                   "[NOTPROTON_TR]\nlabel = 抬头显示\ngroup = 工具\ndescription_on = 按 Ctrl+H 隐藏。\n"
                   "improves = 287700 视频正常显示。\n"
                   "[NOTPROTON_ENV_TR_POS]\nchoice = tl = 左上\n");
        write_desc("translations/60-tr/it.lang", "[NOTPROTON_TR]\nlabel = Indicatore\n[NOTPROTON_TR_BAD]\nenv = A=1\n");
        write_desc("translations/60-tr/italian.lang", "[NOTPROTON_TR]\nlabel = No language\n");
        write_desc("translations/60-tr.it.lang", "[NOTPROTON_TR]\nlabel = Loose file\n");
        write_desc("translations/70-gone/it.lang", "[NOTPROTON_TR]\nlabel = No plugin\n");
        write_desc("translations/60-tr/zh_CN.lang", "[NOTPROTON_TR]\nlabel = Second file\n");
        const char *j = feats_json();
        ok(strstr(j, "{k:\"NOTPROTON_TR\",l:\"Hud\",") != NULL, "a row keeps its own text");
        ok(strstr(j, ",tr:{\"it\":{l:\"Indicatore\"},"
                     "\"zh-hans\":{l:\"抬头显示\",gr:\"工具\",dn:[\"按 Ctrl+H 隐藏。\"],"
                     "im:{\"287700\":\"视频正常显示。\"}}}") != NULL,
           "and carries each language's, keyed by its lower-case tag");
        ok(strstr(j, "tr:{\"zh-hans\":{ch:{\"tl\":\"左上\"}}}") != NULL, "a choice's label is keyed by its value");
        ok(strstr(j, "No language") == NULL, "a file whose name gives no language is skipped");
        ok(strstr(j, "Loose file") == NULL, "so is a file outside a plugin's folder");
        ok(strstr(j, "No plugin") == NULL, "and a folder for a plugin that isn't there translates nothing");
        ok(strstr(j, "Second file") == NULL, "a second file of the same language loses to the first, as in the app");
        ok(strstr(j, "{k:\"NOTPROTON_PLAIN\",l:\"Plain\",on:\"1\",off:\"\",dep:\"\",d:\"\",de:1}") != NULL,
           "a row nobody translated has no tr");
        snprintf(cmd, sizeof(cmd), "rm -rf '%s/translations'", g_featdir);
        ok(system(cmd) == 0, "removed the translations folder");
        clear_descs();
    }

    puts("== a plugin's translations only reach its own rows");
    {
        clear_descs();
        write_desc("60-mine.conf", "[NOTPROTON_MINE]\nlabel = Mine\n");
        write_desc("61-theirs.conf", "[NOTPROTON_THEIRS]\nlabel = Theirs\n");
        snprintf(cmd, sizeof(cmd), "mkdir -p '%s/translations/60-mine'", g_featdir);
        ok(system(cmd) == 0, "made the translations folder");
        write_desc("translations/60-mine/it.lang",
                   "[NOTPROTON_MINE]\nlabel = Mio\n[NOTPROTON_THEIRS]\nlabel = Rubato\n");
        const char *j = feats_json();
        ok(strstr(j, "tr:{\"it\":{l:\"Mio\"}}") != NULL, "its own row is translated");
        ok(strstr(j, "Rubato") == NULL, "another plugin's row is not");
        snprintf(cmd, sizeof(cmd), "rm -rf '%s/translations'", g_featdir);
        ok(system(cmd) == 0, "removed the translations folder");
        clear_descs();
    }

    puts("== a plugin with too many language files");
    {
        int langs = 0;
        clear_descs();
        write_desc("60-langs.conf", "[NOTPROTON_LANGS]\nlabel = Langs\n");
        snprintf(cmd, sizeof(cmd), "mkdir -p '%s/translations/60-langs'", g_featdir);
        ok(system(cmd) == 0, "made the translations folder");
        for (int i = 0; i < 65; i++) {
            char name[64], body[64];
            snprintf(name, sizeof(name), "translations/60-langs/en-r%d.lang", i);
            snprintf(body, sizeof(body), "[NOTPROTON_LANGS]\nlabel = L%d\n", i);
            write_desc(name, body);
        }
        for (const char *j = feats_json(); (j = strstr(j, ":{l:\"L")); j++) langs++;
        ok(langs == 64, "the first 64 count and the rest are skipped");
        snprintf(cmd, sizeof(cmd), "rm -rf '%s/translations'", g_featdir);
        ok(system(cmd) == 0, "removed the translations folder");
        clear_descs();
    }

    puts("== more translations than one directory's records");
    {
        // 300 rows in two languages is past the 512 a directory of confs may hold.
        static char conf[300 * 40], it[300 * 40], de[300 * 40];
        size_t nc = 0, ni = 0, nd = 0;
        clear_descs();
        for (int i = 0; i < 300; i++) {
            nc += (size_t)snprintf(conf + nc, sizeof(conf) - nc, "[NOTPROTON_MANY_%d]\nlabel = Row %d\n", i, i);
            ni += (size_t)snprintf(it + ni, sizeof(it) - ni, "[NOTPROTON_MANY_%d]\nlabel = Riga %d\n", i, i);
            nd += (size_t)snprintf(de + nd, sizeof(de) - nd, "[NOTPROTON_MANY_%d]\nlabel = Zeile %d\n", i, i);
        }
        write_desc("61-many.conf", conf);
        snprintf(cmd, sizeof(cmd), "mkdir -p '%s/translations/61-many'", g_featdir);
        ok(system(cmd) == 0, "made the translations folder");
        write_desc("translations/61-many/de.lang", de);
        write_desc("translations/61-many/it.lang", it);
        const char *j = feats_json();
        ok(strstr(j, "{k:\"NOTPROTON_MANY_299\",l:\"Row 299\",") != NULL, "every row is there");
        ok(strstr(j, "tr:{\"de\":{l:\"Zeile 299\"},\"it\":{l:\"Riga 299\"}}") != NULL,
           "and the last one still has both languages");
        snprintf(cmd, sizeof(cmd), "rm -rf '%s/translations'", g_featdir);
        ok(system(cmd) == 0, "removed the translations folder");
        clear_descs();
    }

    puts("== plugins on by default");
    {
        char path[2048];
        FILE *f;
        write_desc("63-pd.conf", "[NOTPROTON_PDW]\nlabel = W\n\n[NOTPROTON_PDB]\nlabel = B\n\n[NOTPROTON_PDN]\nlabel = N\n");
        np_support_path(path, sizeof path, g_home, NP_PLUGIN_DEFAULTS_FILE);
        if ((f = fopen(path, "w"))) {
            fputs("windows NOTPROTON_PDW\nwindows NOTPROTON_PDB\nmacos NOTPROTON_PDB\nmacos NOTPROTON_PDWX\n"
                  "macos NOTPROTON_PDWX\n", f);
            fclose(f);
        }
        const char *j = feats_json();
        const char *w = strstr(j, "{k:\"NOTPROTON_PDW\""), *b = strstr(j, "{k:\"NOTPROTON_PDB\""),
                   *n = strstr(j, "{k:\"NOTPROTON_PDN\"");
        ok(w && strstr(w, ",pd:1,") && strstr(w, ",pd:1,") < b, "a row on by default for Windows games says so");
        ok(b && strstr(b, ",pd:3,") && strstr(b, ",pd:3,") < n, "and one on for both says both");
        ok(n && !strstr(n, ",pd:"), "a row the file doesn't name has no bits");
        char *lj = live_json();
        ok(lj && strstr(lj, "\"o\":[[\"NOTPROTON_PDWX\",2]]"),
           "an ID in the file that no installed plugin has is listed with its bits, once");
        free(lj);
        remove(path);
        j = feats_json();
        ok(!strstr(j, ",pd:"), "without the file no row has any");
        lj = live_json();
        ok(lj && strstr(lj, "\"o\":[]"), "and nothing is listed as removed");
        free(lj);
        clear_descs();
    }

    puts("== buttons");
    {
        char want[2400];
        write_desc("62-buttons.conf",
                   "[NOTPROTON_FOLDER]\nlabel = Mods\ntype = button\nopen = mods/here\nbutton = Show\n"
                   "[NOTPROTON_PAGE]\nlabel = Guide\ntype = button\nopen = https://example.com/a\n"
                   "[NOTPROTON_TOOLS]\nlabel = Tools\ntype = button\nbutton = A\nopen = mods/here\n"
                   "button = B\nrun = tools/go.sh\nbutton = C\nopen = https://example.com/b\n"
                   "[NOTPROTON_PAIR]\nlabel = Pair\ntype = button\nbutton = A\nopen = mods/here\n"
                   "button = B\nopen = https://example.com/c\n"
                   "[NOTPROTON_FOUR]\nlabel = Four\ntype = button\nbutton = A\nrun = tools/go.sh\nbutton = B\n"
                   "run = tools/go.sh\nbutton = C\nopen = mods/here\nbutton = D\nopen = https://example.com/d\n");
        ok(strstr(ready_json(), "\"NOTPROTON_FOLDER\":0") != NULL, "a folder that isn't there yet isn't ready");
        ok(strstr(ready_json(), "\"NOTPROTON_PAGE\":1") != NULL, "a web page always is");
        ok(strstr(ready_json(), "\"NOTPROTON_TOOLS\":4") != NULL, "in a row of three, only the page's button is ready");
        ok(strstr(ready_json(), "\"NOTPROTON_PAIR\":2") != NULL, "in a row of two, the second is the page");
        ok(strstr(ready_json(), "\"NOTPROTON_FOUR\":8") != NULL, "and in a row of four, the fourth");
        snprintf(cmd, sizeof(cmd), "mkdir -p '%s/mods/here' '%s/tools' && touch '%s/tools/go.sh'", g_home, g_home, g_home);
        ok(system(cmd) == 0, "made the folder, and a script that can't run yet");
        ok(strstr(ready_json(), "\"NOTPROTON_FOLDER\":1") != NULL, "after which the folder's button is ready");
        ok(strstr(ready_json(), "\"NOTPROTON_TOOLS\":5") != NULL, "and so is the first in the row, but not the script");
        ok(strstr(ready_json(), "\"NOTPROTON_PAIR\":3") != NULL && strstr(ready_json(), "\"NOTPROTON_FOUR\":12") != NULL,
           "and the folder's button in the rows of two and four");
        snprintf(cmd, sizeof(cmd), "chmod +x '%s/tools/go.sh'", g_home);
        ok(system(cmd) == 0 && strstr(ready_json(), "\"NOTPROTON_TOOLS\":7") != NULL
           && strstr(ready_json(), "\"NOTPROTON_FOUR\":15") != NULL,
           "once the script can run, its buttons are ready too");
        const char *j = feats_json();
        snprintf(want, sizeof(want), ",ba:[{op:\"%s/mods/here\"}],bl:[\"Show\"],ty:\"button\"}", g_home);
        ok(strstr(j, want) != NULL, "the folder reaches the panel as a full path, with its button's text");
        ok(strstr(j, ",ba:[{op:\"https://example.com/a\",ow:1}],ty:\"button\"}") != NULL,
           "a page arrives as written, marked as a page");
        snprintf(want, sizeof(want), ",ba:[{op:\"%s/mods/here\"},{r:1},{op:\"https://example.com/b\",ow:1}],"
                 "bl:[\"A\",\"B\",\"C\"],ty:\"button\"}", g_home);
        ok(strstr(j, want) != NULL, "a row's buttons keep their order, and a script's path stays out of the page");
        snprintf(want, sizeof(want), ",ba:[{r:1},{r:1},{op:\"%s/mods/here\"},{op:\"https://example.com/d\",ow:1}],"
                 "bl:[\"A\",\"B\",\"C\",\"D\"],ty:\"button\"}", g_home);
        ok(strstr(j, want) != NULL, "and a row can have four");
        clear_descs();
        write_desc("63-retry.conf",
                   "[NOTPROTON_RETRY]\nlabel = Retry\ntype = button\nrun = tools/go.sh\nmissing = tools/a.dll\n"
                   "missing = tools/b.dll\n");
        ok(strstr(feats_json(), ",ms:1") == NULL, "a row for missing files shows while they're missing");
        snprintf(cmd, sizeof(cmd), "touch '%s/tools/a.dll'", g_home);
        ok(system(cmd) == 0 && strstr(feats_json(), ",ms:1") == NULL, "and while any one of them is");
        snprintf(cmd, sizeof(cmd), "touch '%s/tools/b.dll'", g_home);
        ok(system(cmd) == 0 && strstr(feats_json(), ",ms:1") != NULL, "then goes once they're all there");
        clear_descs();
    }

    puts("== a missing variant directory");
    clear_vars();
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", g_vardir);
    if (system(cmd) != 0) { shout("cannot remove %s", g_vardir); g_failed++; }
    ok(strcmp(vars_json(), "[]") == 0, "offers nothing, since nothing ships by default");

    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", g_home);
    if (system(cmd) != 0) shout("note: could not remove %s", g_home);

    if (g_failed) { printf("\n%d failure(s)\n", g_failed); return 1; }
    puts("\n==> featcheck: plugins and variants load, validate and report readiness");
    return 0;
}
