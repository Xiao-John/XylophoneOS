// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Included after process_exec.h. Both systems run the same glibc spawn helper.
#include <spawn.h>

static int no_spawn_children(void) {
    return collect(-1, NULL, WNOHANG) == -1 && errno == ECHILD;
}

static int spawn_basic(void) {
    char *args[] = {"other", NULL}, *empty[] = {NULL};
    pid_t child = -1;
    int status;
    if (posix_spawn(&child, "/bin/true", NULL, NULL, args, empty) ||
        child <= 0 || collect(child, &status, 0) != child || !exited(status, 0)) return 101;
    char *next[] = {"other", "exit_127", NULL};
    pid_t second = -1;
    if (posix_spawn(&second, exec_program, NULL, NULL, next, empty) ||
        second <= 0 || second == child || collect(second, &status, 0) != second ||
        !exited(status, 127) || !no_spawn_children()) return 102;
    return !mark("MWH_PROCESS_SPAWN_PASS\n");
}

static int spawned_actions(int argc, char **argv, char **envp) {
    if (argc != 6 || strcmp(argv[0], "file-action") || !envp[0] || envp[1] ||
        strcmp(envp[0], "SPAWN_TEST=one two") || getppid() != exec_number(argv[2]) ||
        getpid() != syscall(nr_gettid) || private_value != 23 || local_value != 17) return 103;
    int counter = exec_number(argv[3]), input = exec_number(argv[4]), output = exec_number(argv[5]);
    struct sigaction action;
    sigset_t mask;
    if (sigprocmask(SIG_SETMASK, NULL, &mask) || sigismember(&mask, SIGUSR1) != 1 ||
        sigismember(&mask, SIGTERM) || sigaction(SIGUSR2, NULL, &action) || action.sa_handler != SIG_DFL)
        return 104;
    if (fcntl(input, F_GETFD) != -1 || errno != EBADF ||
        fcntl(output, F_GETFD) != -1 || errno != EBADF || fcntl(counter, F_GETFD) ||
        fcntl(11, F_GETFD) || fcntl(12, F_GETFD)) return 105;
    uint64_t value;
    unsigned char magic[4];
    if (read(counter, &value, sizeof(value)) != sizeof(value) || value != 19 ||
        read(11, magic, 4) != 4 || memcmp(magic, "\177ELF", 4) || write(12, magic, 4) != 4 ||
        close(11) || close(12) || close(counter)) return 106;
    return 37;
}

static int spawn_actions(void) {
    int fds[2], status;
    int counter = eventfd(19, EFD_CLOEXEC | EFD_NONBLOCK);
    if (counter < 0 || pipe(fds) || counter >= 11 || fds[0] >= 11 || fds[1] >= 11) return 107;
    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attr;
    struct sigaction ignored = {.sa_handler = SIG_IGN}, previous, after;
    sigset_t mask, defaults, parent, blocked, original;
    if (sigemptyset(&ignored.sa_mask) || sigaction(SIGUSR2, &ignored, &previous) ||
        sigemptyset(&blocked) || sigaddset(&blocked, SIGCHLD) || sigaddset(&blocked, SIGTERM) ||
        sigprocmask(SIG_BLOCK, &blocked, &original) ||
        sigemptyset(&mask) || sigaddset(&mask, SIGUSR1) ||
        sigemptyset(&defaults) || sigaddset(&defaults, SIGUSR2) ||
        posix_spawnattr_init(&attr) ||
        posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF) ||
        posix_spawnattr_setsigmask(&attr, &mask) || posix_spawnattr_setsigdefault(&attr, &defaults) ||
        posix_spawn_file_actions_init(&actions) ||
        posix_spawn_file_actions_adddup2(&actions, counter, counter) ||
        posix_spawn_file_actions_adddup2(&actions, fds[1], 12) ||
        posix_spawn_file_actions_addclose(&actions, fds[0]) ||
        posix_spawn_file_actions_addclose(&actions, fds[1]) ||
        posix_spawn_file_actions_addopen(&actions, 11, "/lib/x86_64-linux-gnu/libc.so.6", O_RDONLY, 0))
        return 108;
    char text[4][16];
    char *args[] = {"file-action", "spawned_actions", exec_decimal(text[0], getpid()),
                    exec_decimal(text[1], counter), exec_decimal(text[2], fds[0]), exec_decimal(text[3], fds[1]), NULL};
    char *environment[] = {"SPAWN_TEST=one two", NULL};
    private_value = 48;
    local_value = 91;
    pid_t child = -1;
    if (posix_spawn(&child, exec_program, &actions, &attr, args, environment) || child <= 0 ||
        posix_spawn_file_actions_destroy(&actions) || posix_spawnattr_destroy(&attr) ||
        fcntl(counter, F_GETFD) != FD_CLOEXEC || fcntl(fds[0], F_GETFD) || fcntl(fds[1], F_GETFD) ||
        fcntl(11, F_GETFD) != -1 || errno != EBADF || fcntl(12, F_GETFD) != -1 || errno != EBADF ||
        sigaction(SIGUSR2, &previous, &after) || after.sa_handler != SIG_IGN ||
        sigprocmask(SIG_SETMASK, NULL, &parent) || sigismember(&parent, SIGUSR1) ||
        sigismember(&parent, SIGTERM) != 1 || sigismember(&parent, SIGCHLD) != 1 ||
        sigprocmask(SIG_SETMASK, &original, NULL) ||
        private_value != 48 || local_value != 91 || close(fds[1])) return 109;
    unsigned char magic[4];
    uint64_t value;
    if (collect(child, &status, 0) != child || !exited(status, 37) ||
        read(fds[0], magic, 4) != 4 || memcmp(magic, "\177ELF", 4) ||
        read(fds[0], magic, 4) || close(fds[0]) ||
        read(counter, &value, sizeof(value)) != -1 || errno != EAGAIN || close(counter)) return 110;
    return !mark("MWH_PROCESS_SPAWN_ACTIONS_PASS\n");
}

static int spawn_failure(const char *path, const posix_spawn_file_actions_t *actions, int expected) {
    char *args[] = {"failed", NULL}, *environment[] = {NULL};
    pid_t child = -1;
    return posix_spawn(&child, path, actions, NULL, args, environment) == expected &&
           child == -1 && no_spawn_children();
}

static int spawn_errors(void) {
    posix_spawn_file_actions_t actions;
    if (!spawn_failure("/bin/missing_image", NULL, ENOENT) || !spawn_failure("/bin/bad_image", NULL, ENOEXEC) ||
        !spawn_failure("/bin/bad_loader", NULL, ELIBBAD)) return 111;
    if (posix_spawn_file_actions_init(&actions) || posix_spawn_file_actions_adddup2(&actions, 201, 12) ||
        !spawn_failure("/bin/true", &actions, EBADF) || posix_spawn_file_actions_destroy(&actions)) return 112;
    if (posix_spawn_file_actions_init(&actions) ||
        posix_spawn_file_actions_addopen(&actions, 11, "/bin/missing_input", O_RDONLY, 0) ||
        !spawn_failure("/bin/true", &actions, ENOENT) || posix_spawn_file_actions_destroy(&actions)) return 113;
    char *args[] = {"retry", NULL}, *empty[] = {NULL};
    pid_t child = -1;
    int status;
    if (posix_spawn(&child, "/bin/true", NULL, NULL, args, empty) ||
        child <= 0 || collect(child, &status, 0) != child || !exited(status, 0)) return 114;
    return !mark("MWH_PROCESS_SPAWN_ERRORS_PASS\n");
}

// Observe CLONE_VM data visibility and CLONE_VFORK ordering without relying
// on any glibc-private stack offsets or a synthesized posix_spawn errno.
extern int clone(int (*function)(void *), void *stack, int flags, void *argument, ...);
static unsigned char spawn_stack[32768] __attribute__((aligned(16)));
static int view_writer(void *data) {
    volatile int *value = data;
    if (*value != 113 || private_value != 23) return 115;
    private_value = 71;
    *value = 219;
    return 37;
}
static int spawn_view(void) {
    volatile int value = 113;
    pid_t child = clone(view_writer, spawn_stack + sizeof(spawn_stack), 0x4111, (void *)&value);
    int status;
    if (child <= 0 || value != 219 || private_value != 71 || collect(child, &status, 0) != child ||
        !exited(status, 37)) return 116;
    return !mark("MWH_PROCESS_SPAWN_VIEW_PASS\n");
}

static int scope_writer(void *data) {
    volatile int *value = data;
    if (mmap(NULL, page_size, PROT_READ | PROT_WRITE, linux_private_anonymous, -1, 0) != MAP_FAILED ||
        errno != EOPNOTSUPP || mprotect(NULL, page_size, PROT_NONE) != -1 || errno != EOPNOTSUPP ||
        munmap(NULL, page_size) != -1 || errno != EOPNOTSUPP ||
        syscall(nr_fork) != -1 || errno != EOPNOTSUPP) return 117;
    *value = 219;
    return 37;
}
static int spawn_scope(void) {
    volatile int value = 0;
    int status;
    if (syscall(nr_clone, 0x4111L, 0L, 0L, 0L, 0L) != -1 || errno != EINVAL ||
        syscall(nr_clone, 0x4111L, 0x51000001L, 0L, 0L, 0L) != -1 || errno != EINVAL ||
        syscall(nr_clone, 0x4111L, 0x62000100L, 0L, 0L, 0L) != -1 || errno != EFAULT ||
        !no_spawn_children()) return 118;
    pid_t child = clone(scope_writer, spawn_stack + sizeof(spawn_stack), 0x4111, (void *)&value);
    if (child <= 0 || value != 219 || collect(child, &status, 0) != child || !exited(status, 37)) return 119;
    return !mark("MWH_PROCESS_SPAWN_SCOPE_PASS\n");
}
static int clone_refused(int expected) {
    char *args[] = {"refused", NULL}, *empty[] = {NULL};
    pid_t child = -1;
    errno = 0;
    const int result = posix_spawn(&child, "/bin/true", NULL, NULL, args, empty);
    // This locked glibc negates __clone's -1 return on failure before
    // creation. Check both the library return and the underlying errno.
    return result == 1 && errno == expected && child == -1 && no_spawn_children();
}
static int spawn_busy(void) {
    int fds[2];
    pthread_t peer;
    void *result = NULL;
    if (pipe(fds) || pthread_create(&peer, NULL, exec_busy_worker, &fds[0]) ||
        !clone_refused(EOPNOTSUPP) || write(fds[1], "r", 1) != 1 ||
        pthread_join(peer, &result) || result || close(fds[0]) || close(fds[1])) return 120;
    return !mark("MWH_PROCESS_SPAWN_BUSY_PASS\n");
}
static int spawn_old(void) {
    if (!clone_refused(ENOSYS)) return 121;
    return !mark("MWH_PROCESS_SPAWN_OLD_PASS\n");
}
