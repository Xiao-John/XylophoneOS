// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <ucontext.h>
#include <unistd.h>
#include "signal_wait.h"

enum { linux_nanosleep = 35, duration = 60 };
enum scenario { raw_relative, wall_relative, absolute, bad_output };
struct trial {
    const char *name;
    enum scenario mode;
    int tid, error;
    atomic_uint ready, done;
    volatile sig_atomic_t observed;
    struct timespec remaining;
};
static struct trial trials[] = {
    {.name = "NANOSLEEP", .mode = raw_relative},
    {.name = "REALTIME", .mode = wall_relative},
    {.name = "ABSOLUTE", .mode = absolute},
    {.name = "BAD_OUTPUT", .mode = bad_output},
};
static _Thread_local struct trial *active;

static int remaining_ok(const struct trial *trial) {
    const struct timespec *time = &trial->remaining;
    if (trial->mode == absolute || trial->mode == bad_output)
        return time->tv_sec == -7 && time->tv_nsec == -9;
    return time->tv_sec >= 0 && time->tv_sec < duration && time->tv_nsec >= 0 &&
           time->tv_nsec < 1000000000 && (time->tv_sec || time->tv_nsec);
}

static void handler(int number, siginfo_t *info, void *opaque) {
    struct trial *trial = active;
    if (!trial) return;
    ucontext_t *context = opaque;
    const long expected = trial->mode == bad_output ? -EFAULT : -EINTR;
    trial->observed = number == SIGUSR1 && info->si_code == SI_TKILL && !trial->observed &&
                      context->uc_mcontext.gregs[REG_RAX] == expected && remaining_ok(trial) ? 1 : -1;
}

static void *worker(void *argument) {
    struct trial *trial = argument;
    active = trial;
    trial->tid = gettid();
    trial->remaining = (struct timespec){-7, -9};
    struct timespec request = {0};
    if (trial->mode == absolute && clock_gettime(CLOCK_MONOTONIC, &request))
        return (void *)(uintptr_t)1;
    request.tv_sec += duration;
    atomic_store_explicit(&trial->ready, 1, memory_order_release);
    if (trial->mode == raw_relative || trial->mode == bad_output) {
        void *output = trial->mode == bad_output ? (void *)(uintptr_t)1 : &trial->remaining;
        trial->error = syscall(linux_nanosleep, &request, output) == -1 ? errno : 0;
    } else {
        trial->error = trial->mode == absolute ?
            clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &request, &trial->remaining) :
            clock_nanosleep(CLOCK_REALTIME, 0, &request, &trial->remaining);
    }
    atomic_store_explicit(&trial->done, 1, memory_order_release);
    return NULL;
}

static int run_trial(struct trial *trial, const pthread_attr_t *attributes) {
    pthread_t thread;
    void *status = NULL;
    if (pthread_create(&thread, attributes, worker, trial) || !wait_for_value(&trial->ready, 1)) return 1;
    if (!allow_worker_to_park() || pthread_kill(thread, SIGUSR1) || !wait_for_value(&trial->done, 1)) return 2;
    if (pthread_join(thread, &status) || status) return 3;
    if (trial->observed != 1 || trial->error != (trial->mode == bad_output ? EFAULT : EINTR) ||
        !remaining_ok(trial)) return 4;
    printf("MWH_SLEEP_%s_PASS %d %d %ld %ld\n", trial->name, trial->tid, trial->error,
           trial->remaining.tv_sec, trial->remaining.tv_nsec);
    return 0;
}

static void advance(struct timespec *time) {
    time->tv_nsec += 50000000;
    if (time->tv_nsec >= 1000000000) {
        ++time->tv_sec;
        time->tv_nsec -= 1000000000;
    }
}

static int verify_clock(clockid_t id) {
    struct timespec until;
    const uint64_t start = monotonic_ns();
    if (!start || clock_gettime(id, &until)) return 0;
    advance(&until);
    if (clock_nanosleep(id, TIMER_ABSTIME, &until, NULL)) return 0;
    const uint64_t end = monotonic_ns();
    return end > start && end - start >= 50000000;
}

int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "long")) {
        const uint64_t start = monotonic_ns();
        const struct timespec request = {duration, 0};
        if (!start || clock_nanosleep(CLOCK_REALTIME, 0, &request, NULL)) return 90;
        const uint64_t end = monotonic_ns();
        if (end < start || end - start < duration * 1000000000ull) return 91;
        printf("MWH_SLEEP_LONG_PASS %llu\n", (unsigned long long)(end - start));
        return 0;
    }
    struct timespec time = {-1, 0};
    if (nanosleep(&time, NULL) != -1 || errno != EINVAL) return 1;
    time = (struct timespec){0, 1000000000};
    if (clock_nanosleep(CLOCK_MONOTONIC, 0, &time, NULL) != EINVAL ||
        syscall(linux_nanosleep, (void *)(uintptr_t)1, NULL) != -1 || errno != EFAULT) return 2;
    time = (struct timespec){0, 0};
    if (nanosleep(&time, NULL) || syscall(linux_nanosleep, &time, (void *)(uintptr_t)1) ||
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &time, NULL)) return 3;
    const uint64_t start = monotonic_ns();
    advance(&time);
    if (!start || nanosleep(&time, NULL)) return 4;
    const uint64_t end = monotonic_ns();
    if (end < start || end - start < 50000000 || !verify_clock(CLOCK_MONOTONIC) || !verify_clock(CLOCK_REALTIME))
        return 5;
    puts("MWH_SLEEP_TIMERS_PASS");
    struct sigaction action = {0};
    action.sa_sigaction = handler;
    action.sa_flags = SA_SIGINFO | SA_RESTART;
    pthread_attr_t attributes;
    if (sigemptyset(&action.sa_mask) || sigaction(SIGUSR1, &action, NULL) ||
        pthread_attr_init(&attributes) || pthread_attr_setstacksize(&attributes, 256 * 1024) ||
        pthread_attr_setguardsize(&attributes, 4096)) return 6;
    for (unsigned i = 0; i < sizeof(trials) / sizeof(trials[0]); ++i) {
        int error = run_trial(&trials[i], &attributes);
        if (error) {
            printf("MWH_SLEEP_FAIL %s %d %d %d\n", trials[i].name, error, trials[i].error, trials[i].observed);
            return 10 * (int)(i + 1) + error;
        }
    }
    if (pthread_attr_destroy(&attributes)) return 60;
    puts("MWH_SLEEP_PROBE_PASS");
    return 0;
}
