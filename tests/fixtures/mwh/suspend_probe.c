// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <ucontext.h>
#include <unistd.h>
#include "signal_wait.h"

enum scenario { pending, temporary, ordinary_pause };
struct trial {
    enum scenario mode;
    int tid, status;
    atomic_uint ready, done;
    volatile sig_atomic_t first, deferred, failure;
};
static _Thread_local struct trial *active;
static sigset_t during, second;

static int has(const sigset_t *mask, int number) {
    return sigismember(mask, number) == 1;
}

static int expected_mask(int block_second) {
    sigset_t mask;
    return !sigprocmask(SIG_SETMASK, NULL, &mask) && has(&mask, SIGUSR1) &&
           has(&mask, SIGUSR2) == block_second && !has(&mask, SIGALRM);
}

static void handler(int number, siginfo_t *info, void *opaque) {
    struct trial *trial = active;
    if (!trial) return;
    ucontext_t *context = opaque;
    sigset_t current;
    if (sigprocmask(SIG_SETMASK, NULL, &current) || !has(&current, SIGUSR1) ||
        !has(&current, SIGUSR2) || !has(&current, SIGALRM) ||
        !has(&context->uc_sigmask, SIGUSR1) || has(&context->uc_sigmask, SIGUSR2) ||
        has(&context->uc_sigmask, SIGALRM)) trial->failure = 1;
    if (number == SIGUSR2 && trial->mode == temporary) {
        if (trial->first != 1 || info->si_code != SI_TKILL) trial->failure = 2;
        ++trial->deferred;
        return;
    }
    if (number != (trial->mode == ordinary_pause ? SIGUSR2 : SIGUSR1) ||
        info->si_code != (trial->mode == temporary ? SI_USER : SI_TKILL) ||
        context->uc_mcontext.gregs[REG_RAX] != -EINTR) trial->failure = 3;
    if (trial->mode == temporary) {
        sigset_t waiting;
        if (sigpending(&waiting) || !has(&waiting, SIGUSR2) ||
            sigaddset(&context->uc_sigmask, SIGUSR2)) trial->failure = 4;
    }
    ++trial->first;
}

static void *worker(void *argument) {
    struct trial *trial = argument;
    trial->tid = gettid();
    active = trial;
    if (!expected_mask(0)) return (void *)(uintptr_t)1;
    if (trial->mode == pending && raise(SIGUSR1)) return (void *)(uintptr_t)2;
    atomic_store_explicit(&trial->ready, 1, memory_order_release);
    int result = trial->mode == ordinary_pause ? pause() : sigsuspend(&during);
    trial->status = result < 0 ? errno : 0;
    if (trial->first != 1 || trial->deferred || trial->status != EINTR ||
        !expected_mask(trial->mode == temporary)) trial->failure = 5;
    if (trial->mode == temporary && (sigprocmask(SIG_UNBLOCK, &second, NULL) ||
                                    trial->deferred != 1 || !expected_mask(0)))
        trial->failure = 6;
    atomic_store_explicit(&trial->done, 1, memory_order_release);
    return NULL;
}

static int run(enum scenario mode, const char *name, const pthread_attr_t *attributes) {
    struct trial trial = {.mode = mode};
    pthread_t thread;
    void *status = NULL;
    if (pthread_create(&thread, attributes, worker, &trial) || !wait_for_value(&trial.ready, 1)) return 1;
    if (mode != pending) {
        if (!allow_worker_to_park() || pthread_kill(thread, SIGWINCH)) return 2;
        if (mode == temporary) {
            // Only the suspended worker accepts this process-directed SIGUSR1.
            if (pthread_kill(thread, SIGUSR2) || kill(getpid(), SIGUSR1)) return 3;
        } else if (pthread_kill(thread, SIGUSR2)) return 4;
    }
    if (!wait_for_value(&trial.done, 1) || pthread_join(thread, &status) || status || !expected_mask(0)) return 5;
    if (trial.failure) return 5 + trial.failure;
    printf("MWH_SUSPEND_%s_PASS %d %d %d %d\n", name, trial.tid, trial.status, trial.first, trial.deferred);
    return 0;
}

int main(void) {
    sigset_t initial;
    struct sigaction action = {0};
    action.sa_sigaction = handler;
    action.sa_flags = SA_RESTART | SA_SIGINFO;
    if (sigemptyset(&action.sa_mask) || sigaddset(&action.sa_mask, SIGALRM) ||
        sigaction(SIGUSR1, &action, NULL) || sigaction(SIGUSR2, &action, NULL) ||
        sigemptyset(&initial) || sigaddset(&initial, SIGUSR1) || sigprocmask(SIG_SETMASK, &initial, NULL) ||
        sigemptyset(&during) || sigaddset(&during, SIGUSR2) ||
        sigemptyset(&second) || sigaddset(&second, SIGUSR2)) return 1;
    if (syscall(130, &during, 16) != -1 || errno != EINVAL ||
        syscall(130, (void *)(uintptr_t)1, 8) != -1 || errno != EFAULT || !expected_mask(0)) return 2;
    pthread_attr_t attributes;
    if (pthread_attr_init(&attributes) || pthread_attr_setstacksize(&attributes, 256 * 1024) ||
        pthread_attr_setguardsize(&attributes, 4096)) return 3;
    const char *names[] = {"PENDING", "TEMPORARY", "PAUSE"};
    for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
        int error = run((enum scenario)i, names[i], &attributes);
        if (error) {
            printf("MWH_SUSPEND_FAIL %s %d\n", names[i], error);
            return (int)(i + 1) * 20 + error;
        }
    }
    if (pthread_attr_destroy(&attributes)) return 80;
    puts("MWH_SUSPEND_PROBE_PASS");
    return 0;
}
