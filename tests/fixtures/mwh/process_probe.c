// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// x86-64 Linux. The locked headers omit GNU fcntl extensions and asm/unistd.h.
#undef _GNU_SOURCE
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

extern long syscall(long number, ...);

enum { nr_clone = 56, nr_fork = 57, nr_wait4 = 61, nr_gettid = 186 };
static volatile int private_value = 23;
static _Thread_local volatile int local_value = 17;

static int mark(const char *text) {
    size_t length = strlen(text);
    return write(STDOUT_FILENO, text, length) == (ssize_t)length;
}

static pid_t collect(pid_t pid, int *status, int flags) {
    return (pid_t)syscall(nr_wait4, (long)pid, status, flags, NULL);
}

static int exited(int status, int code) {
    return WIFEXITED(status) && WEXITSTATUS(status) == code;
}

static int identities(int use_glibc) {
    pid_t parent = getpid();
    int fd = open("/lib/x86_64-linux-gnu/libc.so.6", O_RDONLY | O_CLOEXEC);
    int alias = dup(fd);
    unsigned char data[4];
    if (parent < 1 || syscall(nr_gettid) != parent || fd < 0 || alias < 0 ||
        read(fd, data, 1) != 1 || data[0] != 0x7f) return 10;
    volatile int stack_value = 41;
    pid_t pid = use_glibc ? fork() : (pid_t)syscall(nr_fork);
    if (pid < 0) return 11;
    if (!pid) {
        if (getpid() <= 0 || getpid() == parent || getppid() != parent ||
            getpid() != syscall(nr_gettid) || private_value != 23 || local_value != 17 ||
            stack_value != 41) _exit(12);
        private_value = 83;
        local_value = 91;
        stack_value = 29;
        if (fcntl(fd, F_GETFD) != FD_CLOEXEC || fcntl(alias, F_GETFD) ||
            fcntl(fd, F_SETFD, 0) || fcntl(alias, F_SETFL, O_NONBLOCK) ||
            close(fd) || read(alias, data, 2) != 2 || memcmp(data, "EL", 2) ||
            close(alias) || !mark("MWH_PROCESS_CHILD_IDENTITY\n")) _exit(13);
        _exit(37);
    }
    int status = -1;
    if (pid == parent || waitpid(pid, &status, 0) != pid || !exited(status, 37)) return 14;
    if (private_value != 23 || local_value != 17 || stack_value != 41 || getpid() != parent ||
        fcntl(fd, F_GETFD) != FD_CLOEXEC || fcntl(alias, F_GETFD) ||
        !(fcntl(fd, F_GETFL) & O_NONBLOCK) || lseek(fd, 0, SEEK_CUR) != 3 ||
        read(alias, data, 1) != 1 || data[0] != 'F' || close(alias) || close(fd)) return 15;
    if (collect(pid, &status, 0) != -1 || errno != ECHILD) return 16;
    return !mark(use_glibc ? "MWH_PROCESS_GLIBC_PASS\n" : "MWH_PROCESS_RAW_PASS\n");
}

static int pipes(void) {
    int request[2], response[2], status = 0x3456;
    int counter = eventfd(0, EFD_CLOEXEC);
    if (counter < 0 || pipe(request) || pipe(response)) return 20;
    pid_t pid = (pid_t)syscall(nr_fork);
    if (pid < 0) return 21;
    char data[4];
    uint64_t value = 29;
    if (!pid) {
        if (close(request[1]) || close(response[0]) ||
            write(response[1], "r", 1) != 1 || read(request[0], data, 4) != 4 ||
            memcmp(data, "ping", 4) || read(request[0], data, 1) != 0 ||
            write(counter, &value, sizeof(value)) != sizeof(value) ||
            write(response[1], "pong", 4) != 4) _exit(22);
        // The parent must see EOF when the last child reference goes away.
        _exit(37);
    }
    value = 0;
    if (close(request[0]) || close(response[1]) || read(response[0], data, 1) != 1 ||
        data[0] != 'r' || collect(pid, &status, WNOHANG) != 0 || status != 0x3456 ||
        write(request[1], "ping", 4) != 4 || close(request[1]) ||
        read(counter, &value, sizeof(value)) != sizeof(value) || value != 29 ||
        read(response[0], data, 4) != 4 || memcmp(data, "pong", 4) ||
        read(response[0], data, 1) != 0 || close(response[0]) || close(counter)) return 23;
    if (collect(-1, &status, 0) != pid || !exited(status, 37) ||
        collect(-1, NULL, WNOHANG) != -1 || errno != ECHILD) return 24;
    return !mark("MWH_PROCESS_PIPE_PASS\n");
}

static int termination(void) {
    for (int signaled = 0; signaled <= 1; ++signaled) {
        pid_t pid = (pid_t)syscall(nr_fork);
        if (pid < 0) return 30;
        if (!pid) {
            if (!signaled) _exit(139);
            kill(getpid(), SIGSEGV);
            _exit(31);
        }
        int status = -1;
        if (collect(-1, &status, 0) != pid) return 32;
        if (signaled ? !WIFSIGNALED(status) || WTERMSIG(status) != SIGSEGV :
                       !exited(status, 139)) return 33;
    }
    return !mark("MWH_PROCESS_STATUS_PASS\n");
}

// The remaining modes check explicit bounds and recovery guarantees of MWH.
static int reap(void) {
    pid_t pid = (pid_t)syscall(nr_fork);
    if (pid < 0) return 40;
    if (!pid) _exit(37);
    int status = -1;
    if (collect(pid + 100, &status, WNOHANG) != -1 || errno != ECHILD ||
        collect(pid, (int *)(uintptr_t)1, 0) != -1 || errno != EFAULT ||
        collect(-1, &status, 0) != pid || !exited(status, 37) ||
        collect(pid, NULL, 0) != -1 || errno != ECHILD) return 41;
    return !mark("MWH_PROCESS_REAP_PASS\n");
}

static int capacity(void) {
    pid_t children[3];
    for (int i = 0; i < 3; ++i) {
        children[i] = (pid_t)syscall(nr_fork);
        if (children[i] < 0) return 50;
        if (!children[i]) _exit(61 + i);
        for (int j = 0; j < i; ++j) if (children[j] == children[i]) return 51;
    }
    pid_t overflow = (pid_t)syscall(nr_fork);
    if (!overflow) _exit(52);
    if (overflow != -1 || errno != EAGAIN) return 53;
    int status;
    if (collect(children[1], &status, 0) != children[1] || !exited(status, 62)) return 54;
    pid_t reused = (pid_t)syscall(nr_fork);
    if (reused < 0) return 55;
    if (!reused) _exit(37);
    for (int i = 0; i < 3; ++i) if (children[i] == reused) return 56;
    if (collect(reused, &status, 0) != reused || !exited(status, 37) ||
        collect(children[2], &status, 0) != children[2] || !exited(status, 63) ||
        collect(-1, &status, 0) != children[0] || !exited(status, 61) ||
        collect(-1, NULL, 0) != -1 || errno != ECHILD) return 57;
    return !mark("MWH_PROCESS_CAPACITY_PASS\n");
}

static int refused(void) {
    pid_t pid = (pid_t)syscall(nr_fork);
    if (!pid) _exit(70);
    return pid == -1 && errno == EOPNOTSUPP;
}

static int scope(void) {
    if (collect(0, NULL, 0) != -1 || errno != EOPNOTSUPP ||
        collect(-2, NULL, 0) != -1 || errno != EOPNOTSUPP ||
        collect(-1, NULL, WUNTRACED) != -1 || errno != EINVAL ||
        syscall(nr_wait4, -1L, NULL, 0, 1L) != -1 || errno != EOPNOTSUPP) return 71;
    struct sigaction action = {.sa_handler = SIG_IGN}, previous;
    sigset_t mask, original;
    if (sigemptyset(&action.sa_mask) || sigaction(SIGCHLD, &action, &previous) ||
        !refused() || sigaction(SIGCHLD, &previous, NULL) || sigemptyset(&mask) ||
        sigaddset(&mask, SIGCHLD) || sigprocmask(SIG_BLOCK, &mask, &original) ||
        !refused() || sigprocmask(SIG_SETMASK, &original, NULL)) return 72;
    int pair[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair)) return 73;
    int queue = epoll_create1(0);
    char byte;
    if (queue < 0 || !refused() || close(queue) || write(pair[0], "x", 1) != 1 ||
        read(pair[1], &byte, 1) != 1 || byte != 'x' || close(pair[0]) || close(pair[1])) return 74;
    long bad = syscall(nr_clone, 0x1200011L, 0L, 0L, 1L, 0L);
    if (!bad) _exit(75);
    if (bad != -1 || errno != EFAULT) return 76;
    pid_t pid = (pid_t)syscall(nr_fork);
    if (pid < 0) return 77;
    if (!pid) _exit(refused() ? 37 : 78);
    int status;
    if (collect(pid, &status, 0) != pid || !exited(status, 37)) return 79;
    return !mark("MWH_PROCESS_SCOPE_PASS\n");
}

#include "process_lifetime.h"
#include "process_sockets.h"
#include "process_exec.h"
#include "process_spawn.h"

int main(int argc, char **argv, char **envp) {
    if (argc == 1 && !*argv[0] && !*envp && getauxval(at_execfn) &&
        !strcmp((const char *)getauxval(at_execfn), exec_program))
        return !mark("MWH_PROCESS_EXEC_LIMITS_PASS\n");
    if (argc >= 2 && !strcmp(argv[1], "new_child")) return exec_new_child(argc, argv, envp);
    if (argc >= 2 && !strcmp(argv[1], "new_shared")) return exec_new_shared(argc, argv);
    if (argc >= 2 && !strcmp(argv[1], "spawned_actions")) return spawned_actions(argc, argv, envp);
    if (argc >= 2 && (!strcmp(argv[1], "chain_one") || !strcmp(argv[1], "chain_two")))
        return exec_next(argc, argv, envp);
    if (argc != 2) return 2;
    if (!strcmp(argv[1], "exit_127")) return 127;
    if (!strcmp(argv[1], "spawn")) return spawn_basic();
    if (!strcmp(argv[1], "spawn_actions")) return spawn_actions();
    if (!strcmp(argv[1], "spawn_errors")) return spawn_errors();
    if (!strcmp(argv[1], "spawn_view")) return spawn_view();
    if (!strcmp(argv[1], "spawn_scope")) return spawn_scope();
    if (!strcmp(argv[1], "spawn_busy")) return spawn_busy();
    if (!strcmp(argv[1], "spawn_old")) return spawn_old();
    if (!strcmp(argv[1], "exec_child")) return exec_child();
    if (!strcmp(argv[1], "exec_chain")) return exec_chain();
    if (!strcmp(argv[1], "exec_errors")) return exec_errors();
    if (!strcmp(argv[1], "exec_shared")) return exec_shared();
    if (!strcmp(argv[1], "exec_limits")) return exec_limits();
    if (!strcmp(argv[1], "exec_busy")) return exec_busy();
    if (!strcmp(argv[1], "exec_old")) return exec_old_kernel();
    if (!strcmp(argv[1], "new_busy") && !strcmp(argv[0], "finish") && !*envp)
        return !mark("MWH_PROCESS_EXEC_BUSY_PASS\n");
    if (!strcmp(argv[1], "raw")) return identities(0);
    if (!strcmp(argv[1], "glibc")) return identities(1);
    if (!strcmp(argv[1], "pipe")) return pipes();
    if (!strcmp(argv[1], "stream")) return process_stream();
    if (!strcmp(argv[1], "seqpacket")) return process_seqpacket();
    if (!strcmp(argv[1], "rights")) return process_rights();
    if (!strcmp(argv[1], "pressure")) return process_pressure();
    if (!strcmp(argv[1], "bound")) return process_bound();
    if (!strcmp(argv[1], "status")) return termination();
    if (!strcmp(argv[1], "reap")) return reap();
    if (!strcmp(argv[1], "capacity")) return capacity();
    if (!strcmp(argv[1], "scope")) return scope();
    if (!strcmp(argv[1], "memory")) return process_memory();
    if (!strcmp(argv[1], "fault")) return process_fault();
    if (!strcmp(argv[1], "orphan")) return process_orphan();
    if (!strcmp(argv[1], "long")) return process_long_wait();
    return 3;
}
