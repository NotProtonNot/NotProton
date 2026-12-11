#include <dlfcn.h>
#include <libproc.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#ifdef OWNLAUNCH_INSERT
__attribute__((constructor)) static void record(void) {
    const char *seen = getenv("OWNLAUNCH_INSERTED");
    char chain[512];
    snprintf(chain, sizeof chain, "%s%s%s", seen ? seen : "", seen ? ":" : "", getprogname());
    setenv("OWNLAUNCH_INSERTED", chain, 1);
}
#else

extern char **environ;

typedef int (*fn_responsible)(pid_t, int32_t *, uint64_t *, size_t *, char *);

// Comparing pids passes even without disclaim.
static int owns_itself(pid_t pid) {
    fn_responsible responsible_for =
        (fn_responsible)dlsym(RTLD_DEFAULT, "responsibility_get_responsible_for_pid");
    char own[PROC_PIDPATHINFO_MAXSIZE], resp[PROC_PIDPATHINFO_MAXSIZE] = "";
    int32_t rpid = 0;
    uint64_t unique = 0;
    size_t len = sizeof resp;
    if (!responsible_for || proc_pidpath(pid, own, sizeof own) <= 0
        || responsible_for(pid, &rpid, &unique, &len, resp) != 0)
        return -1;
    return strcmp(own, resp) == 0;
}

static int failures;

static void check(int ok, const char *what) {
    printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok)
        failures++;
}

typedef struct {
    pid_t spawned;
    int status;
    char out[1024];
} run_t;

static run_t run(char *const argv[], char *const envp[]) {
    run_t r = { 0, -1, "" };
    int fds[2];
    if (pipe(fds) != 0)
        return r;
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, fds[1], STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&fa, fds[1], STDERR_FILENO);
    posix_spawn_file_actions_addclose(&fa, fds[0]);
    if (posix_spawn(&r.spawned, argv[0], &fa, NULL, argv, envp) == 0) {
        close(fds[1]);
        size_t got = 0;
        ssize_t n;
        while (got < sizeof r.out - 1 && (n = read(fds[0], r.out + got, sizeof r.out - 1 - got)) > 0)
            got += (size_t)n;
        r.out[got] = '\0';
        waitpid(r.spawned, &r.status, 0);
    } else {
        close(fds[1]);
    }
    close(fds[0]);
    posix_spawn_file_actions_destroy(&fa);
    return r;
}

static int has_line(const run_t *r, const char *line) {
    size_t n = strlen(line);
    for (const char *p = r->out; (p = strstr(p, line)); p += n)
        if ((p == r->out || p[-1] == '\n') && (p[n] == '\n' || p[n] == '\0'))
            return 1;
    return 0;
}

int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "--report") == 0) {
        const char *foo = getenv("OWNLAUNCH_FOO"), *seen = getenv("OWNLAUNCH_INSERTED");
        printf("pid=%d\nfoo=%s\ninserted=%s\nowns=%d\npage=%d\nflag=%s\n", getpid(), foo ? foo : "",
               seen ? seen : "", owns_itself(getpid()), getpagesize(),
               getenv("NOTPROTON_4K_PAGES") ? "left" : "gone");
        return 0;
    }
    if (argc < 3) {
        fprintf(stderr, "usage: %s /path/to/ownlaunch /path/to/insert.dylib\n", argv[0]);
        return 2;
    }
    char *helper = argv[1], *insert = argv[2], self[PROC_PIDPATHINFO_MAXSIZE];
    if (proc_pidpath(getpid(), self, sizeof self) <= 0)
        return 2;

    char insert_pair[1100], pid_line[32];
    snprintf(insert_pair, sizeof insert_pair, "DYLD_INSERT_LIBRARIES=%s", insert);
    // Without this the launcher check passes even when ownlaunch isn't hardened.
    char *envp[] = { insert_pair, NULL };

    puts("== the game gets the arguments' environment, the launcher none of it ==");
    char *full[] = { helper, (char *)"OWNLAUNCH_FOO=bar", insert_pair, self, (char *)"--report", NULL };
    run_t r = run(full, envp);
    snprintf(pid_line, sizeof pid_line, "pid=%d", r.spawned);
    check(WIFEXITED(r.status) && WEXITSTATUS(r.status) == 0, "it runs");
    check(has_line(&r, pid_line), "the game keeps the launcher's pid");
    check(has_line(&r, "foo=bar"), "NAME=VALUE reaches the game");
    char hardened[PROC_PIDPATHINFO_MAXSIZE + 16];
    snprintf(hardened, sizeof hardened, "%s-hardened", self);
    char *control[] = { hardened, (char *)"--report", NULL };
    run_t c = run(control, envp);
    if (!has_line(&c, "inserted=")) {
        printf("  skip  dyld loads DYLD_* into hardened binaries here, so ownlaunch gets the insert too\n");
        check(strstr(r.out, "ownlaunch-check\n") != NULL, "the insert loads into the game");
    } else if (!has_line(&r, "inserted=ownlaunch-check")) {
        const char *got = strstr(r.out, "inserted=");
        printf("  got   %.*s\n", got ? (int)strcspn(got, "\n") : 4, got ? got : "none");
        check(0, "the insert loads into the game and not the launcher");
    } else {
        check(1, "the insert loads into the game and not the launcher");
    }

    puts("== a game asked to have 4K pages gets them ==");
    check(has_line(&r, "page=16384"), "without asking, the page size stays 16K");
    if (!dlsym(RTLD_DEFAULT, "posix_spawnattr_set_4k_page_size_np")) {
        printf("  skip  this macOS cannot start a process with 4K pages\n");
    } else {
        // The kernel may kill an unentitled 4K process, run it, or refuse the request.
        char *small[] = { helper, (char *)"NOTPROTON_4K_PAGES=1", self, (char *)"--report", NULL };
        run_t k = run(small, envp);
        int killed = WIFSIGNALED(k.status) && WTERMSIG(k.status) == SIGKILL && !strstr(k.out, "page=");
        int small_pages = has_line(&k, "page=4096") && has_line(&k, "flag=gone");
        int refused = strstr(k.out, "did not start with 4K pages") && has_line(&k, "page=16384") &&
                      has_line(&k, "flag=gone");
        check(killed || small_pages || refused, "asking for 4K pages reaches posix_spawn");
        char *other[] = { helper, (char *)"NOTPROTON_4K_PAGES=0", self, (char *)"--report", NULL };
        k = run(other, envp);
        check(has_line(&k, "page=16384") && has_line(&k, "flag=gone"), "any value but 1 keeps 16K");
    }

    puts("== bad arguments are refused ==");
    char *relative[] = { helper, (char *)"bin/game", NULL };
    r = run(relative, envp);
    check(WIFEXITED(r.status) && WEXITSTATUS(r.status) == 64, "a relative path");
    char *none[] = { helper, (char *)"OWNLAUNCH_FOO=bar", NULL };
    r = run(none, envp);
    check(WIFEXITED(r.status) && WEXITSTATUS(r.status) == 64, "no game at all");

    puts("== the game answers for its own permissions ==");
    char *plain[] = { self, (char *)"--report", NULL };
    if (!has_line((r = run(plain, envp), &r), "owns=0")) {
        printf("  skip  children started from here answer for themselves anyway\n");
    } else {
        r = run(full, envp);
        check(has_line(&r, "owns=1"), "through ownlaunch, it does");
    }

    if (failures) {
        printf("==> ownlaunch-check: %d check(s) failed\n", failures);
        return 1;
    }
    puts("==> ownlaunch-check: games start in place, on their own, with their environment and page size");
    return 0;
}
#endif
