// The Wine process with the game window owns the Dock tile, key window and menus.
// Other Wine apps in this launch stay LSUIElement agents.
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

enum { HIDDEN = 0, LAUNCHER = 1, GAME = 2, PROMOTE = '+', DEMOTE = '-' };

static bool session_address(struct sockaddr_un *addr)
{
    const char *dir = getenv("NOTPROTON_GAME_SESSION");
    struct stat st;
    if (!dir || dir[0] != '/' || lstat(dir, &st) || !S_ISDIR(st.st_mode)
        || st.st_uid != geteuid() || (st.st_mode & 077)) return false;

    *addr = (struct sockaddr_un){.sun_family = AF_UNIX};
    int n = snprintf(addr->sun_path, sizeof addr->sun_path, "%s/dock", dir);
    if (n <= 0 || (size_t)n >= sizeof addr->sun_path) return false;
    addr->sun_len = SUN_LEN(addr);
    return true;
}

static int session_socket(void)
{
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd >= 0) {
        fcntl(fd, F_SETFD, FD_CLOEXEC);
        setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &(int){1}, sizeof(int));
    }
    return fd;
}

static bool send_byte(int fd, unsigned char byte)
{
    ssize_t n;
    do n = send(fd, &byte, 1, MSG_DONTWAIT); while (n < 0 && errno == EINTR);
    return n == 1;
}

#ifdef NP_GAME_WATCH

#include <signal.h>
#include <spawn.h>
#include <sys/event.h>
#include <sys/wait.h>

extern char **environ;

struct client {
    struct client *next;
    pid_t pid;
    int fd, priority;
    bool retiring;
};

static struct client *clients, *owner;

static int observe(int queue, int filter, int id, unsigned flags, struct client *client)
{
    struct kevent ev;
    EV_SET(&ev, id, filter, EV_ADD, flags, 0, client);
    return kevent(queue, &ev, 1, NULL, 0, NULL);
}

static void accept_client(int queue, int listener)
{
    int fd = accept(listener, NULL, NULL);
    if (fd < 0) return;
    pid_t pid;
    socklen_t len = sizeof pid;
    uid_t uid;
    gid_t gid;
    if (getpeereid(fd, &uid, &gid) || uid != geteuid()
        || getsockopt(fd, SOL_LOCAL, LOCAL_PEERPID, &pid, &len) || pid <= 0) goto fail;
    for (struct client *p = clients; p; p = p->next)
        if (p->pid == pid) goto fail;
    struct client *p = calloc(1, sizeof *p);
    if (!p) goto fail;
    p->fd = fd;
    p->pid = pid;
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &(int){1}, sizeof(int));
    if (observe(queue, EVFILT_READ, fd, 0, p)) {
        free(p);
        goto fail;
    }
    p->next = clients;
    clients = p;
    return;
fail:
    close(fd);
}

static void elect_owner(void)
{
    // Keep an existing tie. A render window takes precedence over its launcher.
    struct client *best = owner && owner->priority != HIDDEN ? owner : NULL;
    for (struct client *p = clients; p; p = p->next)
        if (p->priority > (best ? best->priority : HIDDEN)) best = p;
    if (best == owner) return;
    if (owner) {
        // Wait for the old app to become an accessory before promoting the new one.
        if (!owner->retiring)
            owner->retiring = send_byte(owner->fd, DEMOTE);
    } else if (best && send_byte(best->fd, PROMOTE)) {
        owner = best;
    }
}

static bool read_client(struct client *p)
{
    unsigned char cmd;
    for (;;) {
        ssize_t n = recv(p->fd, &cmd, 1, MSG_DONTWAIT);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && errno == EAGAIN) return true;
        if (n <= 0) return false;
        if (cmd <= GAME) p->priority = cmd;
        if (p == owner && cmd == DEMOTE && p->retiring) {
            owner = NULL;
            p->retiring = false;
        }
    }
}

static void release_client(struct client *p)
{
    struct client **link = &clients;
    while (*link != p) link = &(*link)->next;
    *link = p->next;
    if (p == owner) owner = NULL;
    close(p->fd);
    free(p);
}

static int child_result(pid_t child)
{
    int status;
    while (waitpid(child, &status, 0) < 0)
        if (errno != EINTR) return 1;
    return WIFSIGNALED(status) ? 128 + WTERMSIG(status) : WEXITSTATUS(status);
}

static void signal_wake(int signal_number) { (void)signal_number; }

static int supervise(int queue, int listener, pid_t child)
{
    // Only the child we spawned is ever signalled. compat_run.sh owns prefix cleanup.
    if (observe(queue, EVFILT_PROC, child, NOTE_EXIT, NULL)) return child_result(child);
    int signals[] = {SIGHUP, SIGINT, SIGTERM};
    for (size_t i = 0; i < sizeof signals / sizeof *signals; ++i)
        if (!observe(queue, EVFILT_SIGNAL, signals[i], 0, NULL))
            signal(signals[i], signal_wake);

    for (;;) {
        struct kevent ev;
        if (kevent(queue, NULL, 0, &ev, 1, NULL) < 0) {
            if (errno == EINTR) continue;
            return child_result(child);
        }
        struct client *p = ev.udata;
        if (ev.filter == EVFILT_SIGNAL) {
            kill(child, (int)ev.ident);
            return 128 + (int)ev.ident;
        }
        if (ev.filter == EVFILT_PROC) return child_result(child);
        if (!p) accept_client(queue, listener);
        else if (!read_client(p)) release_client(p);
        elect_owner();
    }
}

int main(int argc, char **argv)
{
    if (argc < 2 || argv[1][0] != '/') return 64;

    struct sockaddr_un addr;
    int listener = -1, queue = -1;
    if (!session_address(&addr) || (listener = session_socket()) < 0
        || bind(listener, (const struct sockaddr *)&addr, addr.sun_len)) goto fallback;
    if (listen(listener, 12) || fcntl(listener, F_SETFL, O_NONBLOCK) || (queue = kqueue()) < 0
        || fcntl(queue, F_SETFD, FD_CLOEXEC) || observe(queue, EVFILT_READ, listener, 0, NULL)) {
        unlink(addr.sun_path);
        goto fallback;
    }

    pid_t child;
    int error = posix_spawn(&child, argv[1], NULL, NULL, argv + 1, environ);
    if (error) fprintf(stderr, "game-watch: %s: %s\n", argv[1], strerror(error));
    int result = error ? 127 : supervise(queue, listener, child);
    unlink(addr.sun_path);
    close(queue);
    close(listener);
    while (clients) release_client(clients);
    return result;

fallback:
    fprintf(stderr, "game-watch: no private session socket, using Wine's Dock behavior\n");
    if (queue >= 0) close(queue);
    if (listener >= 0) close(listener);
    unsetenv("NOTPROTON_GAME_SESSION");
    execv(argv[1], argv + 1);
    return 127;
}

#else

#import "session.h"
#import "swizzle.h"

static struct sockaddr_un address;
static void (*wine_foreground)(id, SEL, BOOL);
static void (*wine_icon)(id, SEL, NSImage *);
static void (*wine_snapshot)(id, SEL, NSWindow *, BOOL);
static BOOL (*wine_policy)(id, SEL, NSApplicationActivationPolicy);
static NSImage *game_icon;
static __weak NSWindow *game_window;
static NSMapTable<NSWindow *, NSNumber *> *windows;
static dispatch_source_t events;
static int channel = -1, priority = HIDDEN;
static BOOL regular, standalone, notify_pending;

static void notify_ready(void)
{
    if (notify_pending || !game_window || !regular) return;
    notify_pending = YES;
    dispatch_async(dispatch_get_main_queue(), ^{
        notify_pending = NO;
        NSWindow *window = game_window;
        if (!window || !regular) return;
        if (window.visible && !window.miniaturized && !NSApp.hidden && !NSApp.modalWindow) {
            if (!window.keyWindow && window.canBecomeKeyWindow) [window makeKeyWindow];
            if (!NSApp.active) [NSApp activate];
        }
    });
}

static void apply_owner(BOOL promote)
{
    if (promote) {
        if (regular) return;
        regular = YES;
        if (!game_icon) {
            NSURL *url = [NSBundle.mainBundle URLForResource:@"game" withExtension:@"icns"];
            if (url) game_icon = [[NSImage alloc] initWithContentsOfURL:url];
        }
        // Let Wine install its localized application, Edit and Window menus first.
        if ([NSApp.delegate isKindOfClass:objc_getClass("WineApplicationController")])
            wine_foreground(NSApp.delegate, sel_registerName("transformProcessToForeground:"), game_window.visible);
        if (NSApp.activationPolicy != NSApplicationActivationPolicyRegular)
            [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        if (game_icon) {
            NSApp.dockTile.contentView = nil;
            NSApp.applicationIconImage = game_icon;
        }
        notify_ready();
    } else {
        if (NSApp.activationPolicy == NSApplicationActivationPolicyRegular
            && ![NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory]) return;
        regular = NO;
        send_byte(channel, DEMOTE);
    }
}

static bool connect_watch(void)
{
    int fd = session_socket();
    if (fd < 0) return false;
    if (connect(fd, (const struct sockaddr *)&address, address.sun_len)) {
        close(fd);
        return false;
    }
    channel = fd;
    events = dispatch_source_create(DISPATCH_SOURCE_TYPE_READ, fd, 0, dispatch_get_main_queue());
    dispatch_source_set_event_handler(events, ^{
        unsigned char cmd;
        ssize_t n = recv(fd, &cmd, 1, MSG_DONTWAIT);
        if (n == 1) {
            if (cmd == PROMOTE || cmd == DEMOTE) apply_owner(cmd == PROMOTE);
        } else if (n == 0 || (errno != EAGAIN && errno != EINTR)) {
            dispatch_source_cancel(events);
            channel = -1;
            // The watcher unlinks the socket before cleaning up its clients. Do not
            // briefly promote a closing helper when the whole launch is ending.
            standalone = YES;
            if (game_window && !access(address.sun_path, F_OK)) apply_owner(YES);
        }
    });
    dispatch_source_set_cancel_handler(events, ^{ close(fd); });
    dispatch_resume(events);
    return true;
}

static void select_window(void)
{
    NSWindow *best = game_window;
    NSInteger rank = best ? [windows objectForKey:best].integerValue : HIDDEN;
    if (!rank) best = nil;
    for (NSWindow *window in windows) {
        NSInteger value = [windows objectForKey:window].integerValue;
        if (value > rank || (value == rank && window.keyWindow)) {
            best = window;
            rank = value;
        }
    }
    if (game_window != best) {
        game_window = best;
        notify_ready();
    }
    if (standalone) {
        if (game_window && !access(address.sun_path, F_OK)) apply_owner(YES);
        return;
    }
    if (rank == priority) return;
    priority = (int)rank;
    if (channel < 0 && !connect_watch()) {
        // A missing watcher must not leave the game permanently without menus.
        standalone = YES;
        if (game_window) apply_owner(YES);
    } else if (!send_byte(channel, (unsigned char)rank)) {
        standalone = YES;
        if (game_window && !access(address.sun_path, F_OK)) apply_owner(YES);
    }
}

void np_session_present(NSWindow *window, BOOL game)
{
    if (!wine_foreground || !window) return;
    if (!windows) windows = NSMapTable.weakToStrongObjectsMapTable;
    [windows setObject:@(game ? GAME : LAUNCHER) forKey:window];
    select_window();
}

void np_session_dismiss(NSWindow *window)
{
    if (!windows || !window) return;
    [windows removeObjectForKey:window];
    select_window();
}

static void foreground(id self, SEL cmd, BOOL activate)
{
    if (regular) wine_foreground(self, cmd, activate);
}

static void set_icon(id self, SEL cmd, NSImage *image)
{
    wine_icon(self, cmd, game_icon ?: image);
}

static void snapshot(id self, SEL cmd, NSWindow *window, BOOL force)
{
    if (!game_icon) wine_snapshot(self, cmd, window, force);
}

// Some Wine versions also ask AppKit to promote helpers directly.
static BOOL set_policy(id self, SEL cmd, NSApplicationActivationPolicy policy)
{
    if (!regular && policy == NSApplicationActivationPolicyRegular)
        policy = NSApplicationActivationPolicyAccessory;
    return wine_policy(self, cmd, policy);
}

BOOL np_session_install(void)
{
    if (wine_foreground || !session_address(&address)) return NO;
    struct stat st;
    if (lstat(address.sun_path, &st) || !S_ISSOCK(st.st_mode) || st.st_uid != geteuid()) return NO;
    Class app = objc_getClass("WineApplication");
    Class controller = objc_getClass("WineApplicationController");
    if (!app || !controller) return NO;
    wine_foreground = (void *)np_replace(controller, sel_registerName("transformProcessToForeground:"), (IMP)foreground);
    if (!wine_foreground) return NO;
    wine_icon = (void *)np_replace(app, @selector(setApplicationIconImage:), (IMP)set_icon);
    wine_snapshot = (void *)np_replace(objc_getClass("WineWindow"), sel_registerName("grabDockIconSnapshotFromWindow:force:"), (IMP)snapshot);
    wine_policy = (void *)np_replace(app, @selector(setActivationPolicy:), (IMP)set_policy);
    return YES;
}
#endif
