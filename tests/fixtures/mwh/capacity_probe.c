// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <unistd.h>
#include "signal_wait.h"

enum { workers = 125, linux_futex = 202, wait_private = 128, wake_op_private = 133 };
struct member {
    pthread_t thread;
    unsigned index;
    int tid;
    uintptr_t tls;
    long result;
    atomic_uint handled;
};

static struct member pool[workers];
static atomic_uint ready, gates[2] = {7, 1};
static _Thread_local struct member *identity;

static void handle(int number) {
    struct member *member = identity;
    if (member && number == SIGUSR1 && member->tid == gettid())
        atomic_fetch_add_explicit(&member->handled, 1, memory_order_release);
}

static void *block(void *argument) {
    struct member *member = argument;
    identity = member;
    member->tid = gettid();
    member->tls = (uintptr_t)&identity;
    unsigned which = member->index & 1;
    atomic_fetch_add_explicit(&ready, 1, memory_order_acq_rel);
    // One call per worker. Interrupted workers have to reenter in the
    // signal return path before the single wake operation can claim them.
    member->result = syscall(linux_futex, &gates[which], wait_private, which ? 1 : 7, NULL, NULL, 0);
    return identity == member && gettid() == member->tid ? NULL : (void *)(uintptr_t)1;
}

static void *record_tid(void *argument) {
    *(int *)argument = gettid();
    return NULL;
}

static int sample(const pthread_attr_t *attributes, int *tid) {
    pthread_t thread;
    int result = pthread_create(&thread, attributes, record_tid, tid);
    if (result) return result;
    return pthread_join(thread, NULL) ? -1 : 0;
}

int main(void) {
    struct sigaction action = {0};
    action.sa_handler = handle;
    action.sa_flags = SA_RESTART;
    pthread_attr_t attributes;
    if (sigemptyset(&action.sa_mask) || sigaction(SIGUSR1, &action, NULL) ||
        pthread_attr_init(&attributes) || pthread_attr_setstacksize(&attributes, 64 * 1024) ||
        pthread_attr_setguardsize(&attributes, 4096)) return 1;
    for (unsigned i = 0; i < workers; ++i) {
        struct member *member = &pool[i];
        member->index = i;
        int error = pthread_create(&member->thread, &attributes, block, member);
        if (error) {
            printf("MWH_CAPACITY_CREATE_FAIL %u %d\n", i, error);
            return 2;
        }
    }
    if (!wait_for_value(&ready, workers) || !allow_worker_to_park()) return 3;
    for (unsigned i = 0; i < workers; ++i) {
        if (pool[i].tid <= 0 || !pool[i].tls || pool[i].tls == (uintptr_t)&identity) return 4;
        for (unsigned j = 0; j < i; ++j)
            if (pool[j].tid == pool[i].tid || pool[j].tls == pool[i].tls) return 5;
    }
    // Linux may have room for one more. The guest gate separately requires
    // EAGAIN at the ordinary application tree limit, followed by successful reuse.
    int extra_tid = 0;
    int extra = sample(&attributes, &extra_tid);
    if ((extra && extra != EAGAIN) || (extra ? extra_tid != 0 : extra_tid <= 0)) return 6;
    printf("MWH_CAPACITY_PEAK %u %d %llu %llu\n", atomic_load(&ready), extra,
           (unsigned long long)(uintptr_t)&gates[0], (unsigned long long)(uintptr_t)&gates[1]);
    const unsigned selected[] = {0, 63, workers - 1};
    for (unsigned i = 0; i < 3; ++i) {
        struct member *member = &pool[selected[i]];
        if (pthread_kill(member->thread, SIGUSR1) || !wait_for_value(&member->handled, 1)) return 7;
        if (!allow_worker_to_park()) return 8;
    }
    long count = syscall(linux_futex, &gates[0], wake_op_private, INT32_MAX, INT32_MAX, &gates[1], 0x21000000u);
    if (count != workers) {
        printf("MWH_CAPACITY_WAKE_FAIL %ld\n", count);
        return 9;
    }
    for (unsigned i = 0; i < workers; ++i) {
        struct member *member = &pool[i];
        void *status = NULL;
        if (pthread_join(member->thread, &status) || status || member->result) return 10;
        unsigned targeted = i == selected[0] || i == selected[1] || i == selected[2];
        if (atomic_load(&member->handled) != targeted) return 11;
    }
    int next = 0;
    if (sample(&attributes, &next) || next <= 0 || pthread_attr_destroy(&attributes)) return 12;
    printf("MWH_CAPACITY_RELEASE %ld %d %d %d %d\n", count,
           pool[selected[0]].tid, pool[selected[1]].tid, pool[selected[2]].tid, next);
    puts("MWH_CAPACITY_PROBE_PASS");
    return 0;
}
