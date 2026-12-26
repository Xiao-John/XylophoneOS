// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/resource_observation.hpp>
#include <xos/thread_abi.hpp>

namespace {
using namespace xos;
using namespace xos::sdk;

template <u64 size>
int report(const char (&line)[size], int status) {
    return write(1, line, size - 1) == static_cast<i64>(size - 1) ? status : 1;
}
}

extern "C" int xos_user_main(const xos::startup_info*) {
    using namespace xos;
    using namespace xos::sdk;
    const i64 clock = syscall(sys_clock_monotonic);
    if (clock <= 0) return report("F20_OBSERVATION_FAIL clock\n", 1);
    const auto now = static_cast<u64>(clock);
    constexpr u64 second_ns = 1000000000;

    const auto baseline = collect_resource_observation(now + second_ns);
    if (!baseline.limits.get() || !baseline.vma.get() || !baseline.budget.get() || !baseline.caller.get())
        return report("F20_OBSERVATION_FAIL initial\n", 1);
    const auto initial_bytes = baseline.vma.get()->anonymous_reserved_bytes;
    const auto initial_count = baseline.vma.get()->anonymous_used;

    const i64 address = vm_reserve(0, vm_page_size);
    if (address <= 0) return report("F20_OBSERVATION_FAIL reserve\n", 1);

    // Use a deadline that was already reached. The other queries still run.
    const auto reserved = collect_resource_observation(now);
    if (vm_change(vm_operation::unmap, static_cast<u64>(address), vm_page_size) != 0)
        return report("F20_OBSERVATION_FAIL unmap\n", 1);
    if (!reserved.limits.get() || !reserved.budget.get() || !reserved.vma.get() ||
        reserved.vma.get()->anonymous_used != initial_count + 1 ||
        reserved.vma.get()->anonymous_reserved_bytes != initial_bytes + vm_page_size ||
        reserved.caller.state() != resource_observation_state::query_failed ||
        reserved.caller.result() != static_cast<i64>(observe_native::result::deadline))
        return report("F20_OBSERVATION_FAIL reserve_or_deadline_observation\n", 1);

    const i64 final_clock = syscall(sys_clock_monotonic);
    if (final_clock <= 0) return report("F20_OBSERVATION_FAIL final_clock\n", 1);
    const auto after = collect_resource_observation(static_cast<u64>(final_clock) + second_ns);
    if (!after.limits.get() || !after.vma.get() || !after.budget.get() || !after.caller.get() ||
        after.vma.get()->anonymous_used != initial_count ||
        after.vma.get()->anonymous_reserved_bytes != initial_bytes ||
        after.limits.get()->owned_pages != baseline.limits.get()->owned_pages)
        return report("F20_OBSERVATION_FAIL recovery\n", 1);

    return report("F20_OBSERVATION_OK native_resources vma_change deadline recovery\n", 0);
}
