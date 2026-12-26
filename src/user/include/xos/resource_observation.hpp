// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/sdk.hpp>
#include <xos/vm.hpp>

namespace xos::sdk {
enum class resource_observation_state { observed, query_failed, malformed_response };

template <typename Snapshot>
class resource_observation_field {
public:
    resource_observation_field(i64 result, const Snapshot& response, bool valid)
        : result_(result), state_(result != 0 ? resource_observation_state::query_failed :
                                  valid ? resource_observation_state::observed :
                                          resource_observation_state::malformed_response) {
        if (state_ == resource_observation_state::observed) snapshot_ = response;
    }

    resource_observation_state state() const { return state_; }
    // Direct SDK query result, including its original error domain.
    i64 result() const { return result_; }
    const Snapshot* get() const & {
        return state_ == resource_observation_state::observed ? &snapshot_ : nullptr;
    }
    const Snapshot* get() const && = delete;

private:
    i64 result_;
    resource_observation_state state_;
    Snapshot snapshot_{};
};

struct resource_observation {
    // System admission ceilings plus caller usage from sys21 mode 1.
    resource_observation_field<resource_limits> limits;
    // Caller mapping records and logical byte counts from sys67 operation 6.
    resource_observation_field<vm_capacity_info> vma;
    // Newest inherited domain and caller attribution from sys87 mode 5.
    resource_observation_field<process_budget_snapshot> budget;
    // Caller resource usage and its own time bracket from sys90.
    resource_observation_field<observe_native::snapshot> caller;
};

// Calls are independent and sequential. The deadline applies only to sys90 and
// follows its absolute, finite monotonic-nanosecond contract.
inline resource_observation collect_resource_observation(u64 observation_deadline_ns) {
    resource_limits limits{};
    const auto limits_result = query_resource_limits(limits);
    const auto self_pid = limits_result == 0 ? limits.pid : pid();

    vm_capacity_info vma{};
    const auto vma_result = vm_capacity(vma);
    const bool vma_valid = vma.version == vm_abi_version && vma.size == sizeof(vma) &&
        vma.reserved == 0 && vma.anonymous_limit != 0 && vma.other_limit != 0 &&
        vma.anonymous_used <= vma.anonymous_limit && vma.other_used <= vma.other_limit &&
        vma.anonymous_committed_bytes <= vma.anonymous_reserved_bytes &&
        vma.other_committed_bytes <= vma.other_reserved_bytes;

    process_budget_snapshot budget{};
    const auto budget_result = query_process_budget(self_pid, budget);
    const auto empty_budget = [](const process_budget_vector& counts) {
        return !counts.processes && !counts.pages && !counts.threads &&
            !counts.ipc_objects && !counts.names && !counts.pipes;
    };
    // An unbudgeted process still has attribution, but no aggregate domain.
    const bool budget_domain_valid = budget.domain_id != 0
        ? budget.owner_pid != 0 && budget.flags == process_budget_active
        : budget.owner_pid == 0 && budget.flags == 0 &&
            empty_budget(budget.limits) && empty_budget(budget.usage);
    const bool budget_valid = budget.version == process_budget_version &&
        budget.size == sizeof(budget) && budget.pid != 0 && budget.pid == self_pid &&
        budget.image_generation != 0 && budget_domain_valid &&
        (limits_result != 0 || budget.image_generation == limits.image_generation);

    const observe_native::request request{
        observe_native::version, sizeof(observe_native::request), observe_native::query::resources,
        0, 0, self_pid, limits.image_generation, observation_deadline_ns,
    };
    observe_native::snapshot caller{};
    const auto caller_result = observe(request, caller);
    const bool caller_valid = caller.version == observe_native::version && caller.size == sizeof(caller) &&
        caller.kind == observe_native::query::resources && caller.reserved == 0 &&
        caller.pid != 0 && caller.pid == self_pid && caller.image_generation != 0 &&
        (limits_result != 0 || caller.image_generation == limits.image_generation) &&
        caller.observed_at_ns <= caller.completed_at_ns && caller.completed_at_ns < observation_deadline_ns;

    return {{limits_result, limits, limits_result == 0}, {vma_result, vma, vma_valid},
            {budget_result, budget, budget_valid}, {static_cast<i64>(caller_result), caller, caller_valid}};
}
}
