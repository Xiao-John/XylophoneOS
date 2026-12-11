// SPDX-License-Identifier: Apache-2.0
#include <signal.h>
#include <stdio.h>
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

static volatile sig_atomic_t failures, user_calls, nested_calls, plain_calls;
static volatile sig_atomic_t mode, sender_pid;

enum {
    from_kill,
    from_unblock,
    edit_context,
};
enum { linux_x86_64_tgkill = 234 };

static unsigned read_mxcsr(void) {
    unsigned value;
    __asm__ volatile("stmxcsr %0" : "=m"(value));
    return value;
}

static void write_mxcsr(unsigned value) {
    __asm__ volatile("ldmxcsr %0" : : "m"(value));
}

static void nested_handler(int number) {
    sigset_t current;
    if (number != SIGUSR2 || sigprocmask(SIG_SETMASK, NULL, &current) ||
        sigismember(&current, SIGUSR1) != 1 || sigismember(&current, SIGUSR2) != 1)
        ++failures;
    ++nested_calls;
}

static void plain_handler(int number) {
    if (number != SIGUSR2) ++failures;
    ++plain_calls;
}

static void user_handler(int number, siginfo_t *info, void *opaque) {
    const int expected_code = mode == from_kill ? SI_USER : SI_TKILL;
    sigset_t current;
    if (number != SIGUSR1 || info->si_signo != number || info->si_code != expected_code ||
        info->si_pid != sender_pid || sigprocmask(SIG_SETMASK, NULL, &current) ||
        sigismember(&current, SIGUSR1) != 1 || sigismember(&current, SIGTERM) != 1)
        ++failures;
    ++user_calls;
    if (mode != edit_context) return;

    ucontext_t *context = opaque;
    if ((read_mxcsr() & 0x6000u) != 0 || raise(SIGUSR2) || nested_calls != 1 ||
        !context->uc_mcontext.fpregs || sigaddset(&context->uc_sigmask, SIGWINCH)) {
        ++failures;
        return;
    }
    context->uc_mcontext.gregs[REG_RAX] = 37;
    struct _libc_fpstate *fp = context->uc_mcontext.fpregs;
    if ((fp->mxcsr & 0x6000u) != 0x2000u) ++failures;
    fp->mxcsr = (fp->mxcsr & ~0x6000u) | 0x4000u;
}

static int boundary_signals(void) {
    sender_pid = getpid();
    struct sigaction action = {0};
    action.sa_sigaction = user_handler;
    action.sa_flags = SA_SIGINFO;
    if (sigemptyset(&action.sa_mask) || sigaddset(&action.sa_mask, SIGTERM) ||
        sigaction(SIGUSR1, &action, NULL))
        return 1;

    if (kill(sender_pid, 0) || kill(sender_pid, SIGUSR1) || user_calls != 1 || failures)
        return 2;
    puts("MWH_SIGNAL_KILL_PASS");

    mode = from_unblock;
    sigset_t set, pending;
    if (sigemptyset(&set) || sigaddset(&set, SIGUSR1) ||
        sigprocmask(SIG_BLOCK, &set, NULL) || raise(SIGUSR1) || raise(SIGUSR1) ||
        user_calls != 1 || sigpending(&pending) || sigismember(&pending, SIGUSR1) != 1 ||
        sigprocmask(SIG_UNBLOCK, &set, NULL) || user_calls != 2 || failures ||
        sigpending(&pending) || sigismember(&pending, SIGUSR1))
        return 3;
    puts("MWH_SIGNAL_PENDING_PASS");

    action = (struct sigaction){0};
    action.sa_handler = nested_handler;
    if (sigemptyset(&action.sa_mask) || sigaction(SIGUSR2, &action, NULL))
        return 4;
    const long tid = gettid();
    if (tid <= 0) return 5;

    mode = edit_context;
    const unsigned saved = read_mxcsr();
    write_mxcsr((saved & ~0x6000u) | 0x2000u);
    const long result = syscall(linux_x86_64_tgkill, (long)sender_pid, tid, (long)SIGUSR1);
    const unsigned resumed = read_mxcsr();
    write_mxcsr(saved);
    if (result != 37 || (resumed & 0x6000u) != 0x4000u || user_calls != 3 ||
        nested_calls != 1 || failures || sigprocmask(SIG_SETMASK, NULL, &pending) ||
        sigismember(&pending, SIGWINCH) != 1 || sigismember(&pending, SIGUSR1) ||
        sigismember(&pending, SIGUSR2) || sigismember(&pending, SIGTERM))
        return 6;
    puts("MWH_SIGNAL_CONTEXT_PASS");

    action = (struct sigaction){0};
    action.sa_handler = plain_handler;
    action.sa_flags = SA_RESETHAND;
    if (sigemptyset(&action.sa_mask) || sigaction(SIGUSR2, &action, NULL) ||
        raise(SIGUSR2) || plain_calls != 1 || failures ||
        sigaction(SIGUSR2, NULL, &action) || action.sa_handler != SIG_DFL)
        return 7;
    puts("MWH_SIGNAL_RESETHAND_PASS");
    puts("MWH_SIGNAL_PROBE_PASS");
    return 0;
}

enum { linux_x86_64_futex = 202, futex_wait_private = 128 };
#define ASYNC_REGISTER_VALUE 0x2468ace013579bdfULL

struct async_worker_state {
    atomic_uint ready;
    atomic_uint handled;
    atomic_int wait_word;
    int tid;
    int wait;
};

static _Thread_local struct async_worker_state *active_async_worker;
static atomic_uint wrong_async_thread;
extern const char mwh_async_loop_begin[], mwh_async_loop_end[];

static void async_handler(int number, siginfo_t *info, void *opaque) {
    struct async_worker_state *state = active_async_worker;
    if (!state) {
        atomic_store_explicit(&wrong_async_thread, 1, memory_order_relaxed);
        return;
    }
    int valid = number == SIGUSR1 && info->si_signo == SIGUSR1 &&
                info->si_code == SI_TKILL && info->si_pid == sender_pid &&
                atomic_load_explicit(&state->handled, memory_order_relaxed) == 0;
    if (!state->wait) {
        const ucontext_t *context = opaque;
        const uintptr_t rip = context->uc_mcontext.gregs[REG_RIP];
        valid = valid && rip >= (uintptr_t)mwh_async_loop_begin &&
                rip < (uintptr_t)mwh_async_loop_end &&
                (uint64_t)context->uc_mcontext.gregs[REG_RAX] == ASYNC_REGISTER_VALUE;
    }
    atomic_store_explicit(&state->handled, valid ? 1 : 2, memory_order_release);
}

static __attribute__((noinline, noclone)) int async_user_loop(struct async_worker_state *state) {
    uint64_t integer, floating;
    /* Every instruction after readiness and before observing the handler is
       ordinary user code. The bound lets a missing signal fail the fixture. */
    __asm__ volatile(
        "movabs %[sentinel], %%rax\n\t"
        "movq %%rax, %%xmm0\n\t"
        "movl $0x80000000, %%r9d\n\t"
        "movl $1, %[ready]\n\t"
        "mwh_async_loop_begin:\n\t"
        "cmpl $0, %[handled]\n\t"
        "jne mwh_async_loop_end\n\t"
        "dec %%r9d\n\t"
        "jnz mwh_async_loop_begin\n\t"
        "mwh_async_loop_end:\n\t"
        "movq %%xmm0, %[floating]"
        : "=&a"(integer), [floating] "=&r"(floating), [ready] "+m"(state->ready)
        : [handled] "m"(state->handled), [sentinel] "i"(ASYNC_REGISTER_VALUE)
        : "r9", "xmm0", "cc", "memory");
    return integer == ASYNC_REGISTER_VALUE && floating == ASYNC_REGISTER_VALUE &&
           atomic_load_explicit(&state->handled, memory_order_acquire) == 1;
}

static void *async_worker(void *argument) {
    struct async_worker_state *state = argument;
    sigset_t mask;
    active_async_worker = state;
    state->tid = gettid();
    if (state->tid <= 0 || sigemptyset(&mask) || sigaddset(&mask, SIGUSR1) ||
        pthread_sigmask(SIG_UNBLOCK, &mask, NULL)) {
        atomic_store_explicit(&state->ready, 2, memory_order_release);
        return (void *)(uintptr_t)1;
    }
    if (!state->wait)
        return async_user_loop(state) ? NULL : (void *)(uintptr_t)2;

    const struct timespec limit = { .tv_sec = 5 };
    atomic_store_explicit(&state->ready, 1, memory_order_release);
    errno = 0;
    const long result = syscall(linux_x86_64_futex, &state->wait_word,
                                futex_wait_private, 0, &limit, NULL, 0);
    return result == -1 && errno == EINTR &&
           atomic_load_explicit(&state->handled, memory_order_acquire) == 1
        ? NULL : (void *)(uintptr_t)3;
}

static uint64_t monotonic_ns(void) {
    struct timespec time;
    if (clock_gettime(CLOCK_MONOTONIC, &time)) return 0;
    return (uint64_t)time.tv_sec * 1000000000 + time.tv_nsec;
}

static int wait_for_worker(const struct async_worker_state *state) {
    const uint64_t start = monotonic_ns();
    if (!start) return 0;
    for (;;) {
        unsigned phase = atomic_load_explicit(&state->ready, memory_order_acquire);
        if (phase) return phase == 1;
        const uint64_t now = monotonic_ns();
        if (!now || now - start >= 3000000000ULL) return 0;
    }
}

static int allow_worker_to_park(void) {
    const uint64_t start = monotonic_ns();
    if (!start) return 0;
    for (;;) {
        /* The guest runner independently requires a successful park on the
           exact fixture word before it accepts the interruption. */
        for (unsigned spin = 0; spin < 32768; ++spin) __asm__ volatile("pause");
        const uint64_t now = monotonic_ns();
        if (!now) return 0;
        if (now - start >= 150000000ULL) return 1;
    }
}

static int async_phase(const pthread_attr_t *attributes, int wait) {
    struct async_worker_state state = { .wait = wait };
    pthread_t thread;
    if (pthread_create(&thread, attributes, async_worker, &state)) return 1;
    int signalled = wait_for_worker(&state) && (!wait || allow_worker_to_park()) &&
                    pthread_kill(thread, SIGUSR1) == 0;
    void *result = NULL;
    if (pthread_join(thread, &result) || !signalled || result ||
        atomic_load_explicit(&wrong_async_thread, memory_order_relaxed))
        return 2;
    sigset_t observed;
    if (pthread_sigmask(SIG_SETMASK, NULL, &observed) || sigismember(&observed, SIGUSR1) != 1)
        return 3;
    printf("MWH_ASYNC_SIGNAL_%s_TID %d\n", wait ? "WAIT" : "RUNNING", state.tid);
    if (wait) {
        printf("MWH_ASYNC_SIGNAL_WAIT_ADDRESS %llu\n", (unsigned long long)(uintptr_t)&state.wait_word);
        puts("MWH_ASYNC_SIGNAL_WAIT_PASS");
    } else {
        puts("MWH_ASYNC_SIGNAL_RUNNING_PASS");
    }
    return 0;
}

static int asynchronous_signals(void) {
    sender_pid = getpid();
    struct sigaction action = {0};
    action.sa_sigaction = async_handler;
    action.sa_flags = SA_SIGINFO;
    sigset_t blocked;
    pthread_attr_t attributes;
    if (sigemptyset(&action.sa_mask) || sigaction(SIGUSR1, &action, NULL) ||
        sigemptyset(&blocked) || sigaddset(&blocked, SIGUSR1) ||
        pthread_sigmask(SIG_BLOCK, &blocked, NULL) || pthread_attr_init(&attributes) ||
        pthread_attr_setstacksize(&attributes, 256 * 1024) ||
        pthread_attr_setguardsize(&attributes, 4096))
        return 20;
    int error = async_phase(&attributes, 0);
    if (error) return 20 + error;
    error = async_phase(&attributes, 1);
    if (error) return 24 + error;
    if (pthread_attr_destroy(&attributes)) return 28;
    puts("MWH_ASYNC_SIGNAL_PROBE_PASS");
    return 0;
}

int main(int argc, char **argv) {
    if (argc == 1) return boundary_signals();
    if (argc == 2 && !strcmp(argv[1], "async")) return asynchronous_signals();
    return 29;
}
