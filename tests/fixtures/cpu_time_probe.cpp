// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#define _POSIX_C_SOURCE 200809L
#include <xos/sdk.hpp>
#include <xos/thread_abi.hpp>
#include <sys/times.h>
#include <sys/wait.h>
#include <time.h>
#include <stdio.h>
#include <unistd.h>

namespace {
constexpr xos::u64 sleep_ns = 100000000;
constexpr xos::u64 tick_ns = 1000000000 / CLOCKS_PER_SEC;

void burn_cpu() {
    xos::u64 value = 1;
    for (xos::u64 i = 0; i < 20000000; ++i) {
        value = value * 6364136223846793005ull + 1;
        __asm__ volatile("" : "+r"(value));
    }
}

int fail(const char* stage) {
    printf("[cpu-time] FAIL %s\n", stage);
    return 1;
}

xos::u64 own_ticks(const xos::process_cpu_time& sample) {
    return sample.user_ns / tick_ns + sample.system_ns / tick_ns;
}

bool between(clock_t observed, xos::u64 low, xos::u64 high) {
    const auto value = static_cast<xos::u64>(observed);
    return observed != static_cast<clock_t>(-1) && value >= low && value <= high;
}
}

int main() {
    xos::process_cpu_time before{}, busy{}, slept{};
    const auto status = xos::sdk::cpu_time(before);
    if (status != 0 || before.resolution_ns == 0) {
        printf("[cpu-time] initial_status=%lld\n", static_cast<long long>(status));
        return fail("calibrated_counter");
    }
    burn_cpu();
    if (xos::sdk::cpu_time(busy) != 0 || busy.user_ns <= before.user_ns ||
        busy.system_ns <= before.system_ns || busy.thread_user_ns != busy.user_ns ||
        busy.thread_system_ns != busy.system_ns || busy.resolution_ns != before.resolution_ns)
        return fail("process_and_thread_cpu");
    printf("[cpu-time] busy_user_ns=%llu busy_system_ns=%llu resolution_ns=%llu\n",
           static_cast<unsigned long long>(busy.user_ns - before.user_ns),
           static_cast<unsigned long long>(busy.system_ns - before.system_ns),
           static_cast<unsigned long long>(busy.resolution_ns));
    if (xos::sdk::syscall(xos::sys_sleep_until, busy.elapsed_ns + sleep_ns) != 0 ||
        xos::sdk::cpu_time(slept) != 0 || slept.elapsed_ns < busy.elapsed_ns ||
        slept.user_ns < busy.user_ns || slept.system_ns < busy.system_ns)
        return fail("sleep_query");
    const auto elapsed = slept.elapsed_ns - busy.elapsed_ns;
    const auto cpu = slept.user_ns - busy.user_ns + slept.system_ns - busy.system_ns;
    if (elapsed < sleep_ns || cpu >= elapsed / 2) return fail("sleep_not_cpu");
    printf("[cpu-time] sleep_elapsed_ns=%llu sleep_cpu_ns=%llu\n",
           static_cast<unsigned long long>(elapsed), static_cast<unsigned long long>(cpu));

    int completed[2]{};
    if (pipe(completed) != 0) return fail("child_pipe");
    const pid_t child = fork();
    if (child < 0) return fail("fork");
    if (child == 0) {
        if (close(completed[0]) != 0) _exit(2);
        burn_cpu();
        _exit(write(completed[1], "x", 1) == 1 ? 0 : 3);
    }
    char witness{};
    if (close(completed[1]) != 0 || read(completed[0], &witness, 1) != 1 ||
        witness != 'x' || close(completed[0]) != 0) return fail("child_work");
    xos::process_cpu_time pending{}, reaped{}, final{};
    if (xos::sdk::cpu_time(pending) != 0 || pending.child_user_ns != slept.child_user_ns ||
        pending.child_system_ns != slept.child_system_ns) return fail("child_before_wait");
    int outcome{};
    if (waitpid(child, &outcome, 0) != child || !WIFEXITED(outcome) || WEXITSTATUS(outcome) != 0 ||
        xos::sdk::cpu_time(reaped) != 0 || reaped.child_user_ns <= pending.child_user_ns ||
        reaped.child_system_ns <= pending.child_system_ns) return fail("child_after_wait");
    if (waitpid(child, &outcome, WNOHANG) != -1) return fail("child_wait_twice");

    tms totals{};
    const clock_t wall_ticks = times(&totals);
    const clock_t process_ticks = clock();
    if (sysconf(_SC_CLK_TCK) != CLOCKS_PER_SEC || xos::sdk::cpu_time(final) != 0 ||
        final.child_user_ns != reaped.child_user_ns || final.child_system_ns != reaped.child_system_ns ||
        totals.tms_cutime != static_cast<clock_t>(reaped.child_user_ns / tick_ns) ||
        totals.tms_cstime != static_cast<clock_t>(reaped.child_system_ns / tick_ns))
        return fail("times_child_attribution");
    if (!between(wall_ticks, reaped.elapsed_ns / tick_ns, final.elapsed_ns / tick_ns) ||
        !between(totals.tms_utime, reaped.user_ns / tick_ns, final.user_ns / tick_ns) ||
        !between(totals.tms_stime, reaped.system_ns / tick_ns, final.system_ns / tick_ns) ||
        !between(process_ticks, own_ticks(reaped), own_ticks(final))) return fail("times_clock_bridge");
    printf("[cpu-time] waited_child_user_ns=%llu waited_child_system_ns=%llu\n",
           static_cast<unsigned long long>(reaped.child_user_ns - pending.child_user_ns),
           static_cast<unsigned long long>(reaped.child_system_ns - pending.child_system_ns));
    puts("[cpu-time] process_thread_sleep_wait_times_clock=PASS");
    return 0;
}
