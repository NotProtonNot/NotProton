// Prevents games from inheriting Steam's permissions
#include <dlfcn.h>
#include <errno.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern char **environ;

typedef int (*fn_setdisclaim)(posix_spawnattr_t *attr, int disclaim);
typedef int (*fn_set_4k)(posix_spawnattr_t *attr);

// Returns only when the exec failed.
static int spawn_exec(char **cmd, fn_setdisclaim setdisclaim, fn_set_4k set_4k) {
    posix_spawnattr_t attr;
    int rc = posix_spawnattr_init(&attr);
    if (rc != 0)
        return rc;
    if ((rc = posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETEXEC)) == 0
        && (!setdisclaim || (rc = setdisclaim(&attr, 1)) == 0)
        && (!set_4k || (rc = set_4k(&attr)) == 0))
        rc = posix_spawn(NULL, cmd[0], NULL, &attr, cmd, environ);
    posix_spawnattr_destroy(&attr);
    return rc;
}

int main(int argc, char **argv) {
    // The run scripts pass DYLD_* here because dyld ignores it in the environment.
    int i = 1;
    for (; i < argc && argv[i][0] != '/'; i++) {
        if (!strchr(argv[i], '=') || putenv(argv[i]) != 0) {
            fprintf(stderr, "ownlaunch: '%s' is neither NAME=VALUE nor an absolute path\n", argv[i]);
            return 64;
        }
    }
    if (i >= argc) {
        fprintf(stderr, "usage: ownlaunch [NAME=VALUE ...] /path/to/game [args ...]\n");
        return 64;
    }
    char **cmd = argv + i;

    // CrossArch overflows its stack with 16K pages. Wine starts child processes with 4K.
    fn_set_4k set_4k = NULL;
    const char *want_4k = getenv("NOTPROTON_4K_PAGES");
    if (want_4k && strcmp(want_4k, "1") == 0) {
        set_4k = (fn_set_4k)dlsym(RTLD_DEFAULT, "posix_spawnattr_set_4k_page_size_np");
        if (!set_4k)
            fprintf(stderr, "ownlaunch: this macOS cannot start %s with 4K pages\n", cmd[0]);
    }
    unsetenv("NOTPROTON_4K_PAGES");

    // Set for helpers and the Game Mode launcher and not games
    const char *keep = getenv("NOTPROTON_NO_DISCLAIM");
    int disclaim = !(keep && strcmp(keep, "1") == 0);
    unsetenv("NOTPROTON_NO_DISCLAIM");

    fn_setdisclaim setdisclaim =
        disclaim ? (fn_setdisclaim)dlsym(RTLD_DEFAULT, "responsibility_spawnattrs_setdisclaim") : NULL;
    if (setdisclaim || set_4k) {
        int rc = spawn_exec(cmd, setdisclaim, set_4k);
        if (setdisclaim && set_4k) {
            fprintf(stderr, "ownlaunch: %s did not start on its own (%s), starting it with 4K pages only\n",
                    cmd[0], strerror(rc));
            rc = spawn_exec(cmd, NULL, set_4k);
        }
        fprintf(stderr, "ownlaunch: %s did not start %s(%s), starting it as before\n", cmd[0],
                set_4k ? "with 4K pages " : "on its own ", strerror(rc));
    }
    execv(cmd[0], cmd);
    fprintf(stderr, "ownlaunch: cannot run %s: %s\n", cmd[0], strerror(errno));
    return 127;
}
