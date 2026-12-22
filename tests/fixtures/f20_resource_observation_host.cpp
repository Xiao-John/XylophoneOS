// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/resource_observation.hpp>
#include <cassert>

using namespace xos;
using namespace xos::sdk;

namespace {
enum class scenario { ordinary, partial_failure, malformed_success };
scenario input;
u32 step;
process_budget_snapshot budget_reply;
vm_capacity_info vma_reply;
constexpr u64 self = 41;
constexpr u64 generation = 3;
constexpr u64 deadline = 200;
}

i64 xos::sdk::syscall(u64 number, u64 first, u64 second, u64 third) {
    switch (number) {
    case sys_process_stats: {
        assert(step++ == 0 && second == process_stats_limits && third == 0);
        auto& output = *reinterpret_cast<resource_limits*>(first);
        assert(output.version == XOS_RESOURCE_LIMITS_VERSION && output.size == sizeof(output));
        if (input == scenario::partial_failure) {
            // Simulate old mode-0 success with no complete v1 result. The public
            // SDK wrapper converts it to invalid and leaves its caller untouched.
            return 0;
        }
        output.pid = self;
        output.image_generation = generation;
        output.processes = 64;
        output.system_threads = 256;
        output.process_threads = 1;
        output.completions = 128;
        output.owned_threads = 1;
        return 0;
    }
    case 6:
        assert(step++ == 1 && input == scenario::partial_failure && !first && !second && !third);
        return self;
    case sys_vm: {
        assert(step++ == (input == scenario::partial_failure ? 2u : 1u) && !second && !third);
        const auto& request = *reinterpret_cast<const vm_request*>(first);
        assert(request.version == vm_abi_version && request.size == sizeof(request));
        assert(request.operation == static_cast<u32>(vm_operation::capacity));
        assert(request.length == sizeof(vm_capacity_info) && !request.flags && !request.protection &&
               !request.alignment && !request.reserved0 && !request.reserved1 && !request.reserved2);
        auto& output = *reinterpret_cast<vm_capacity_info*>(request.address);
        output = vma_reply;
        output.version = vm_abi_version;
        output.size = sizeof(output);
        output.anonymous_limit = 512;
        output.other_limit = 1024;
        output.other_used = input == scenario::malformed_success ? 1025 : 10;
        return input == scenario::partial_failure ? vm_error_address : 0;
    }
    case sys_process_authority: {
        assert(step++ == (input == scenario::partial_failure ? 3u : 2u) && first == self &&
               second == static_cast<u64>(process_authority_mode::budget_query));
        auto& output = *reinterpret_cast<process_budget_snapshot*>(third);
        assert(output.version == process_budget_version && output.size == sizeof(output) &&
               output.domain_id == 0);
        if (input == scenario::ordinary) {
            output.domain_id = budget_reply.domain_id;
            output.owner_pid = budget_reply.owner_pid;
            output.flags = budget_reply.flags;
            output.limits = budget_reply.limits;
            output.usage = budget_reply.usage;
        }
        output.pid = self;
        output.image_generation = input == scenario::malformed_success ? generation + 1 : generation;
        output.attributed.threads = 1;
        return 0;
    }
    case sys_observe: {
        assert(step++ == (input == scenario::partial_failure ? 4u : 3u) && third == 0);
        const auto& request = *reinterpret_cast<const observe_native::request*>(first);
        assert(request.version == observe_native::version && request.size == sizeof(request) &&
               request.kind == observe_native::query::resources && !request.reserved && !request.target &&
               request.expected_pid == self && request.deadline_ns == deadline);
        assert(request.expected_generation == (input == scenario::partial_failure ? 0 : generation));
        auto& output = *reinterpret_cast<observe_native::snapshot*>(second);
        output.version = observe_native::version;
        output.size = sizeof(output);
        output.kind = observe_native::query::resources;
        output.pid = self;
        output.image_generation = generation;
        output.observed_at_ns = 100;
        output.completed_at_ns = input == scenario::malformed_success ? deadline : 101;
        output.threads = 1;
        return input == scenario::partial_failure ? static_cast<i64>(observe_native::result::deadline) : 0;
    }
    default:
        assert(false);
        return -1;
    }
}

int main() {
    budget_reply.domain_id = 12;
    budget_reply.owner_pid = self;
    budget_reply.flags = process_budget_active;
    budget_reply.limits.threads = 3;
    budget_reply.usage.threads = 3;
    const auto ordinary = collect_resource_observation(deadline);
    assert(step == 4 && ordinary.limits.get()->processes == 64 && ordinary.vma.get()->other_used == 10 &&
           ordinary.budget.get()->usage.threads == 3 && ordinary.caller.get()->threads == 1);
    assert(ordinary.vma.get()->anonymous_used == 0);

    input = scenario::partial_failure;
    step = 0;
    const auto partial = collect_resource_observation(deadline);
    assert(step == 5);
    assert(!partial.limits.get() && partial.limits.result() == process_error_invalid);
    assert(!partial.vma.get() && partial.vma.result() == vm_error_address);
    assert(!partial.caller.get() && partial.caller.result() == static_cast<i64>(observe_native::result::deadline));
    assert(partial.caller.state() == resource_observation_state::query_failed);
    assert(partial.budget.get()->domain_id == 0 && partial.budget.get()->attributed.threads == 1);

    input = scenario::malformed_success;
    step = 0;
    const auto malformed = collect_resource_observation(deadline);
    assert(step == 4 && malformed.limits.get());
    assert(!malformed.vma.get() && malformed.vma.state() == resource_observation_state::malformed_response);
    assert(!malformed.budget.get() && malformed.budget.state() == resource_observation_state::malformed_response);
    assert(!malformed.caller.get() && malformed.caller.state() == resource_observation_state::malformed_response &&
           malformed.caller.result() == 0);

    input = scenario::ordinary;
    const auto expect_budget_status = [](resource_observation_state expected) {
        step = 0;
        const auto observation = collect_resource_observation(deadline);
        assert(step == 4 && observation.budget.result() == 0 &&
               observation.budget.state() == expected);
        assert(observation.limits.get() && observation.vma.get() && observation.caller.get());
        if (expected == resource_observation_state::observed) {
            assert(observation.budget.get() && observation.budget.get()->attributed.threads == 1);
        } else {
            assert(!observation.budget.get());
        }
    };
    const auto invalid = resource_observation_state::malformed_response;
    budget_reply = {};
    expect_budget_status(resource_observation_state::observed);
    budget_reply.owner_pid = self;
    expect_budget_status(invalid);
    budget_reply = {};
    budget_reply.flags = process_budget_active;
    expect_budget_status(invalid);
    budget_reply = {};
    budget_reply.limits.names = 1;
    expect_budget_status(invalid);
    budget_reply = {};
    budget_reply.usage.pipes = 1;
    expect_budget_status(invalid);
    budget_reply = {};
    budget_reply.domain_id = 12;
    budget_reply.flags = process_budget_active;
    expect_budget_status(invalid);
    budget_reply.owner_pid = self;
    budget_reply.flags = 0;
    expect_budget_status(invalid);
    budget_reply.flags = process_budget_active;
    expect_budget_status(resource_observation_state::observed);

    const auto expect_vma_status = [](resource_observation_state expected) {
        step = 0;
        const auto observation = collect_resource_observation(deadline);
        assert(step == 4 && observation.vma.result() == 0 &&
               observation.vma.state() == expected);
        assert(observation.limits.get() && observation.budget.get() && observation.caller.get());
        if (expected == resource_observation_state::observed) {
            const auto* sample = observation.vma.get();
            assert(sample && sample->anonymous_committed_bytes == vma_reply.anonymous_committed_bytes &&
                   sample->other_committed_bytes == vma_reply.other_committed_bytes);
        } else {
            assert(!observation.vma.get());
        }
    };
    vma_reply.anonymous_used = 1;
    vma_reply.anonymous_reserved_bytes = 2 * vm_page_size;
    vma_reply.other_reserved_bytes = 4 * vm_page_size;
    vma_reply.anonymous_committed_bytes = vm_page_size;
    vma_reply.other_committed_bytes = vma_reply.other_reserved_bytes;
    expect_vma_status(resource_observation_state::observed);
    vma_reply.anonymous_committed_bytes = vma_reply.anonymous_reserved_bytes + vm_page_size;
    expect_vma_status(invalid);
    vma_reply.anonymous_committed_bytes = vma_reply.anonymous_reserved_bytes;
    vma_reply.other_committed_bytes = vma_reply.other_reserved_bytes + vm_page_size;
    expect_vma_status(invalid);
    vma_reply.other_committed_bytes = 0;
    expect_vma_status(resource_observation_state::observed);
}
