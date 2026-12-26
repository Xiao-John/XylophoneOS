/* SPDX-License-Identifier: LicenseRef-MITNC-1.0 */
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <errno.h>
#include <string.h>
#include <signal.h>
#include <time.h>

static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t condition = PTHREAD_COND_INITIALIZER;
static pthread_mutex_t robust_mutex;
static atomic_int entered;
static atomic_int join_announced;
static int ready, released, shared;
static _Thread_local int tls_value = 17;

static void *contended_worker(void *argument) {
    (void)argument;
    sigset_t mask;
    if (pthread_sigmask(SIG_SETMASK, 0, &mask) || sigismember(&mask, SIGUSR1) != 1)
        return (void *)(uintptr_t)10;
    sigset_t unblocked;
    if (sigemptyset(&unblocked) || sigaddset(&unblocked, SIGUSR1) ||
        pthread_sigmask(SIG_UNBLOCK, &unblocked, 0) ||
        pthread_sigmask(SIG_SETMASK, 0, &mask) || sigismember(&mask, SIGUSR1) != 0)
        return (void *)(uintptr_t)11;
    if (tls_value != 17) return (void *)(uintptr_t)1;
    tls_value = 91;
    atomic_store_explicit(&entered, 1, memory_order_release);
    if (pthread_mutex_lock(&mutex)) return (void *)(uintptr_t)2;
    if (shared != 123 || tls_value != 91) return (void *)(uintptr_t)3;
    shared = 456;
    if (pthread_mutex_unlock(&mutex)) return (void *)(uintptr_t)4;
    return (void *)(uintptr_t)0x12345;
}
static void *condition_worker(void *argument) {
    (void)argument;
    if (pthread_mutex_lock(&mutex)) return (void *)(uintptr_t)5;
    ready = 1;
    if (pthread_cond_signal(&condition)) return (void *)(uintptr_t)6;
    while (!released)
        if (pthread_cond_wait(&condition, &mutex)) return (void *)(uintptr_t)7;
    shared += 1;
    if (pthread_mutex_unlock(&mutex)) return (void *)(uintptr_t)8;
    return (void *)(uintptr_t)0x6789a;
}
static void *robust_worker(void *argument) {
    (void)argument;
    if (pthread_mutex_lock(&robust_mutex)) return (void *)(uintptr_t)9;
    /* Normal pthread return while owning a robust lock requires owner death. */
    return (void *)(uintptr_t)0xabcde;
}
static void *join_worker(void *argument) {
    (void)argument;
    while (!atomic_load_explicit(&join_announced, memory_order_acquire)) {}
    struct timespec deadline;
    if (clock_gettime(CLOCK_REALTIME, &deadline)) return (void *)(uintptr_t)12;
    deadline.tv_nsec += 500000000;
    if (deadline.tv_nsec >= 1000000000) {
        deadline.tv_nsec -= 1000000000;
        ++deadline.tv_sec;
    }
    if (pthread_mutex_lock(&mutex)) return (void *)(uintptr_t)13;
    int result;
    do {
        result = pthread_cond_timedwait(&condition, &mutex, &deadline);
    } while (!result);
    if (result != ETIMEDOUT || pthread_mutex_unlock(&mutex)) return (void *)(uintptr_t)14;
    return (void *)(uintptr_t)0xdefab;
}
static int fail(const char *operation, int code) {
    printf("MWH_PTHREAD_FAIL %s code=%d\n", operation, code);
    return 93;
}
#define CHECK(call) do { int result = (call); if (result) return fail(#call, result); } while (0)
int main(void) {
    pthread_attr_t attributes;
    pthread_t thread;
    void *value = 0;
    CHECK(pthread_attr_init(&attributes));
    /* Explicit consumer budget, independent of the modern OS capacity target. */
    CHECK(pthread_attr_setstacksize(&attributes, 256 * 1024));
    CHECK(pthread_attr_setguardsize(&attributes, 4096));
    /* Bind successful kernel parks to these real glibc objects in the runner. */
    printf("MWH_PTHREAD_MUTEX_RANGE %llu %zu\n",
           (unsigned long long)(uintptr_t)&mutex, sizeof(mutex));
    printf("MWH_PTHREAD_CONDITION_RANGE %llu %zu\n",
           (unsigned long long)(uintptr_t)&condition, sizeof(condition));
    sigset_t blocked, old_mask, observed;
    CHECK(sigemptyset(&blocked));
    CHECK(sigaddset(&blocked, SIGUSR1));
    CHECK(pthread_sigmask(SIG_BLOCK, &blocked, &old_mask));
    CHECK(pthread_mutex_lock(&mutex));
    shared = 123;
    CHECK(pthread_create(&thread, &attributes, contended_worker, 0));
    while (!atomic_load_explicit(&entered, memory_order_acquire)) {}
    for (volatile unsigned int i = 0; i < 2000000; ++i) {}
    CHECK(pthread_mutex_unlock(&mutex));
    CHECK(pthread_join(thread, &value));
    if (value != (void *)(uintptr_t)0x12345 || shared != 456 || tls_value != 17)
        return fail("mutex/TLS/return", 1);
    CHECK(pthread_sigmask(SIG_SETMASK, 0, &observed));
    if (sigismember(&observed, SIGUSR1) != 1) return fail("parent signal mask isolation", 4);
    CHECK(pthread_sigmask(SIG_SETMASK, &old_mask, 0));
    puts("MWH_PTHREAD_SIGNAL_MASK_PASS");
    puts("MWH_PTHREAD_MUTEX_TLS_JOIN_PASS");

    CHECK(pthread_mutex_lock(&mutex));
    CHECK(pthread_create(&thread, &attributes, condition_worker, 0));
    while (!ready) CHECK(pthread_cond_wait(&condition, &mutex));
    released = 1;
    CHECK(pthread_cond_signal(&condition));
    CHECK(pthread_mutex_unlock(&mutex));
    CHECK(pthread_join(thread, &value));
    if (value != (void *)(uintptr_t)0x6789a || shared != 457)
        return fail("condition/return", 2);
    puts("MWH_PTHREAD_CONDITION_JOIN_PASS");

    struct timespec deadline;
    CHECK(clock_gettime(CLOCK_REALTIME, &deadline));
    deadline.tv_nsec += 2000000;
    if (deadline.tv_nsec >= 1000000000) {
        deadline.tv_nsec -= 1000000000;
        ++deadline.tv_sec;
    }
    CHECK(pthread_mutex_lock(&mutex));
    int timed_result = pthread_cond_timedwait(&condition, &mutex, &deadline);
    if (timed_result != ETIMEDOUT) return fail("condition timeout", timed_result);
    CHECK(pthread_mutex_unlock(&mutex));
    puts("MWH_PTHREAD_CONDITION_TIMEOUT_PASS");

    /* The runner requires an actual successful park on this child's TID word.
       Missing the bounded window is a failed qualification, never a false pass. */
    CHECK(pthread_create(&thread, &attributes, join_worker, 0));
    atomic_store_explicit(&join_announced, 1, memory_order_release);
    CHECK(pthread_join(thread, &value));
    if (value != (void *)(uintptr_t)0xdefab) return fail("blocking join", 5);
    puts("MWH_PTHREAD_BLOCKING_JOIN_PASS");

    pthread_mutexattr_t robust_attributes;
    CHECK(pthread_mutexattr_init(&robust_attributes));
    CHECK(pthread_mutexattr_setrobust(&robust_attributes, PTHREAD_MUTEX_ROBUST));
    CHECK(pthread_mutex_init(&robust_mutex, &robust_attributes));
    CHECK(pthread_create(&thread, &attributes, robust_worker, 0));
    CHECK(pthread_join(thread, &value));
    if (value != (void *)(uintptr_t)0xabcde) return fail("robust owner return", 3);
    int result = pthread_mutex_lock(&robust_mutex);
    if (result != EOWNERDEAD) return fail("robust owner death", result);
    CHECK(pthread_mutex_consistent(&robust_mutex));
    CHECK(pthread_mutex_unlock(&robust_mutex));
    CHECK(pthread_mutex_destroy(&robust_mutex));
    CHECK(pthread_mutexattr_destroy(&robust_attributes));
    CHECK(pthread_attr_destroy(&attributes));
    CHECK(pthread_cond_destroy(&condition));
    CHECK(pthread_mutex_destroy(&mutex));
    puts("MWH_PTHREAD_ROBUST_OWNER_DEATH_PASS");
    puts("MWH_PTHREAD_PASS");
    return 0;
}
