// The desktop for the desk package: the bell and the single instance on Linux and Mac, and the browser on Linux.
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#ifdef __linux__
#include <malloc.h>
#include <sys/eventfd.h>
#endif

extern char **environ;

#ifdef __linux__
int bd_wake_new(void) { return eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC); }
void bd_wake_ring(int fd) { uint64_t one = 1; while (write(fd, &one, 8) < 0 && errno == EINTR) {} }
void bd_wake_clear(int fd) { uint64_t n; while (read(fd, &n, 8) < 0 && errno == EINTR) {} }
#else
static bool alone(int fd) { return fcntl(fd, F_SETFD, FD_CLOEXEC) == 0 && fcntl(fd, F_SETFL, O_NONBLOCK) == 0; }

// A pipe: the bell is the end that is read, and this is the other one of each.
static _Atomic int mouths[1024];
int bd_wake_new(void) {
    int ends[2];
    if (pipe(ends) != 0) return -1;
    if (ends[0] < 1024 && alone(ends[0]) && alone(ends[1])) { mouths[ends[0]] = ends[1]; return ends[0]; }
    close(ends[0]), close(ends[1]);
    return -1;
}
void bd_wake_ring(int fd) { if (fd >= 0) while (write(mouths[fd], "!", 1) < 0 && errno == EINTR) {} }
void bd_wake_clear(int fd) { char all[64]; for (ssize_t n; (n = read(fd, all, sizeof all)) > 0 || (n < 0 && errno == EINTR);) {} }
#endif
// Sleeps until fd rings, `also` (-1 for none) is readable or ms pass (-1 for ever), and clears fd.
void bd_wake_wait(int fd, int also, int ms) {
    struct pollfd on[] = { { .fd = fd, .events = POLLIN }, { .fd = also, .events = POLLIN } };
    // Without a bell it has to look by itself.
    poll(on, 2, fd < 0 ? 20 : ms);
    if (fd >= 0) bd_wake_clear(fd);
}

static int leave_fd = -1;
static void on_leave(int sig) {
    (void)sig;
    int was = errno;
    bd_wake_ring(leave_fd);
    errno = was;
}

// An fd that turns readable when the system asks the program to end, so that it can save first. A second SIGTERM
// or SIGINT ends it, should it be stuck; a closing terminal sends SIGHUP twice, so that one never does.
int bd_leave_new(void) {
    leave_fd = bd_wake_new();
    if (leave_fd < 0) return -1;
    for (size_t i = 0; i < 3; i++) {
        int sig = (int[]){ SIGTERM, SIGINT, SIGHUP }[i];
        struct sigaction act, was;
        // One that whoever started us ignores, as nohup does, stays ignored.
        if (sigaction(sig, NULL, &was) != 0 || was.sa_handler == SIG_IGN) continue;
        act = (struct sigaction){ .sa_handler = on_leave, .sa_flags = SA_RESTART | (sig == SIGHUP ? 0 : SA_RESETHAND) };
        sigaction(sig, &act, NULL);
    }
    return leave_fd;
}
bool bd_leave_asked(int fd) { uint64_t n; return read(fd, &n, sizeof n) > 0; }

static bool text(char *out, size_t cap, const uint8_t *s, size_t n) {
    if (n >= cap || (n && memchr(s, 0, n))) return false;
    if (n) memcpy(out, s, n);
    out[n] = 0;
    return true;
}

void bd_errors_to(const uint8_t *path, size_t n) {
    char p[4096];
    if (isatty(2) || !text(p, sizeof p, path, n)) return;
    int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC | O_APPEND | O_CLOEXEC, 0600);
    if (fd < 0) return;
    dup2(fd, 2);
    close(fd);
}

#ifdef __linux__ // the Mac's are in desk_mac.m
#define EGL_DRIVERS "__EGL_VENDOR_LIBRARY_FILENAMES"
static bool no_egl;

// To call first, with no other thread yet. The graphics library starts OpenGL beside Vulkan, which is the only one
// the window uses: without drivers for it, 20 MB and seven threads less. And the threads share the memory they free.
void bd_lean(void) {
    mallopt(M_ARENA_MAX, 2);
    no_egl = !getenv(EGL_DRIVERS) && setenv(EGL_DRIVERS, "/nonexistent", 0) == 0;
}

static char *wayland; // "WAYLAND_DISPLAY=...", once hidden from the window

// To call first too. On Wayland, GNOME leaves the title bar to each program and Blood draws none: the window would
// have no buttons, nor a place to drag it from. GNOME does frame X11 windows, so there the window is one.
void bd_framed(void) {
    const char *desktop = getenv("XDG_CURRENT_DESKTOP"), *x = getenv("DISPLAY"), *w = getenv("WAYLAND_DISPLAY");
    if (!desktop || !strstr(desktop, "GNOME") || !x || !*x || !w || !*w) return;
    if (asprintf(&wayland, "WAYLAND_DISPLAY=%s", w) < 0) { wayland = NULL; return; }
    unsetenv("WAYLAND_DISPLAY");
}

// Runs "program arg" in a session of its own, so that it outlives us and leaves no zombie. 0 on success.
int32_t bd_spawn(const uint8_t *program, size_t program_n, const uint8_t *arg, size_t arg_n) {
    char p[4096], a[4096];
    if (!text(p, sizeof p, program, program_n) || !text(a, sizeof a, arg, arg_n)) return -1;
    posix_spawn_file_actions_t files;
    posix_spawnattr_t attr;
    posix_spawn_file_actions_init(&files);
    for (int fd = 0; fd < 3; fd++) posix_spawn_file_actions_addopen(&files, fd, "/dev/null", O_RDWR, 0);
    posix_spawnattr_init(&attr);
    posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSID);
    // The browser does want OpenGL, and Wayland.
    size_t n = 0, kept = 0;
    while (environ[n]) n++;
    char *env[n + 2];
    for (size_t i = 0; i < n; i++)
        if (!no_egl || strncmp(environ[i], EGL_DRIVERS "=", sizeof EGL_DRIVERS)) env[kept++] = environ[i];
    if (wayland) env[kept++] = wayland;
    env[kept] = NULL;
    pid_t child = fork();
    if (child == 0) {
        pid_t grandchild;
        _exit(posix_spawnp(&grandchild, p, &files, &attr, (char *[]){ p, a, NULL }, env) ? 1 : 0);
    }
    int status = -1;
    while (child > 0 && waitpid(child, &status, 0) < 0 && errno == EINTR) {}
    posix_spawn_file_actions_destroy(&files);
    posix_spawnattr_destroy(&attr);
    return child > 0 && status == 0 ? 0 : -1;
}

// Here secret-tool and xdg-mime do this, called from desk.blood and link.blood.
int64_t bd_key_load(const uint8_t *app, size_t app_n, uint8_t *out, size_t cap) { (void)app, (void)app_n, (void)out, (void)cap; return -1; }
int32_t bd_key_save(const uint8_t *app, size_t app_n, const uint8_t *secret, size_t n) { (void)app, (void)app_n, (void)secret, (void)n; return -1; }
int32_t bd_key_forget(const uint8_t *app, size_t app_n) { (void)app, (void)app_n; return -1; }
int32_t bd_link_take(void) { return -1; }
int32_t bd_link_back(void) { return -1; }
#endif

#define MESSAGE 4096

#ifdef __linux__
static bool same_user(int fd) {
    struct ucred who;
    socklen_t n = sizeof who;
    return getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &who, &n) == 0 && who.uid == getuid();
}
static int line(bool waits) { return socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | (waits ? 0 : SOCK_NONBLOCK), 0); }
#else
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
static bool same_user(int fd) {
    uid_t who;
    gid_t group;
    return getpeereid(fd, &who, &group) == 0 && who == getuid();
}
static int line(bool waits) {
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    // Without the last one, a first instance that closes early would end this one.
    if (fcntl(fd, F_SETFD, FD_CLOEXEC) == 0 && (waits || fcntl(fd, F_SETFL, O_NONBLOCK) == 0)
        && setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &(int){ 1 }, sizeof(int)) == 0) return fd;
    close(fd);
    return -1;
}
#endif

// Gives the message to the one that listens there. 0, 1 if nobody does, or -1.
static int hand(const struct sockaddr_un *to, const void *message, size_t n) {
    int fd = line(true);
    if (fd < 0) return -1;
    int e = connect(fd, (const struct sockaddr *)to, sizeof *to) != 0 ? 1 : same_user(fd) && send(fd, message, n, MSG_NOSIGNAL) == (ssize_t)n ? 0 : -1;
    close(fd);
    return e;
}

#ifndef __linux__
// The Mac tells an address to the one that runs, and not in the arguments of another: it goes the same way from here.
static struct sockaddr_un here;
void bd_hand(const char *message, size_t n) { if (here.sun_path[0] && n <= MESSAGE) hand(&here, message, n); }
#endif

// The first instance holds a lock on <path>.lock and listens on <path>. Returns the listening socket
// for it, -2 once the message has been handed to the one that already runs, or -1 on failure.
int32_t bd_single_open(const uint8_t *path, size_t path_n, const uint8_t *message, size_t message_n, int32_t *lock_out) {
    struct sockaddr_un to = { .sun_family = AF_UNIX };
    char lock_path[sizeof to.sun_path + 8];
    if (message_n > MESSAGE || !text(to.sun_path, sizeof to.sun_path, path, path_n)) return -1;
    memcpy(lock_path, to.sun_path, path_n);
    memcpy(lock_path + path_n, ".lock", 6);
    int lock = open(lock_path, O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (lock < 0) return -1;
    if (flock(lock, LOCK_EX | LOCK_NB) == 0) {
        unlink(to.sun_path); // left by one that crashed
        int fd = line(false);
        if (fd >= 0 && bind(fd, (struct sockaddr *)&to, sizeof to) == 0 && chmod(to.sun_path, 0600) == 0 && listen(fd, 8) == 0) {
#ifndef __linux__
            here = to;
#endif
            *lock_out = lock;
            return fd;
        }
        if (fd >= 0) close(fd);
        close(lock);
        return -1;
    }
    close(lock);
    for (int tries = 0; tries < 40; tries++) { // the first one may not listen yet
        int e = hand(&to, message, message_n);
        if (e <= 0) return e ? -1 : -2;
        nanosleep(&(struct timespec){ .tv_nsec = 50000000 }, NULL);
    }
    return -1;
}

// The next message from another instance: its length, or -1 when none waits. out holds MESSAGE + 1.
int64_t bd_single_next(int32_t listener, uint8_t *out, size_t cap) {
    for (;;) {
#ifdef __linux__
        int fd = accept4(listener, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
        if (fd < 0) return -1;
#else
        int fd = accept(listener, NULL, NULL);
        if (fd < 0) return -1;
        if (!alone(fd)) { close(fd); continue; }
#endif
        size_t n = 0;
        bool whole = false;
        struct timespec start, now;
        clock_gettime(CLOCK_MONOTONIC, &start);
        while (same_user(fd) && n < cap) {
            ssize_t got = read(fd, out + n, cap - n);
            if (got == 0) { whole = true; break; }
            if (got > 0) { n += (size_t)got; continue; }
            if (errno != EAGAIN) break;
            clock_gettime(CLOCK_MONOTONIC, &now);
            // Half a second in all: the window's loop is waiting.
            long left = 500 - (now.tv_sec - start.tv_sec) * 1000 - (now.tv_nsec - start.tv_nsec) / 1000000;
            if (left <= 0 || poll(&(struct pollfd){ .fd = fd, .events = POLLIN }, 1, (int)left) <= 0) break;
        }
        close(fd);
        if (whole && n <= MESSAGE) return (int64_t)n;
    }
}

void bd_single_close(int32_t listener, int32_t lock, const uint8_t *path, size_t path_n) {
    char p[sizeof ((struct sockaddr_un *)0)->sun_path];
    close(listener);
    if (text(p, sizeof p, path, path_n)) unlink(p);
    close(lock);
}
