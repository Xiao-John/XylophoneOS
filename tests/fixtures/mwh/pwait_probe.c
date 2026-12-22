// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <ucontext.h>
#include <unistd.h>
#include "signal_wait.h"

// The x86-64 kernel accepts one 64-bit signal word. Raw ppoll also writes
// its remaining timeout, which the glibc wrapper normally hides.
enum { nr_ppoll = 271, nr_epoll_pwait = 281, nr_epoll_pwait2 = 441 };
static const uint64_t temporary = UINT64_C(1) << (SIGUSR2 - 1);
static int counter, queue;
static _Thread_local volatile sig_atomic_t handled, process_signal, deferred;

static int mask_is(int first, int second) {
    sigset_t mask;
    return !sigprocmask(SIG_SETMASK, NULL, &mask) &&
           sigismember(&mask, SIGUSR1) == first && sigismember(&mask, SIGUSR2) == second;
}

static void handler(int number, siginfo_t *info, void *opaque) {
    int saved = errno;
    const ucontext_t *context = opaque;
    // EINTR runs under the temporary mask. A signal released by timeout
    // runs under the restored one. The saved frame always holds the old mask.
    int valid = number == SIGUSR1 && info->si_code == (process_signal ? SI_USER : SI_TKILL) &&
                context->uc_mcontext.gregs[REG_RAX] == (deferred ? 0 : -EINTR) &&
                sigismember(&context->uc_sigmask, SIGUSR1) == !deferred &&
                !sigismember(&context->uc_sigmask, SIGUSR2) && mask_is(1, !deferred);
    handled = valid && !handled ? 1 : -1;
    errno = saved;
}

static int immediate(void) {
    struct pollfd item = {counter, POLLIN, POLLERR};
    struct epoll_event event;
    struct timespec zero = {0}, invalid = {0, 1000000000};
    const uint64_t empty = 0;
    if (syscall(nr_ppoll, &item, 1, &zero, &temporary, 16) != -1 || errno != EINVAL ||
        syscall(nr_epoll_pwait, queue, &event, 1, 0, &temporary, 16) != -1 || errno != EINVAL ||
        syscall(nr_epoll_pwait2, queue, &event, 1, &zero, &temporary, 16) != -1 || errno != EINVAL ||
        syscall(nr_ppoll, &item, 1, &invalid, &temporary, 8) != -1 || errno != EINVAL ||
        syscall(nr_epoll_pwait2, queue, &event, 1, &invalid, &temporary, 8) != -1 || errno != EINVAL ||
        !mask_is(1, 0)) return 2;
    puts("MWH_PWAIT_ARGS_PASS");
    eventfd_t value;
    if (syscall(nr_ppoll, &item, 1, &zero, NULL, 8) != 1 || item.revents != POLLIN ||
        syscall(nr_epoll_pwait, queue, &event, 1, 0, &empty, 8) != 1 ||
        event.events != EPOLLIN || event.data.fd != counter || !mask_is(1, 0) ||
        syscall(nr_epoll_pwait2, queue, &event, 1, NULL, &temporary, 8) != 1 ||
        event.events != EPOLLIN || event.data.fd != counter || !mask_is(1, 0) ||
        eventfd_read(counter, &value) || value != 1) return 3;
    puts("MWH_PWAIT_READY_PASS");

    struct timespec remaining = {0, 40000000}, timeout = remaining;
    item.revents = POLLERR;
    const uint64_t start = monotonic_ns();
    if (!start || syscall(nr_ppoll, &item, 1, &remaining, &temporary, 8) ||
        item.revents || remaining.tv_sec || remaining.tv_nsec || !mask_is(1, 0)) return 4;
    const uint64_t middle = monotonic_ns();
    if (middle < start + 40000000 || syscall(nr_epoll_pwait2, queue, &event, 1, &timeout, &temporary, 8) ||
        timeout.tv_sec || timeout.tv_nsec != 40000000 || !mask_is(1, 0)) return 5;
    const uint64_t end = monotonic_ns();
    if (end < middle + 40000000) return 6;
    printf("MWH_PWAIT_TIMEOUT_PASS %llu %llu\n", (unsigned long long)(middle - start),
           (unsigned long long)(end - middle));

    remaining = (struct timespec){2, 0};
    if (raise(SIGUSR1) || handled || syscall(nr_ppoll, &item, 1, &remaining, &temporary, 8) != -1 ||
        errno != EINTR || handled != 1 || !mask_is(1, 0)) return 7;
    handled = 0;
    process_signal = 1;
    if (kill(getpid(), SIGUSR1) || handled ||
        syscall(nr_epoll_pwait, queue, &event, 1, 2000, &temporary, 8) != -1 ||
        errno != EINTR || handled != 1 || !mask_is(1, 0)) return 8;
    puts("MWH_PWAIT_PENDING_PASS");
    return 0;
}

enum scenario { wake, interrupt, restore };
struct trial {
    enum scenario mode;
    atomic_uint ready, done;
    int tid, result, deliveries, valid;
};

static void *worker(void *argument) {
    struct trial *trial = argument;
    deferred = trial->mode == restore;
    sigset_t empty;
    if (deferred && (sigemptyset(&empty) || sigprocmask(SIG_SETMASK, &empty, NULL))) return argument;
    if (!mask_is(!deferred, 0)) return argument;
    const uint64_t both = temporary | (UINT64_C(1) << (SIGUSR1 - 1));
    struct timespec timeout = {2, 0};
    struct pollfd item = {counter, POLLIN, POLLERR};
    struct epoll_event event;
    trial->tid = gettid();
    const uint64_t start = deferred ? monotonic_ns() : 0;
    atomic_store_explicit(&trial->ready, 1, memory_order_release);
    long result;
    if (trial->mode == wake)
        result = syscall(nr_ppoll, &item, 1, &timeout, &temporary, 8);
    else if (trial->mode == interrupt)
        result = syscall(nr_epoll_pwait2, queue, &event, 1, &timeout, &temporary, 8);
    else
        result = syscall(nr_epoll_pwait, queue, &event, 1, 800, &both, 8);
    // Observe delivery before any further syscall can trigger the handler.
    trial->deliveries = handled;
    trial->result = result < 0 ? -errno : (int)result;
    trial->valid = (!deferred || (start && monotonic_ns() >= start + 800000000)) &&
                   mask_is(!deferred, 0);
    if (trial->mode == wake)
        trial->valid &= item.revents == POLLIN && timeout.tv_sec >= 0 && timeout.tv_sec < 2 &&
                        timeout.tv_nsec >= 0 && timeout.tv_nsec < 1000000000 &&
                        (timeout.tv_sec || timeout.tv_nsec);
    atomic_store_explicit(&trial->done, 1, memory_order_release);
    return NULL;
}

static int run(enum scenario mode, const char *name, const pthread_attr_t *attributes) {
    struct trial trial = {.mode = mode};
    pthread_t thread;
    void *status;
    if (pthread_create(&thread, attributes, worker, &trial) || !wait_for_value(&trial.ready, 1) ||
        !allow_worker_to_park() || atomic_load(&trial.done)) return 1;
    if (mode == wake ? eventfd_write(counter, 7) : pthread_kill(thread, SIGUSR1)) return 2;
    if (!wait_for_value(&trial.done, 1) || pthread_join(thread, &status) || status ||
        !trial.valid || trial.deliveries != (mode != wake) || !mask_is(1, 0)) return 3;
    if (trial.result != (mode == wake ? 1 : mode == interrupt ? -EINTR : 0)) return 4;
    eventfd_t value;
    if (mode == wake && (eventfd_read(counter, &value) || value != 7)) return 5;
    printf("MWH_PWAIT_%s_PASS %d %d %d\n", name, trial.tid, trial.result, trial.deliveries);
    return 0;
}

int main(void) {
    struct sigaction action = {0};
    action.sa_sigaction = handler;
    action.sa_flags = SA_RESTART | SA_SIGINFO;
    sigset_t initial;
    counter = eventfd(1, EFD_NONBLOCK);
    queue = epoll_create1(0);
    struct epoll_event event = {.events = EPOLLIN, .data.fd = counter};
    if (counter < 0 || queue < 0 || epoll_ctl(queue, EPOLL_CTL_ADD, counter, &event) ||
        sigemptyset(&action.sa_mask) || sigaction(SIGUSR1, &action, NULL) ||
        sigemptyset(&initial) || sigaddset(&initial, SIGUSR1) ||
        sigprocmask(SIG_SETMASK, &initial, NULL)) return 1;
    int error = immediate();
    if (error) return error;
    pthread_attr_t attributes;
    if (pthread_attr_init(&attributes) || pthread_attr_setstacksize(&attributes, 128 * 1024)) return 9;
    const char *names[] = {"WAKE", "EINTR", "RESTORE"};
    for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
        error = run((enum scenario)i, names[i], &attributes);
        if (error) {
            printf("MWH_PWAIT_FAIL %s %d\n", names[i], error);
            return (int)(i + 1) * 10 + error;
        }
    }
    if (pthread_attr_destroy(&attributes) || close(queue) || close(counter)) return 40;
    puts("MWH_PWAIT_PROBE_PASS");
    return 0;
}
