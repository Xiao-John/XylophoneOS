// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Fixed, independent integer work. Report user CPU time and guest wall ticks
// in one write so concurrently completing children cannot splice the record.
#include <xos/sdk.hpp>
#include <xos/thread_abi.hpp>

extern "C" int xos_user_main(const xos::startup_info*) {
    using namespace xos;
    process_cpu_time before{}, after{};
    if (sdk::cpu_time(before)) return 1;
    const i64 start = sdk::syscall(sys_clock_monotonic);
    u64 value = 1;
    for (u64 i = 0; i < 1'000'000'000; ++i) {
        value ^= value << 13;
        value ^= value >> 7;
        value ^= value << 17;
    }
    const i64 end = sdk::syscall(sys_clock_monotonic);
    if (sdk::cpu_time(after) || start < 0 || end <= start || after.user_ns <= before.user_ns) return 2;
    char line[128] = "XEW_CPU";
    u32 used = 7;
    auto append = [&](u64 n) {
        line[used++] = ' ';
        u64 scale = 1;
        while (n / scale >= 10) scale *= 10;
        for (; scale; scale /= 10) line[used++] = static_cast<char>('0' + n / scale % 10);
    };
    append(sdk::pid());
    append(value);
    append(after.user_ns - before.user_ns);
    append(static_cast<u64>(start));
    append(static_cast<u64>(end));
    line[used++] = '\n';
    return sdk::write(1, line, used) == used ? 0 : 3;
}
