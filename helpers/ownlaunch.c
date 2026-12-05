// Execs the game with responsibility_spawnattrs_setdisclaim so that the game does not inherit Steam's TCC permissions
#include <dlfcn.h>
#include <errno.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern char **environ;

typedef int (*fn_setdisclaim)(posix_spawnattr_t *attr, int disclaim);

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

    fn_setdisclaim setdisclaim = (fn_setdisclaim)dlsym(RTLD_DEFAULT, "responsibility_spawnattrs_setdisclaim");
    posix_spawnattr_t attr;
    if (setdisclaim && posix_spawnattr_init(&attr) == 0) {
        if (posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETEXEC) == 0 && setdisclaim(&attr, 1) == 0) {
            int rc = posix_spawn(NULL, cmd[0], NULL, &attr, cmd, environ);
            fprintf(stderr, "ownlaunch: %s did not start on its own (%s), starting it as before\n",
                    cmd[0], strerror(rc));
        }
        posix_spawnattr_destroy(&attr);
    }
    execv(cmd[0], cmd);
    fprintf(stderr, "ownlaunch: cannot run %s: %s\n", cmd[0], strerror(errno));
    return 127;
}
