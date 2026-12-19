// Tests for pluginlaunch.c.
#include "../feats/pluginlaunch.c"

#include <stdarg.h>
#include <unistd.h>

int   np_log_level = 0;
FILE *np_log_file  = NULL;

static int  failures;
static char home[PATH_MAX];

static void check(int cond, const char *what) {
    if (!cond) failures++;
    printf("  %s  %s\n", cond ? "ok  " : "FAIL", what);
}

static void put_file(const char *rel, const char *text) {
    char path[PATH_MAX], dir[PATH_MAX];
    snprintf(path, sizeof path, "%s/%s", home, rel);
    snprintf(dir, sizeof dir, "mkdir -p \"$(dirname '%s')\"", path);
    if (system(dir) != 0) { perror("mkdir"); exit(2); }
    FILE *f = fopen(path, "w");
    if (!f) { perror(path); exit(2); }
    fputs(text, f);
    fclose(f);
}

#define LAUNCHER 3000000001u
#define GAME     3000000002u

static char launcher_exe[PATH_MAX], game_exe[PATH_MAX];

static const char *tool_dir = "/t/notproton-fex-1";
const char *np_compat_app_tool_dir(uint32_t appid) { (void)appid; return tool_dir; }
static const char *tool_flavor_of = "fex";
size_t np_compat_tool_flavors(const char **names, const char **flavors, size_t max) {
    if (!max || !tool_dir) return 0;
    names[0] = strrchr(tool_dir, '/') + 1;
    flavors[0] = tool_flavor_of;
    return 1;
}
void *np_compat_manager(void) { return NULL; }
void *np_compat_user(const void *compat_mgr) { (void)compat_mgr; return NULL; }
const char *np_usershortcuts_exe(const void *user, uint32_t appid) {
    (void)user;
    return appid == LAUNCHER ? launcher_exe : appid == GAME ? game_exe : NULL;
}

static void make_conf(void) {
    put_file("Library/Application Support/notproton/plugins/t.conf",
             "[NOTPROTON_T]\n"
             "label = T\n"
             "launch = Launcher = launcher.exe =\n"
             "launch = Game = games/g.exe = --game=g \"two words\"\n"
             "launch = Missing = games/none.exe = --game=none\n"
             "[NOTPROTON_ANY_GAME]\n"
             "label = Any game\n"
             "present = */g.exe\n"
             "[NOTPROTON_THIS_GAME]\n"
             "label = This game\n"
             "present = nothing.exe\n"
             "present = g.exe\n");
}

static void make_home(void) {
    snprintf(home, sizeof home, "%s", "/tmp/pluginlaunch-check.XXXXXX");
    if (!mkdtemp(home)) { perror("mkdtemp"); exit(2); }
    setenv("HOME", home, 1);
    snprintf(launcher_exe, sizeof launcher_exe, "\"%s/hub/launcher.exe\"", home);
    snprintf(game_exe, sizeof game_exe, "\"%s/hub/games/g.exe\"", home);

    put_file("hub/launcher.exe", "");
    put_file("hub/games/g.exe", "");
    make_conf();
}

static const char *lead = "A=1 NOTPROTON_T=1";

static char *cmd_for(const char *exe, const char *tail) {
    static char cmd[PATH_MAX * 2];
    snprintf(cmd, sizeof cmd, "%s '/t/.'/run waitforexitandrun \"%s/%s\"%s", lead, home, exe, tail);
    return cmd;
}

static int took(const char *cmd, const char *want_tail) {
    char *got = np_pluginlaunch_take(cmd);
    char want[PATH_MAX * 2];
    if (!want_tail) {
        free(got);
        return got == NULL;
    }
    snprintf(want, sizeof want, "%s", want_tail);
    int ok = got && strcmp(got, want) == 0;
    if (!ok) printf("    want: %s\n    got:  %s\n", want, got ? got : "(nothing)");
    free(got);
    return ok;
}

int main(void) {
    make_home();

    printf("== a shortcut offers the choices whose files are next to its exe ==\n");
    char *json = np_pluginlaunch_json(LAUNCHER);
    check(json && strcmp(json, "[{\"k\":\"NOTPROTON_T\",\"on\":\"1\",\"l\":\"Launcher\",\"a\":\"\"},"
                               "{\"k\":\"NOTPROTON_T\",\"on\":\"1\",\"l\":\"Game\",\"a\":\"--game=g \\\"two words\\\"\"}]") == 0,
          "the launcher lists itself and the installed game, not the missing one");
    free(json);
    json = np_pluginlaunch_json(GAME);
    check(json && strcmp(json, "[]") == 0, "a shortcut with none of the files offers nothing");
    free(json);
    json = np_pluginlaunch_json(220240);
    check(json && strcmp(json, "[]") == 0, "a Steam game offers nothing");
    free(json);

    printf("== a choice carries its label in each language it was translated to ==\n");
    put_file("Library/Application Support/notproton/plugins/translations/t/zh-Hans.lang",
             "[NOTPROTON_T]\nlaunch = 启动器 = launcher.exe =\nlaunch = 游戏 = games/g.exe = --other\n");
    put_file("Library/Application Support/notproton/plugins/translations/t/ja.lang",
             "[NOTPROTON_T]\nlaunch = ゲーム = games/g.exe = --game=g \"two words\"\n");
    json = np_pluginlaunch_json(LAUNCHER);
    check(json && strcmp(json, "[{\"k\":\"NOTPROTON_T\",\"on\":\"1\",\"l\":\"Launcher\",\"a\":\"\",\"tr\":{\"zh-hans\":\"启动器\"}},"
                               "{\"k\":\"NOTPROTON_T\",\"on\":\"1\",\"l\":\"Game\",\"a\":\"--game=g \\\"two words\\\"\","
                               "\"tr\":{\"ja\":\"ゲーム\"}}]") == 0,
          "matched by file and arguments, so a line for other arguments is no match");
    free(json);
    {
        char cmd[PATH_MAX + 64];
        snprintf(cmd, sizeof cmd, "rm -rf '%s/Library/Application Support/notproton/plugins/translations'", home);
        if (system(cmd) != 0) { perror("rm"); exit(2); }
    }

    printf("== rows show where one of their files is ==\n");
    json = np_pluginlaunch_present_json(LAUNCHER);
    check(json && strcmp(json, "[\"NOTPROTON_ANY_GAME\"]") == 0, "a wildcard matches a game a folder down");
    free(json);
    json = np_pluginlaunch_present_json(GAME);
    check(json && strcmp(json, "[\"NOTPROTON_THIS_GAME\"]") == 0, "any one of a row's files is enough");
    free(json);
    json = np_pluginlaunch_present_json(220240);
    check(json && strcmp(json, "[]") == 0, "a Steam game has none");
    free(json);
    put_file("hub [x]/games/g.exe", "");
    snprintf(launcher_exe, sizeof launcher_exe, "\"%s/hub [x]/launcher.exe\"", home);
    json = np_pluginlaunch_present_json(LAUNCHER);
    check(json && strcmp(json, "[\"NOTPROTON_ANY_GAME\"]") == 0, "the shortcut's own folder is not a pattern");
    free(json);
    snprintf(launcher_exe, sizeof launcher_exe, "\"%s/hub/launcher.exe\"", home);

    printf("== a row's files gate its launch choices too ==\n");
    put_file("Library/Application Support/notproton/plugins/t.conf",
             "[NOTPROTON_T]\nlabel = T\npresent = elsewhere.exe\nlaunch = Launcher = launcher.exe =\n");
    json = np_pluginlaunch_json(LAUNCHER);
    check(json && strcmp(json, "[]") == 0, "none of them there, nothing offered");
    free(json);
    make_conf();

    printf("== a plugin that can't run offers nothing ==\n");
    tool_dir = NULL;
    json = np_pluginlaunch_json(LAUNCHER);
    check(json && strcmp(json, "[]") == 0, "a shortcut on another tool");
    free(json);
    tool_dir = "/t/notproton-fex-1";
    put_file("Library/Application Support/notproton/plugins/t.conf",
             "[NOTPROTON_T]\nlabel = T\ntools = notproton-26*\nlaunch = Launcher = launcher.exe =\n");
    json = np_pluginlaunch_json(LAUNCHER);
    check(json && strcmp(json, "[]") == 0, "a tool its patterns don't match");
    free(json);
    put_file("Library/Application Support/notproton/plugins/t.conf",
             "[NOTPROTON_T]\nlabel = T\ntools = notproton-fex*\nrequires = hub/gone.exe\n"
             "launch = Launcher = launcher.exe =\n");
    json = np_pluginlaunch_json(LAUNCHER);
    check(json && strcmp(json, "[]") == 0, "a required file that's missing");
    free(json);
    put_file("Library/Application Support/notproton/plugins/t.conf",
             "[NOTPROTON_T]\nlabel = T\ntools = notproton-fex*\nrequires = hub/gone.exe\n"
             "requires = ~/hub/launcher.exe\nlaunch = Launcher = launcher.exe =\n");
    json = np_pluginlaunch_json(LAUNCHER);
    check(json && strstr(json, "\"l\":\"Launcher\""), "with the tool and one required file there, it offers");
    free(json);
    make_conf();

    printf("== the run script's tool rule ==\n");
    static const struct { const char *conf, *what; int offered; } rule[] = {
        { "compatible_with = notproton-26*\n", "compatible_with that doesn't match", 0 },
        { "compatible_with = np-native\n", "compatible_with for another tool", 0 },
        { "compatible_with = notproton-fex*\n", "compatible_with that matches", 1 },
        { "tools = fex\n", "the tool's flavor", 1 },
        { "tools = rosetta\n", "another flavor", 0 },
        { "", "naming no tool, on a FEX tool", 1 },
        { "depends = NOTPROTON_BASE\n", "inherited through depends", 0 },
    };
    for (size_t i = 0; i < sizeof rule / sizeof rule[0]; i++) {
        char conf[512];
        snprintf(conf, sizeof conf,
                 "[NOTPROTON_BASE]\nlabel = Base\ncompatible_with = notproton-26*\n"
                 "[NOTPROTON_T]\nlabel = T\n%slaunch = Launcher = launcher.exe =\n", rule[i].conf);
        put_file("Library/Application Support/notproton/plugins/t.conf", conf);
        json = np_pluginlaunch_json(LAUNCHER);
        check(json && (strstr(json, "\"l\":\"Launcher\"") != NULL) == rule[i].offered, rule[i].what);
        free(json);
    }
    tool_flavor_of = "native";
    put_file("Library/Application Support/notproton/plugins/t.conf",
             "[NOTPROTON_T]\nlabel = T\nlaunch = Launcher = launcher.exe =\n");
    json = np_pluginlaunch_json(LAUNCHER);
    check(json && strcmp(json, "[]") == 0, "naming no tool, on a tool that isn't rosetta or fex");
    free(json);
    tool_flavor_of = "fex";
    make_conf();

    printf("== a pick must be one of the shortcut's choices ==\n");
    check(!np_pluginlaunch_pick(LAUNCHER, "--game=none"), "a choice whose file is missing is refused");
    check(!np_pluginlaunch_pick(LAUNCHER, "; rm -rf ~"), "arguments no plugin declared are refused");
    check(!np_pluginlaunch_pick(GAME, "--game=g \"two words\""), "another shortcut's choice is refused");
    check(!np_pluginlaunch_pick(220240, "--game=g \"two words\""), "a Steam game can't be picked for");
    check(np_pluginlaunch_pick(LAUNCHER, ""), "an empty pick is fine");
    check(took(cmd_for("hub/launcher.exe", ""), NULL), "and adds nothing");

    printf("== the pick reaches that shortcut's next launch, once ==\n");
    check(np_pluginlaunch_pick(LAUNCHER, "--game=g \"two words\""), "the game's choice is taken");
    check(took(cmd_for("hub/games/g.exe", ""), NULL), "another shortcut's launch is left alone");
    char want[PATH_MAX * 2];
    snprintf(want, sizeof want, "A=1 NOTPROTON_T=1 '/t/.'/run waitforexitandrun \"%s/hub/launcher.exe\""
             " --game=g \"two words\" | tee /tmp/log", home);
    check(took(cmd_for("hub/launcher.exe", " | tee /tmp/log"), want),
          "they land as written right after the exe, ahead of the rest of the line");
    check(took(cmd_for("hub/launcher.exe", ""), NULL), "the next launch is plain again");

    printf("== only a row that's on for the launch adds its arguments ==\n");
    np_pluginlaunch_pick(LAUNCHER, "--game=g \"two words\"");
    lead = "A=1";
    check(took(cmd_for("hub/launcher.exe", ""), NULL), "a row that's off adds nothing");
    check(took(cmd_for("hub/launcher.exe", ""), NULL), "and the pick is used up");
    np_pluginlaunch_pick(LAUNCHER, "--game=g \"two words\"");
    lead = "NOTPROTON_T=0";
    check(took(cmd_for("hub/launcher.exe", ""), NULL), "nor does another value");
    np_pluginlaunch_pick(LAUNCHER, "--game=g \"two words\"");
    lead = "A=1";
    check(took(cmd_for("hub/launcher.exe", " NOTPROTON_T=1"), NULL), "nor the row after the game");
    np_pluginlaunch_pick(LAUNCHER, "--game=g \"two words\"");
    lead = "NOTPROTON_T='1'";
    snprintf(want, sizeof want, "NOTPROTON_T='1' '/t/.'/run waitforexitandrun \"%s/hub/launcher.exe\""
             " --game=g \"two words\"", home);
    check(took(cmd_for("hub/launcher.exe", ""), want), "a quoted value is on too");

    printf("== the shell gets a choice's backslashes doubled, as Steam's own ==\n");
    put_file("Library/Application Support/notproton/plugins/t.conf",
             "[NOTPROTON_T]\nlabel = T\nlaunch = Cfg = games/g.exe = -cfg C:\\x\\y.cfg\n");
    lead = "NOTPROTON_T=1";
    check(np_pluginlaunch_pick(LAUNCHER, "-cfg C:\\x\\y.cfg"), "a choice with backslashes is picked");
    snprintf(want, sizeof want, "NOTPROTON_T=1 '/t/.'/run waitforexitandrun \"%s/hub/launcher.exe\""
             " -cfg C:\\\\x\\\\y.cfg", home);
    check(took(cmd_for("hub/launcher.exe", ""), want), "and its backslashes are doubled");
    make_conf();
    lead = "A=1 NOTPROTON_T=1";

    printf("== the pick goes after the whole exe ==\n");
    snprintf(launcher_exe, sizeof launcher_exe, "%s/hub/launcher.exe", home);
    np_pluginlaunch_pick(LAUNCHER, "--game=g \"two words\"");
    snprintf(want, sizeof want, "A=1 NOTPROTON_T=1 '/t/.'/run waitforexitandrun \"%s/hub/launcher.exe\""
             " --game=g \"two words\"", home);
    check(took(cmd_for("hub/launcher.exe", ""), want), "an exe saved without quotes lands after the quote");
    np_pluginlaunch_pick(LAUNCHER, "--game=g \"two words\"");
    char other[PATH_MAX * 2];
    snprintf(other, sizeof other, "%s '/t/.'/run waitforexitandrun \"/elsewhere%s/hub/launcher.exe\"", lead, home);
    check(took(other, NULL), "a path that only ends the same is left alone");
    check(took(cmd_for("hub/launcher.exe.bak", ""), NULL), "so is one that only starts the same");
    snprintf(launcher_exe, sizeof launcher_exe, "\"%s/hub/launcher.exe\"", home);
    np_pluginlaunch_pick(LAUNCHER, "");

    printf("== a pick that isn't used goes away ==\n");
    np_pluginlaunch_pick(LAUNCHER, "--game=g \"two words\"");
    np_pluginlaunch_pick(LAUNCHER, "");
    check(took(cmd_for("hub/launcher.exe", ""), NULL), "picking the plain choice forgets it");
    np_pluginlaunch_pick(LAUNCHER, "--game=g \"two words\"");
    np_pluginlaunch_pick(LAUNCHER, "--game=none");
    check(took(cmd_for("hub/launcher.exe", ""), NULL), "so does a refused pick");
    np_pluginlaunch_pick(LAUNCHER, "--game=g \"two words\"");
    g_pick_at -= PICK_TTL_SECONDS + 1;
    check(took(cmd_for("hub/launcher.exe", ""), NULL), "and one that's too old");

    printf("== a button's script ==\n");
    put_file("Library/Application Support/notproton/plugins/t.conf",
             "[NOTPROTON_B]\nlabel = B\ntype = button\nbutton = Folder\nopen = hub\nbutton = Go\nrun = tools/go.sh\n"
             "[NOTPROTON_B_APPS]\nlabel = B\ntype = button\nrun = tools/go.sh\napps = 220240\n"
             "[NOTPROTON_B_ROSETTA]\nlabel = B\ntype = button\nrun = tools/go.sh\ncompatible_with = rosetta\n"
             "[NOTPROTON_B_PRESENT]\nlabel = B\ntype = button\nrun = tools/go.sh\npresent = nothing.exe\n"
             "[NOTPROTON_NOT_A_BUTTON]\nlabel = T\nrun = tools/go.sh\n");
    put_file("tools/go.sh", "#!/bin/sh\n");
    char script[PATH_MAX], go[PATH_MAX], cmd[PATH_MAX + 16];
    char target[PATH_MAX], bare[PATH_MAX];
    snprintf(go, sizeof go, "%s/tools/go.sh", home);
    check(!np_pluginlaunch_script(LAUNCHER, "NOTPROTON_B\n1", script, sizeof script, target, sizeof target),
          "a script that can't run yet is refused");
    snprintf(cmd, sizeof cmd, "chmod +x '%s'", go);
    if (system(cmd) != 0) exit(2);
    check(np_pluginlaunch_script(LAUNCHER, "NOTPROTON_B\n1", script, sizeof script, target, sizeof target)
          && strcmp(script, go) == 0 && (snprintf(bare, sizeof bare, "%s/hub/launcher.exe", home), strcmp(target, bare) == 0),
          "the second button runs its script, with the shortcut's program and no quotes");
    check(np_pluginlaunch_script(220240, "NOTPROTON_B\n1", script, sizeof script, target, sizeof target) && !*target,
          "a Steam game has no program to pass");
    check(!np_pluginlaunch_script(LAUNCHER, "NOTPROTON_B\n0", script, sizeof script, target, sizeof target),
          "the first button opens a folder, so there's nothing to run");
    check(!np_pluginlaunch_script(LAUNCHER, "NOTPROTON_B\n2", script, sizeof script, target, sizeof target),
          "there's no third button");
    check(!np_pluginlaunch_script(LAUNCHER, "NOTPROTON_B\n4", script, sizeof script, target, sizeof target)
          && !np_pluginlaunch_script(LAUNCHER, "NOTPROTON_B\n1x", script, sizeof script, target, sizeof target)
          && !np_pluginlaunch_script(LAUNCHER, "NOTPROTON_B", script, sizeof script, target, sizeof target)
          && !np_pluginlaunch_script(LAUNCHER, "\n1", script, sizeof script, target, sizeof target),
          "a request that doesn't name a row and a button is refused");
    check(!np_pluginlaunch_script(LAUNCHER, "NOTPROTON_NOT_A_BUTTON\n0", script, sizeof script, target, sizeof target),
          "only a button row runs anything");
    check(!np_pluginlaunch_script(LAUNCHER, "NOTPROTON_B_APPS\n0", script, sizeof script, target, sizeof target)
          && np_pluginlaunch_script(220240, "NOTPROTON_B_APPS\n0", script, sizeof script, target, sizeof target),
          "a row for some apps runs only for them");
    check(!np_pluginlaunch_script(LAUNCHER, "NOTPROTON_B_ROSETTA\n0", script, sizeof script, target, sizeof target),
          "nor for a tool it isn't for");
    check(!np_pluginlaunch_script(LAUNCHER, "NOTPROTON_B_PRESENT\n0", script, sizeof script, target, sizeof target),
          "nor for a shortcut without its file");
    put_file("Library/Application Support/notproton/show-all-plugins", "");
    check(np_pluginlaunch_script(LAUNCHER, "NOTPROTON_B_APPS\n0", script, sizeof script, target, sizeof target)
          && np_pluginlaunch_script(LAUNCHER, "NOTPROTON_B_PRESENT\n0", script, sizeof script, target, sizeof target)
          && !np_pluginlaunch_script(LAUNCHER, "NOTPROTON_B_ROSETTA\n0", script, sizeof script, target, sizeof target),
          "with every plugin shown, apps and present don't count, but the tool still does");

    char rm[PATH_MAX + 16];
    snprintf(rm, sizeof rm, "rm -rf '%s'", home);
    if (system(rm) != 0) fprintf(stderr, "could not remove %s\n", home);

    if (failures) {
        printf("\n%d assertion(s) failed\n", failures);
        return 1;
    }
    printf("\n==> pluginlaunch-check: all assertions hold\n");
    return 0;
}
