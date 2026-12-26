// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <ucontext.h>
#include <unistd.h>
#include "signal_wait.h"

enum {
    linux_futex = 202,
    wait_private = 128,
    wake_private = 129,
    wait_bitset_private = 137,
    expected_word = 7,
};
enum behavior { interrupt_wait, repeat_and_wake, change_word, edit_return };

struct trial {
    const char *name;
    unsigned operation;
    int restart, timed, onstack;
    enum behavior behavior;
    long expected_result;
    atomic_uint word, ready, handled, done;
    long result;
    int tid;
};

static struct trial trials[] = {
    {.name = "PLAIN", .operation = wait_private, .expected_result = -EINTR},
    {.name = "REPEAT", .operation = wait_private, .restart = 1, .behavior = repeat_and_wake},
    {.name = "CHANGED", .operation = wait_bitset_private, .restart = 1,
     .behavior = change_word, .expected_result = -EAGAIN},
    {.name = "RELATIVE", .operation = wait_private, .restart = 1, .timed = 1, .expected_result = -EINTR},
    {.name = "ABSOLUTE", .operation = wait_bitset_private, .restart = 1, .timed = 1, .expected_result = -EINTR},
    {.name = "EDIT", .operation = wait_private, .restart = 1, .behavior = edit_return, .expected_result = 37},
    {.name = "ALTSTACK", .operation = wait_private, .restart = 1, .onstack = 1, .behavior = repeat_and_wake},
};
static unsigned char alternate[64 * 1024];
static _Thread_local struct trial *active;
extern const char mwh_wait_instruction[], mwh_wait_return[];

static void handle_wait(int number, siginfo_t *info, void *opaque) {
    struct trial *trial = active;
    if (!trial) return;
    ucontext_t *context = opaque;
    greg_t *registers = context->uc_mcontext.gregs;
    unsigned char local;
    int onstack = (uintptr_t)&local - (uintptr_t)alternate < sizeof(alternate);
    int restart = trial->restart && !trial->timed;
    uintptr_t expected_rip = (uintptr_t)(restart ? mwh_wait_instruction : mwh_wait_return);
    if (number != SIGUSR1 || info->si_code != SI_TKILL ||
        onstack != trial->onstack ||
        (onstack && (context->uc_stack.ss_sp != alternate || context->uc_stack.ss_size != sizeof(alternate) ||
                     context->uc_stack.ss_flags != 0)) ||
        registers[REG_RAX] != (restart ? linux_futex : -EINTR) ||
        (uintptr_t)registers[REG_RIP] != expected_rip ||
        (uintptr_t)registers[REG_RDI] != (uintptr_t)&trial->word ||
        registers[REG_RSI] != (long)trial->operation || registers[REG_RDX] != expected_word ||
        !!registers[REG_R10] != trial->timed || (unsigned)registers[REG_R9] != UINT32_MAX) {
        atomic_store_explicit(&trial->handled, 99, memory_order_release);
        return;
    }
    if (trial->behavior == change_word)
        atomic_store_explicit(&trial->word, expected_word + 1, memory_order_release);
    if (trial->behavior == edit_return) {
        registers[REG_RIP] = (greg_t)(uintptr_t)mwh_wait_return;
        registers[REG_RAX] = trial->expected_result;
    }
    atomic_fetch_add_explicit(&trial->handled, 1, memory_order_release);
}

// Execute exactly one syscall site. There is no retry in the application.
static __attribute__((noinline, noclone)) long wait_once(struct trial *trial, struct timespec *limit) {
    long result;
    register struct timespec *timeout __asm__("r10") = limit;
    register long unused __asm__("r8") = 0;
    register unsigned long bitset __asm__("r9") = UINT32_MAX;
    __asm__ volatile(
        "mwh_wait_instruction:\n\t"
        "syscall\n\t"
        "mwh_wait_return:"
        : "=a"(result)
        : "a"((long)linux_futex), "D"(&trial->word), "S"((long)trial->operation), "d"((long)expected_word),
          "r"(timeout), "r"(unused), "r"(bitset)
        : "rcx", "r11", "memory", "cc");
    return result;
}

static void *worker(void *argument) {
    struct trial *trial = argument;
    active = trial;
    stack_t stack = {.ss_sp = alternate, .ss_size = sizeof(alternate)};
    if (trial->onstack && sigaltstack(&stack, NULL)) return (void *)(uintptr_t)2;
    trial->tid = gettid();
    struct timespec limit = {0};
    if (trial->timed && trial->operation == wait_bitset_private && clock_gettime(CLOCK_MONOTONIC, &limit))
        return (void *)(uintptr_t)1;
    limit.tv_sec += 5;
    atomic_store_explicit(&trial->ready, 1, memory_order_release);
    trial->result = wait_once(trial, trial->timed ? &limit : NULL);
    atomic_store_explicit(&trial->done, 1, memory_order_release);
    return NULL;
}

static int run_trial(struct trial *trial, const pthread_attr_t *attributes) {
    struct sigaction action = {0};
    action.sa_sigaction = handle_wait;
    action.sa_flags = SA_SIGINFO | (trial->restart ? SA_RESTART : 0) | (trial->onstack ? SA_ONSTACK : 0);
    if (sigemptyset(&action.sa_mask) || sigaction(SIGUSR1, &action, NULL) ||
        sigaction(SIGUSR1, NULL, &action) || !!(action.sa_flags & SA_RESTART) != trial->restart ||
        !!(action.sa_flags & SA_ONSTACK) != trial->onstack)
        return 1;
    atomic_store(&trial->word, expected_word);
    pthread_t thread;
    if (pthread_create(&thread, attributes, worker, trial) || !wait_for_value(&trial->ready, 1)) return 2;
    unsigned count = trial->behavior == repeat_and_wake ? 2 : 1;
    for (unsigned i = 1; i <= count; ++i) {
        if (!allow_worker_to_park() || pthread_kill(thread, SIGUSR1) || !wait_for_value(&trial->handled, i))
            return 3;
    }
    if (trial->behavior == repeat_and_wake) {
        if (!allow_worker_to_park() || syscall(linux_futex, &trial->word, wake_private, 1) != 1) return 4;
    }
    void *status = NULL;
    if (!wait_for_value(&trial->done, 1) || pthread_join(thread, &status) || status ||
        atomic_load(&trial->handled) != count || trial->result != trial->expected_result)
        return 5;
    printf("MWH_RESTART_%s_PASS %d %llu %ld\n", trial->name, trial->tid,
           (unsigned long long)(uintptr_t)&trial->word, trial->result);
    return 0;
}

int main(void) {
    pthread_attr_t attributes;
    if (pthread_attr_init(&attributes) || pthread_attr_setstacksize(&attributes, 256 * 1024) ||
        pthread_attr_setguardsize(&attributes, 4096)) return 1;
    for (unsigned i = 0; i < sizeof(trials) / sizeof(trials[0]); ++i) {
        int error = run_trial(&trials[i], &attributes);
        if (error) {
            printf("MWH_RESTART_FAIL %s %d %u %ld\n", trials[i].name, error,
                   atomic_load(&trials[i].handled), trials[i].result);
            return 10 * (int)(i + 1) + error;
        }
    }
    if (pthread_attr_destroy(&attributes)) return 80;
    puts("MWH_RESTART_PROBE_PASS");
    return 0;
}
