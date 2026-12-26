// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <stdatomic.h>
#include <stdint.h>
#include <time.h>

static uint64_t monotonic_ns(void) {
    struct timespec time;
    if (clock_gettime(CLOCK_MONOTONIC, &time)) return 0;
    return (uint64_t)time.tv_sec * 1000000000 + time.tv_nsec;
}

static int wait_for_value(const atomic_uint *value, unsigned expected) {
    const uint64_t start = monotonic_ns();
    if (!start) return 0;
    for (;;) {
        unsigned phase = atomic_load_explicit(value, memory_order_acquire);
        if (phase >= expected) return phase == expected;
        const uint64_t now = monotonic_ns();
        if (!now || now - start >= 3000000000ULL) return 0;
    }
}

static int allow_worker_to_park(void) {
    const uint64_t start = monotonic_ns();
    if (!start) return 0;
    for (;;) {
        // The runner independently requires a park on this fixture's word.
        for (unsigned spin = 0; spin < 32768; ++spin) __asm__ volatile("pause");
        const uint64_t now = monotonic_ns();
        if (!now) return 0;
        if (now - start >= 150000000ULL) return 1;
    }
}
