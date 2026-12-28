// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Included after process_probe.c's Linux syscall, file and signal helpers.
#include <pthread.h>
extern unsigned long getauxval(unsigned long);
enum { nr_execve = 59, nr_sigaltstack = 131, nr_tgkill = 234, at_execfn = 31 };
static const char exec_program[] = "/bin/process_probe";
static const char exec_literal[] = " A $HOME; '*? \t";
static volatile sig_atomic_t exec_handler_calls;
static unsigned char exec_stack[32768];
struct exec_altstack {
    void *base;
    int flags;
    size_t size;
};

static char *exec_decimal(char text[16], int number) {
    char *p = text + 15;
    *p = 0;
    do {
        *--p = (char)('0' + number % 10);
        number /= 10;
    } while (number);
    return p;
}

static int exec_number(const char *value) {
    int number = 0;
    if (!*value) return -1;
    for (; *value; ++value) {
        if (*value < '0' || *value > '9' || number > 99999999) return -1;
        number = number * 10 + *value - '0';
    }
    return number;
}

static void exec_handler(int signal_number) {
    if (signal_number == SIGUSR1) ++exec_handler_calls;
}

static int exec_signals(void) {
    struct sigaction action = {.sa_handler = exec_handler};
    struct exec_altstack alternate = {exec_stack, 0, sizeof(exec_stack)};
    sigset_t mask;
    if (sigemptyset(&action.sa_mask) || sigaction(SIGUSR1, &action, NULL)) return 0;
    action.sa_handler = SIG_IGN;
    if (sigaction(SIGUSR2, &action, NULL) || sigemptyset(&mask) ||
        sigaddset(&mask, SIGUSR1) || sigaddset(&mask, SIGTERM) || sigprocmask(SIG_BLOCK, &mask, NULL) ||
        syscall(nr_sigaltstack, &alternate, NULL) ||
        kill(getpid(), SIGTERM) ||
        syscall(nr_tgkill, (long)getpid(), syscall(nr_gettid), (long)SIGUSR1)) return 0;
    return 1;
}

static int exec_check_signals(int replaced) {
    struct sigaction action;
    struct exec_altstack stack;
    sigset_t mask;
    if (exec_handler_calls || sigaction(SIGUSR1, NULL, &action) ||
        action.sa_handler != (replaced ? SIG_DFL : exec_handler) ||
        sigaction(SIGUSR2, NULL, &action) || action.sa_handler != SIG_IGN ||
        sigprocmask(SIG_SETMASK, NULL, &mask) || sigismember(&mask, SIGUSR1) != 1 ||
        sigismember(&mask, SIGTERM) != 1 || sigpending(&mask) || sigismember(&mask, SIGUSR1) != 1 ||
        sigismember(&mask, SIGTERM) != 1 ||
        syscall(nr_sigaltstack, NULL, &stack)) return 0;
    return replaced ? stack.flags == 2 : !stack.flags && stack.base == exec_stack && stack.size == sizeof(exec_stack);
}

static int exec_child(void) {
    int fd = open("/lib/x86_64-linux-gnu/libc.so.6", O_RDONLY | O_CLOEXEC);
    int alias = dup(fd);
    unsigned char byte;
    if (fd < 0 || alias < 0 || read(fd, &byte, 1) != 1 || byte != 0x7f) return 160;
    pid_t child = fork();
    if (child < 0) return 161;
    if (!child) {
        char ids[4][16], long_text[4096];
        memset(long_text, 'a', sizeof(long_text) - 1);
        long_text[sizeof(long_text) - 1] = 0;
        char *arguments[] = {"alias", "new_child", exec_decimal(ids[0], getpid()),
            exec_decimal(ids[1], getppid()), exec_decimal(ids[2], fd), exec_decimal(ids[3], alias),
            "", (char *)exec_literal, long_text, long_text, NULL};
        char *environment[] = {"LANG=C", "EXEC_TEST=a b=$*;", long_text, NULL};
        if (!exec_signals() || !exec_check_signals(0)) _exit(162);
        private_value = 48;
        local_value = 91;
        execve(exec_program, arguments, environment);
        _exit(163);
    }
    int status = 0;
    if (collect(-1, &status, 0) != child || !exited(status, 37)) return 164;
    if (fcntl(fd, F_GETFD) != FD_CLOEXEC || fcntl(alias, F_GETFD) || read(fd, &byte, 1) != 1 ||
        byte != 'F' || close(fd) || close(alias)) return 165;
    return !mark("MWH_PROCESS_EXEC_CHILD_PASS\n");
}

static int exec_new_child(int argc, char **argv, char **envp) {
    if (argc != 10 || strcmp(argv[0], "alias") || getpid() != exec_number(argv[2]) ||
        getpid() != syscall(nr_gettid) || getppid() != exec_number(argv[3]) ||
        private_value != 23 || local_value != 17 || *argv[6] || strcmp(argv[7], exec_literal) ||
        !getauxval(at_execfn) || strcmp((const char *)getauxval(at_execfn), exec_program)) return 166;
    if (!envp[0] || !envp[1] || !envp[2] || envp[3] || strcmp(envp[0], "LANG=C") ||
        strcmp(envp[1], "EXEC_TEST=a b=$*;") || strlen(envp[2]) != 4095 ||
        strcmp(argv[8], envp[2]) || strcmp(argv[9], envp[2])) return 167;
    for (int i = 0; i < 4095; ++i) if (envp[2][i] != 'a') return 168;
    if (!exec_check_signals(1)) return 169;
    int fd = exec_number(argv[4]), alias = exec_number(argv[5]);
    char data[2];
    if (fcntl(fd, F_GETFD) != -1 || errno != EBADF || fcntl(alias, F_GETFD) ||
        read(alias, data, 2) != 2 || memcmp(data, "EL", 2) || close(alias)) return 170;
    return mark("MWH_PROCESS_EXEC_NEW_CHILD\n") ? 37 : 171;
}

static void exec_true(void) {
    char *arguments[] = {"other", NULL}, *environment[] = {NULL};
    execve("/bin/true", arguments, environment);
    _exit(172);
}

static int exec_chain(void) {
    int fds[2], release[2];
    if (pipe(fds) || pipe(release) || fcntl(release[1], F_SETFD, FD_CLOEXEC)) return 173;
    pid_t child = (pid_t)syscall(nr_fork);
    if (child < 0) return 174;
    if (!child) {
        char byte;
        // The parent's first exec closes the last writer and wakes this
        // endpoint. The second preserves the distinct command pipe.
        if (close(release[1]) || read(release[0], &byte, 1) != 0 || close(release[0]) ||
            close(fds[1]) || read(fds[0], &byte, 1) != 1 || byte != 'x' || close(fds[0])) _exit(175);
        _exit(37);
    }
    if (close(fds[0]) || close(release[0])) return 176;
    char ids[3][16];
    char *arguments[] = {"chain", "chain_one", exec_decimal(ids[0], getpid()),
        exec_decimal(ids[1], child), exec_decimal(ids[2], fds[1]), NULL}, *environment[] = {NULL};
    execve(exec_program, arguments, environment);
    return 177;
}

static int exec_next(int argc, char **argv, char **envp) {
    if (argc != 5 || strcmp(argv[0], "chain") || *envp || getpid() != exec_number(argv[2]) ||
        getpid() != syscall(nr_gettid)) return 178;
    if (!strcmp(argv[1], "chain_one")) {
        argv[1] = "chain_two";
        execve(exec_program, argv, envp);
        return 179;
    }
    int fd = exec_number(argv[4]), status;
    pid_t child = exec_number(argv[3]);
    if (child <= 0 || write(fd, "x", 1) != 1 || close(fd) ||
        collect(child, &status, 0) != child || !exited(status, 37)) return 180;
    child = (pid_t)syscall(nr_fork);
    if (child < 0) return 181;
    if (!child) exec_true();
    if (collect(child, &status, 0) != child || !exited(status, 0)) return 182;
    return !mark("MWH_PROCESS_EXEC_CHAIN_PASS\n");
}

static int exec_errors(void) {
    pid_t child = (pid_t)syscall(nr_fork);
    if (child < 0) return 183;
    if (!child) {
        int fd = open("/lib/x86_64-linux-gnu/libc.so.6", O_RDONLY | O_CLOEXEC);
        pid_t pid = getpid();
        char *arguments[] = {"try", NULL}, *environment[] = {NULL};
        char *invalid[] = {(char *)(uintptr_t)1, NULL};
        if (fd < 0 || !exec_signals()) _exit(184);
        private_value = 91;
        local_value = 48;
        if (execve("/bin/missing_image", arguments, environment) != -1 || errno != ENOENT ||
            execve("/bin/bad_image", arguments, environment) != -1 || errno != ENOEXEC ||
            execve("/bin/no_loader", arguments, environment) != -1 || errno != ENOENT ||
            execve("/bin/bad_loader", arguments, environment) != -1 || errno != ELIBBAD ||
            execve("", arguments, environment) != -1 || errno != ENOENT ||
            syscall(nr_execve, 1L, arguments, environment) != -1 || errno != EFAULT ||
            syscall(nr_execve, exec_program, 1L, environment) != -1 || errno != EFAULT ||
            syscall(nr_execve, exec_program, invalid, environment) != -1 || errno != EFAULT ||
            syscall(nr_execve, exec_program, arguments, invalid) != -1 || errno != EFAULT) _exit(185);
        if (getpid() != pid || pid != syscall(nr_gettid) || fcntl(fd, F_GETFD) != FD_CLOEXEC ||
            private_value != 91 || local_value != 48 || !exec_check_signals(0)) _exit(186);
        exec_true();
    }
    int status;
    if (collect(child, &status, 0) != child || !exited(status, 0)) return 187;
    return !mark("MWH_PROCESS_EXEC_ERRORS_PASS\n");
}

static int exec_shared(void) {
    int memory = memfd_create("persist", 0), transient = memfd_create("transient", 1);
    int queue = epoll_create1(0), counter = eventfd(11, 0), closed = eventfd(23, EFD_CLOEXEC);
    if (memory < 0 || transient < 0 || queue < 0 || counter < 0 || closed < 0 ||
        ftruncate(memory, page_size) || ftruncate(transient, page_size)) return 188;
    char *a = mmap(NULL, page_size, PROT_READ | PROT_WRITE, MAP_SHARED, memory, 0);
    char *b = mmap(NULL, page_size, PROT_READ | PROT_WRITE, MAP_SHARED, transient, 0);
    if (a == MAP_FAILED || b == MAP_FAILED) return 189;
    *a = 'a';
    *b = 'b';
    struct epoll_event watch = {.events = EPOLLIN, .data.u64 = 31};
    if (epoll_ctl(queue, EPOLL_CTL_ADD, counter, &watch)) return 190;
    watch.data.u64 = 47;
    if (epoll_ctl(queue, EPOLL_CTL_ADD, closed, &watch)) return 191;
    char ids[5][16];
    char *arguments[] = {"shared", "new_shared", exec_decimal(ids[0], memory),
        exec_decimal(ids[1], transient), exec_decimal(ids[2], queue), exec_decimal(ids[3], counter),
        exec_decimal(ids[4], closed), NULL}, *environment[] = {NULL};
    execve(exec_program, arguments, environment);
    return 192;
}

static int exec_new_shared(int argc, char **argv) {
    if (argc != 7) return 193;
    int memory = exec_number(argv[2]), transient = exec_number(argv[3]), queue = exec_number(argv[4]);
    int counter = exec_number(argv[5]), closed = exec_number(argv[6]);
    char byte;
    if (fcntl(transient, F_GETFD) != -1 || errno != EBADF || fcntl(closed, F_GETFD) != -1 ||
        errno != EBADF || read(memory, &byte, 1) != 1 || byte != 'a' ||
        ftruncate(memory, 0) || close(memory)) return 194;
    struct epoll_event ready[2];
    uint64_t value;
    if (epoll_wait(queue, ready, 2, 0) != 1 || ready[0].data.u64 != 31 ||
        read(counter, &value, sizeof(value)) != sizeof(value) || value != 11 ||
        epoll_wait(queue, ready, 2, 0) || close(counter) || close(queue)) return 195;
    return !mark("MWH_PROCESS_EXEC_SHARED_PASS\n");
}

// Explicit MWH limits. These checks run only on XOS.
static int exec_old_kernel(void) {
    pid_t child = (pid_t)syscall(nr_fork);
    if (child < 0) return 205;
    if (!child) {
        char *arguments[] = {"old", NULL}, *environment[] = {NULL};
        int fd = eventfd(19, EFD_CLOEXEC);
        pid_t pid = getpid();
        if (fd < 0 || execve("/bin/true", arguments, environment) != -1 || errno != ENOSYS ||
            getpid() != pid || fcntl(fd, F_GETFD) != FD_CLOEXEC || close(fd)) _exit(206);
        _exit(37);
    }
    int status;
    if (collect(child, &status, 0) != child || !exited(status, 37)) return 207;
    return !mark("MWH_PROCESS_EXEC_OLD_PASS\n");
}

static int exec_limits(void) {
    char overlong[4097], *many[26], *single[] = {overlong, NULL}, *environment[] = {NULL};
    memset(overlong, 'x', sizeof(overlong));
    overlong[4096] = 0;
    for (int i = 0; i < 25; ++i) many[i] = "x";
    many[25] = NULL;
    if (execve(exec_program, many, environment) != -1 || errno != E2BIG ||
        execve(exec_program, single, environment) != -1 || errno != E2BIG) return 196;
    overlong[4095] = 0;
    char *total[] = {overlong, overlong, overlong, overlong, NULL};
    if (execve(exec_program, total, environment) != -1 || errno != E2BIG ||
        execve(exec_program, single, many) != -1 || errno != E2BIG ||
        execve("relative", single, environment) != -1 || errno != EOPNOTSUPP ||
        execve("/../bin/true", single, environment) != -1 || errno != EACCES) return 197;
    overlong[0] = '/';
    if (execve(overlong, single, environment) != -1 || errno != ENAMETOOLONG) return 198;
    overlong[250] = 0;
    if (execve(overlong, single, environment) != -1 || errno != ENAMETOOLONG) return 199;
    if (syscall(nr_execve, exec_program, NULL, NULL) != -1) return 200;
    return 201;
}

static void *exec_busy_worker(void *arg) {
    char byte;
    if (read(*(int *)arg, &byte, 1) != 1 || byte != 'r') return arg;
    return NULL;
}

static int exec_busy(void) {
    int fds[2];
    pthread_t peer;
    void *value = NULL;
    char *arguments[] = {"finish", "new_busy", NULL}, *environment[] = {NULL};
    if (pipe(fds) || pthread_create(&peer, NULL, exec_busy_worker, &fds[0])) return 202;
    if (execve(exec_program, arguments, environment) != -1 || errno != EOPNOTSUPP ||
        write(fds[1], "r", 1) != 1 || pthread_join(peer, &value) || value || close(fds[0]) || close(fds[1]))
        return 203;
    execve(exec_program, arguments, environment);
    return 204;
}
