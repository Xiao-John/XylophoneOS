// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <unistd.h>
#include "signal_wait.h"

enum { linux_rt_sigtimedwait = 128 };
enum scenario { targeted, shared, expired, unrelated };
struct trial {
    pthread_t thread;
    enum scenario mode;
    int tid, result, error;
    uint64_t elapsed;
    atomic_uint ready;
};

static sigset_t wanted;
static atomic_uint done, after_timeout, late_sent;
static volatile sig_atomic_t handled;

static void handle(int number) {
    if (number == SIGUSR2) ++handled;
}

static int original_mask(void) {
    sigset_t mask;
    return !pthread_sigmask(SIG_SETMASK, NULL, &mask) && sigismember(&mask, SIGUSR1) == 1 &&
           sigismember(&mask, SIGUSR2) == 0;
}

static int raw_poll(siginfo_t *info) {
    struct timespec zero = {0};
    return (int)syscall(linux_rt_sigtimedwait, &wanted, info, &zero, 8);
}

static int pending(void) {
    const struct timespec invalid = {0, 1000000000L};
    siginfo_t info = {0};
    sigset_t queued;
    if (syscall(linux_rt_sigtimedwait, &wanted, NULL, NULL, 16) != -1 || errno != EINVAL ||
        syscall(linux_rt_sigtimedwait, (void *)1, NULL, NULL, 8) != -1 || errno != EFAULT ||
        syscall(linux_rt_sigtimedwait, &wanted, NULL, (void *)1, 8) != -1 || errno != EFAULT) return 1;
    if (kill(getpid(), SIGUSR1) || raise(SIGUSR1) || raise(SIGUSR1)) return 2;
    // A bad timeout must fail before dequeue. The raw kernel ABI identifies
    // the thread-directed signal even on libcs that normalize SI_TKILL.
    if (syscall(linux_rt_sigtimedwait, &wanted, NULL, &invalid, 8) != -1 || errno != EINVAL ||
        raw_poll(&info) != SIGUSR1 || info.si_signo != SIGUSR1 || info.si_errno ||
        info.si_code != SI_TKILL || info.si_pid != getpid()) return 3;
    if (sigpending(&queued) || sigismember(&queued, SIGUSR1) != 1 ||
        raw_poll(&info) != SIGUSR1 || info.si_code != SI_USER || info.si_pid != getpid() ||
        raw_poll(NULL) != -1 || errno != EAGAIN) return 4;
    // A bad output address fails after dequeue.
    if (raise(SIGUSR1) || raw_poll((siginfo_t *)1) != -1 || errno != EFAULT ||
        raw_poll(NULL) != -1 || errno != EAGAIN || !original_mask()) return 5;
    puts("MWH_SIGWAIT_PENDING_PASS");
    return 0;
}

static void *worker(void *argument) {
    struct trial *trial = argument;
    siginfo_t info = {0};
    const struct timespec timeout = {0, 80000000L};
    trial->tid = gettid();
    if (!original_mask()) return (void *)(uintptr_t)1;
    atomic_store_explicit(&trial->ready, 1, memory_order_release);
    if (trial->mode == expired) {
        const uint64_t start = monotonic_ns();
        trial->result = sigtimedwait(&wanted, &info, &timeout);
        trial->error = errno;
        trial->elapsed = monotonic_ns() - start;
        if (!start || trial->result != -1 || trial->error != EAGAIN || trial->elapsed < 80000000)
            return (void *)(uintptr_t)2;
        if (sigtimedwait(&wanted, NULL, &timeout) != -1 || errno != EAGAIN)
            return (void *)(uintptr_t)2;
        // Keep running without another syscall. A signal sent after timeout
        // belongs to the next wait even if the broker still has the old record.
        atomic_store_explicit(&after_timeout, 1, memory_order_release);
        while (!atomic_load_explicit(&late_sent, memory_order_acquire)) __asm__ volatile("pause");
        if (raw_poll(&info) != SIGUSR1 || info.si_code != SI_TKILL) return (void *)(uintptr_t)2;
    } else if (trial->mode == shared) {
        if (sigwait(&wanted, &trial->result) || trial->result != SIGUSR1) return (void *)(uintptr_t)3;
    } else {
        trial->result = sigwaitinfo(&wanted, &info);
        trial->error = trial->result == -1 ? errno : 0;
        if (trial->mode == unrelated) {
            if (trial->result != -1 || trial->error != EINTR || handled != 1) return (void *)(uintptr_t)4;
        } else if (trial->result != SIGUSR1 || info.si_signo != SIGUSR1 || info.si_pid != getpid()) {
            return (void *)(uintptr_t)5;
        }
    }
    if (!original_mask()) return (void *)(uintptr_t)6;
    atomic_fetch_add_explicit(&done, 1, memory_order_release);
    return NULL;
}

static int launch(struct trial *trial, const pthread_attr_t *attributes) {
    return !pthread_create(&trial->thread, attributes, worker, trial) && wait_for_value(&trial->ready, 1);
}

static int joined(struct trial *trial) {
    void *status = NULL;
    return !pthread_join(trial->thread, &status) && !status;
}

static void *ignored_sender(void *argument) {
    struct trial *sender = argument;
    sigset_t mask;
    sender->tid = gettid();
    if (!original_mask() || !wait_for_value(&sender->ready, 1) ||
        pthread_sigmask(SIG_UNBLOCK, &wanted, NULL) || pthread_sigmask(SIG_SETMASK, NULL, &mask) ||
        sigismember(&mask, SIGUSR1) != 0 || !allow_worker_to_park() || kill(getpid(), SIGUSR1))
        return (void *)(uintptr_t)1;
    return NULL;
}

int main(void) {
    struct sigaction action = {0};
    action.sa_handler = handle;
    action.sa_flags = SA_RESTART;
    pthread_attr_t attributes;
    if (sigemptyset(&wanted) || sigaddset(&wanted, SIGUSR1) ||
        pthread_sigmask(SIG_SETMASK, &wanted, NULL) || sigemptyset(&action.sa_mask) ||
        sigaction(SIGUSR2, &action, NULL) || pthread_attr_init(&attributes) ||
        pthread_attr_setstacksize(&attributes, 128 * 1024)) return 1;
    int failure = pending();
    if (failure) return 10 + failure;

    struct trial first = {.mode = targeted}, a = {.mode = shared}, b = {.mode = shared};
    struct trial timer = {.mode = expired}, other = {.mode = unrelated};
    if (!launch(&first, &attributes) || !allow_worker_to_park() || pthread_kill(first.thread, SIGUSR1) ||
        !wait_for_value(&done, 1) || !joined(&first)) return 21;
    printf("MWH_SIGWAIT_TARGET_PASS %d %d\n", first.tid, first.result);

    if (!launch(&a, &attributes) || !launch(&b, &attributes) || !allow_worker_to_park() ||
        kill(getpid(), SIGUSR1) || !wait_for_value(&done, 2) || !allow_worker_to_park() ||
        atomic_load(&done) != 2 || kill(getpid(), SIGUSR1) || !wait_for_value(&done, 3) ||
        !joined(&a) || !joined(&b)) return 22;
    printf("MWH_SIGWAIT_SHARED_PASS %d %d\n", a.tid, b.tid);

    if (!launch(&timer, &attributes) || !wait_for_value(&after_timeout, 1) ||
        pthread_kill(timer.thread, SIGUSR1) || !allow_worker_to_park()) return 23;
    atomic_store_explicit(&late_sent, 1, memory_order_release);
    if (!wait_for_value(&done, 4) || !joined(&timer) || handled) return 24;
    printf("MWH_SIGWAIT_TIMEOUT_PASS %d %d %llu\n", timer.tid, timer.error, (unsigned long long)timer.elapsed);

    if (!launch(&other, &attributes) || !allow_worker_to_park() || pthread_kill(other.thread, SIGUSR2) ||
        !wait_for_value(&done, 5) || !joined(&other) || handled != 1 || !original_mask()) return 25;
    printf("MWH_SIGWAIT_OTHER_PASS %d %d\n", other.tid, other.error);

    struct sigaction ignored = {.sa_handler = SIG_IGN}, previous;
    struct trial sender = {0};
    const struct timespec timeout = {3, 0};
    siginfo_t info = {0};
    if (sigemptyset(&ignored.sa_mask) || sigaction(SIGUSR1, &ignored, &previous) ||
        pthread_create(&sender.thread, &attributes, ignored_sender, &sender)) return 26;
    // Let the group leader enter its wait before the unblocked peer sends.
    atomic_store_explicit(&sender.ready, 1, memory_order_release);
    const int received = sigtimedwait(&wanted, &info, &timeout);
    const int collected = joined(&sender) && received == SIGUSR1 && info.si_signo == SIGUSR1 &&
                          !info.si_errno && info.si_code == SI_USER && info.si_pid == getpid() &&
                          original_mask() && raw_poll(NULL) == -1 && errno == EAGAIN;
    if (sigaction(SIGUSR1, &previous, NULL) || pthread_attr_destroy(&attributes) || !collected) return 27;
    printf("MWH_SIGWAIT_IGNORED_PASS %d %d\n", sender.tid, received);
    puts("MWH_SIGWAIT_PROBE_PASS");
    return 0;
}
