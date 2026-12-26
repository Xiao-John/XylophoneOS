// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <ucontext.h>

enum { stack_bytes = 64 * 1024, auto_disarm = 1u << 31 };
enum scenario { conventional, automatic, normal_stack, active_edit, edit_stack, ignored_edit, disabled };
static unsigned char primary[stack_bytes], secondary[stack_bytes];
static volatile sig_atomic_t mode, failures, outer_calls, inner_calls;
static volatile uintptr_t outer_sp, inner_sp;

static int use_altstack(int scenario) {
    return scenario != normal_stack && scenario != edit_stack && scenario != ignored_edit;
}

static int within(const void *address, const void *stack) {
    return (uintptr_t)address - (uintptr_t)stack < stack_bytes;
}

static int matches(const stack_t *stack, void *memory, unsigned flags) {
    return (unsigned)stack->ss_flags == flags && stack->ss_sp == memory &&
           stack->ss_size == (memory ? stack_bytes : 0);
}

static int check_stack(void *memory, unsigned flags) {
    stack_t stack;
    return !sigaltstack(NULL, &stack) && matches(&stack, memory, flags);
}

static int install(void *memory, unsigned flags) {
    stack_t stack = {.ss_sp = memory, .ss_size = memory ? stack_bytes : 0, .ss_flags = (int)flags};
    return sigaltstack(&stack, NULL);
}

static void handler(int number, siginfo_t *info, void *opaque) {
    unsigned char local;
    ucontext_t *context = opaque;
    const int inner = number == SIGUSR2;
    const int on_stack = use_altstack(mode) && mode != disabled;
    const int disarmed = mode == automatic && inner;
    const unsigned saved_flags = mode == disabled || disarmed ? SS_DISABLE :
                                 mode == automatic ? auto_disarm : 0;
    if (info->si_signo != number || within(&local, primary) != on_stack ||
        within(info, primary) != on_stack || within(context, primary) != on_stack ||
        within((void *)(uintptr_t)context->uc_mcontext.gregs[REG_RSP], primary) != inner ||
        !matches(&context->uc_stack, saved_flags == SS_DISABLE ? NULL : primary, saved_flags))
        failures = 1;
    if (mode == automatic || mode == disabled) {
        if (!check_stack(NULL, SS_DISABLE)) failures = 2;
    } else if (!check_stack(primary, on_stack ? SS_ONSTACK : 0)) failures = 3;

    if (inner) {
        inner_sp = (uintptr_t)&local;
        if (inner_sp >= outer_sp) failures = 4;
        ++inner_calls;
        return;
    }
    outer_sp = (uintptr_t)&local;
    if (mode == conventional) {
        if (install(NULL, SS_DISABLE) != -1 || errno != EPERM ||
            install(secondary, 0) != -1 || errno != EPERM) failures = 5;
    }
    if (mode == conventional || mode == automatic) {
        const sig_atomic_t before = inner_calls;
        if (raise(SIGUSR2) || inner_calls != before + 1) failures = 6;
    }
    if (mode == automatic && (install(secondary, 0) || !check_stack(secondary, 0)))
        failures = 7;
    if (mode == edit_stack || mode == active_edit) context->uc_stack.ss_sp = secondary;
    if (mode == ignored_edit) context->uc_stack.ss_size = 1;
    ++outer_calls;
}

static int exercise(enum scenario scenario) {
    mode = scenario;
    struct sigaction action = {0};
    action.sa_sigaction = handler;
    action.sa_flags = SA_SIGINFO | (use_altstack(scenario) ? SA_ONSTACK : 0);
    const sig_atomic_t before = outer_calls;
    return !sigemptyset(&action.sa_mask) && !sigaction(SIGUSR1, &action, NULL) &&
           !sigaction(SIGUSR2, &action, NULL) && !raise(SIGUSR1) && before + 1 == outer_calls && !failures;
}

static void *worker(void *unused) {
    (void)unused;
    if (!check_stack(NULL, SS_DISABLE) || install(secondary, 0) || !check_stack(secondary, 0))
        return (void *)(uintptr_t)1;
    return NULL;
}

static int isolated(void) {
    pthread_attr_t attributes;
    pthread_t thread;
    void *status = NULL;
    return !pthread_attr_init(&attributes) && !pthread_attr_setstacksize(&attributes, 256 * 1024) &&
           !pthread_attr_setguardsize(&attributes, 4096) &&
           !pthread_create(&thread, &attributes, worker, NULL) && !pthread_join(thread, &status) &&
           !status && !pthread_attr_destroy(&attributes) && check_stack(primary, 0);
}

static void ranges(const char *name) {
    printf("MWH_ALTSTACK_%s_PASS %llu %u %llu %llu\n", name,
           (unsigned long long)(uintptr_t)primary, stack_bytes,
           (unsigned long long)outer_sp, (unsigned long long)inner_sp);
}

int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "readonly")) {
        void *area = mmap(NULL, stack_bytes, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (area == MAP_FAILED || install(area, 0)) return 10;
        (void)exercise(conventional);
        return 11;
    }
    stack_t request = {.ss_sp = primary, .ss_size = 1}, previous;
    if (!check_stack(NULL, SS_DISABLE) || sigaltstack(&request, NULL) != -1 || errno != ENOMEM) return 1;
    request.ss_size = stack_bytes;
    request.ss_flags = 4;
    if (sigaltstack(&request, NULL) != -1 || errno != EINVAL) return 2;
    request.ss_flags = 0;
    if (sigaltstack(&request, &previous) || !matches(&previous, NULL, SS_DISABLE) || !isolated()) return 3;
    puts("MWH_ALTSTACK_ISOLATION_PASS");
    if (!exercise(conventional) || !check_stack(primary, 0)) return 20 + failures;
    ranges("NESTED");
    if (install(primary, auto_disarm) || !check_stack(primary, auto_disarm) ||
        !exercise(automatic) || !check_stack(primary, auto_disarm)) return 30 + failures;
    ranges("AUTODISARM");
    if (install(primary, 0) || !exercise(normal_stack) || !check_stack(primary, 0)) return 40 + failures;
    if (!exercise(active_edit) || !check_stack(primary, 0)) return 50 + failures;
    puts("MWH_ALTSTACK_ACTIVE_EDIT_REFUSED_PASS");
    if (!exercise(ignored_edit) || !check_stack(primary, 0)) return 60 + failures;
    if (!exercise(edit_stack) || !check_stack(secondary, 0)) return 70 + failures;
    puts("MWH_ALTSTACK_EDIT_PASS");
    if (install(NULL, SS_DISABLE) || !exercise(disabled) || !check_stack(NULL, SS_DISABLE) ||
        inner_calls != 2 || outer_calls != 7) return 80 + failures;
    puts("MWH_ALTSTACK_PROBE_PASS");
    return 0;
}
