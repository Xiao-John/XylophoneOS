// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <unistd.h>
#include "signal_wait.h"

enum { linux_futex = 202, wait_private = 128, wake_op_private = 133, wake_bitset_private = 138 };
enum scenario { match, miss, same, negative, first_shared, second_shared };
struct waiter {
    atomic_uint *address;
    int shared, tid;
    atomic_uint ready, done;
    long result;
};
struct pair { atomic_uint words[2]; };
static struct pair pairs[6];
static atomic_uint handled;
static const unsigned read_only = 7;

static void handle(int number) {
    if (number == SIGUSR1) atomic_fetch_add_explicit(&handled, 1, memory_order_release);
}

static void *wait_once(void *opaque) {
    struct waiter *waiter = opaque;
    waiter->tid = gettid();
    unsigned expected = atomic_load(waiter->address);
    atomic_store_explicit(&waiter->ready, 1, memory_order_release);
    waiter->result = syscall(linux_futex, waiter->address, waiter->shared ? 0 : wait_private,
                             expected, NULL, NULL, 0);
    atomic_store_explicit(&waiter->done, 1, memory_order_release);
    return NULL;
}

static long update(atomic_uint *first, const void *second, int a, int b, unsigned code) {
    return syscall(linux_futex, first, wake_op_private, a, b, second, code);
}

static int arithmetic(void) {
    atomic_uint first = 0, second = 0;
    static const struct { unsigned before, code, after; int error; } cases[] = {
        {3, 0x000ff000u, 255, 0},              // SET
        {0, 0x10fff000u, UINT32_MAX, 0},          // ADD -1
        {UINT32_MAX, 0x10001000u, 0, 0},          // wrapping ADD
        {7, 0x21800000u, 0xfffff807u, 0},      // OR -2048
        {7, 0x30003000u, 4, 0},                // ANDN
        {7, 0x40006000u, 1, 0},                // XOR
        {0, 0x8001f000u, 0x80000000u, 0},      // shifted SET
        {3, 0x16003000u, 6, ENOSYS},           // valid update before bad comparison
        {3, 0x51001000u, 3, ENOSYS},           // invalid operation
    };
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        atomic_store(&second, cases[i].before);
        long result = update(&first, &second, 1, 1, cases[i].code);
        if (result != (cases[i].error ? -1 : 0) || (cases[i].error && errno != cases[i].error) ||
            atomic_load(&second) != cases[i].after) return (int)i + 1;
    }
    if (update(&first, (const char *)&second + 1, 1, 1, 0) != -1 || errno != EINVAL ||
        syscall(linux_futex, &first, wake_bitset_private, 1, 0, NULL, 0) != -1 || errno != EINVAL)
        return 10;
    puts("MWH_WAKE_OP_ARITHMETIC_PASS");
    return 0;
}

static int run(enum scenario mode, const char *name, const pthread_attr_t *attributes) {
    atomic_uint *first = &pairs[mode].words[0];
    atomic_uint *second = mode == same ? first : &pairs[mode].words[1];
    atomic_store(first, 7);
    atomic_store(second, mode == miss ? 0u : mode == negative ? UINT32_MAX : 7u);
    struct waiter waiters[2] = {{.address = first, .shared = mode == first_shared},
                                {.address = second, .shared = mode == second_shared}};
    pthread_t threads[2];
    for (int i = 0; i < 2; ++i)
        if (pthread_create(&threads[i], attributes, wait_once, &waiters[i]) ||
            !wait_for_value(&waiters[i].ready, 1)) return 1;
    if (!allow_worker_to_park()) return 2;
    if (mode == match) {
        // Read-only update failure cannot wake the first queue. The first
        // worker must still receive the signal, restart and be woken below.
        if (update(first, &read_only, 1, 1, 0) != -1 || errno != EFAULT ||
            pthread_kill(threads[0], SIGUSR1) || !wait_for_value(&handled, 1) ||
            !allow_worker_to_park()) return 3;
    }
    // The traced operation is OR 0, CMP_NE 0 with limits 1 and INT32_MAX.
    unsigned code = mode == same ? 0x10fff007u : mode == negative ? 0x02002000u : 0x21000000u;
    long count = update(first, second, mode == same ? 0 : 1, mode == same ? -1 : INT32_MAX, code);
    unsigned value = atomic_load(second);
    if (count != (mode == miss || mode == first_shared || mode == second_shared ? 1 : 2) ||
        value != (mode == same ? 6u : mode == negative ? 2u : mode == miss ? 0u : 7u)) return 4;
    if (mode == miss && syscall(linux_futex, second, wake_bitset_private, 1, 0, NULL, 0x80) != 1) return 5;
    if ((mode == first_shared || mode == second_shared) &&
        syscall(linux_futex, mode == first_shared ? first : second, 1, 0) != 1) return 6;
    for (int i = 0; i < 2; ++i) {
        void *status = NULL;
        if (!wait_for_value(&waiters[i].done, 1) || pthread_join(threads[i], &status) ||
            status || waiters[i].result != 0) return 7;
    }
    printf("MWH_WAKE_OP_%s_PASS %d %d %llu %llu %ld %u\n", name, waiters[0].tid, waiters[1].tid,
           (unsigned long long)(uintptr_t)first, (unsigned long long)(uintptr_t)second, count, value);
    return 0;
}

int main(void) {
    int error = arithmetic();
    if (error) return error;
    struct sigaction action = {0};
    action.sa_handler = handle;
    action.sa_flags = SA_RESTART;
    pthread_attr_t attributes;
    if (sigemptyset(&action.sa_mask) || sigaction(SIGUSR1, &action, NULL) ||
        pthread_attr_init(&attributes) || pthread_attr_setstacksize(&attributes, 256 * 1024) ||
        pthread_attr_setguardsize(&attributes, 4096)) return 11;
    const char *names[] = {"MATCH", "MISS", "SAME", "NEGATIVE", "FIRST_SHARED", "SECOND_SHARED"};
    for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
        error = run((enum scenario)i, names[i], &attributes);
        if (error) {
            printf("MWH_WAKE_OP_FAIL %s %d\n", names[i], error);
            return 20 + (int)i * 10 + error;
        }
    }
    if (pthread_attr_destroy(&attributes) || atomic_load(&handled) != 1) return 90;
    puts("MWH_WAKE_OP_PROBE_PASS");
    return 0;
}
