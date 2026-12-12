// SPDX-License-Identifier: Apache-2.0
#include <signal.h>
#include <stdio.h>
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

int main(void) {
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
