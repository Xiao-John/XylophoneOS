// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/types.hpp>

namespace xos::tlb {
enum class result : u32 { complete, pending, timed_out, contended, invalid, exhausted };
enum class phase : u32 { free, live, retiring, quarantined, reclaiming };
struct ticket { u64 root = 0, identity = 0, generation = 0; };
struct snapshot {
    ticket request;
    phase state = phase::free;
    u64 targets = 0, acknowledged = 0, deadline = 0;
};

// All metadata is protected by one acquire/release try-lock. Callers must
// serialize page-table mutation separately. A platform callback is bounded,
// nonblocking, and cannot reenter this registry or perform an IPC operation.
template<u32 capacity, u32 cpu_capacity = 4> class registry {
    static_assert(capacity > 0 && cpu_capacity > 0 && cpu_capacity <= 64);
    struct space {
        snapshot value;
        u64 resident = 0;
        u64 local_generation = 0;
        u32 local_cpu = 0;
        u32 local_depth = 0;
    } spaces_[capacity]{};
    struct cpu {
        u64 incarnation = 0;
        u64 active_identity = 0;
        bool online = false;
    } cpus_[cpu_capacity]{};
    bool locked_ = false;
    u64 next_identity_ = 1;

    struct guard {
        registry& owner;
        bool held;
        explicit guard(registry& registry) : owner(registry),
            held(!__atomic_test_and_set(&owner.locked_, __ATOMIC_ACQUIRE)) {}
        ~guard() { if (held) __atomic_clear(&owner.locked_, __ATOMIC_RELEASE); }
    };
    space* find(u64 root) {
        for (auto& item : spaces_)
            if (item.value.state != phase::free && item.value.request.root == root) return &item;
        return nullptr;
    }
    bool matches(const space& item, ticket request) const {
        return item.value.request.root == request.root && item.value.request.identity == request.identity &&
            item.value.request.generation == request.generation;
    }
    result observe(space& item, u64 now) {
        if (item.value.state != phase::retiring && item.value.state != phase::quarantined)
            return result::invalid;
        if ((item.value.targets & ~item.value.acknowledged) == 0) return result::complete;
        if (now >= item.value.deadline) {
            item.value.state = phase::quarantined;
            return result::timed_out;
        }
        return result::pending;
    }
public:
    constexpr registry() { cpus_[0] = {1, 0, true}; }
    registry(const registry&) = delete;
    registry& operator=(const registry&) = delete;

    result add_cpu(u32 index, u64 incarnation) {
        guard lock(*this);
        if (!lock.held) return result::contended;
        // Hotplug/re-online is deliberately unsupported. An offline proof for
        // one incarnation can never retire a later CPU using the same index.
        if (index >= cpu_capacity || !incarnation || cpus_[index].incarnation) return result::invalid;
        cpus_[index] = {incarnation, 0, true};
        return result::complete;
    }
    result create(u64 root) {
        guard lock(*this);
        if (!lock.held) return result::contended;
        if (!root || find(root)) return result::invalid;
        if (!next_identity_) return result::exhausted;
        for (auto& item : spaces_) {
            if (item.value.state != phase::free) continue;
            item = {};
            item.value.request = {root, next_identity_++, 0};
            item.value.state = phase::live;
            return result::complete;
        }
        return result::exhausted;
    }
    // root==0 denotes the independently retained kernel/bootstrap space.
    // Metadata changes only after the actual CR3/ASID flush has succeeded.
    template<class switch_function>
    result switch_space(u32 index, u64 incarnation, u64 root, switch_function switch_and_flush) {
        guard lock(*this);
        if (!lock.held) return result::contended;
        if (index >= cpu_capacity || !cpus_[index].online || cpus_[index].incarnation != incarnation)
            return result::invalid;
        space* next = root ? find(root) : nullptr;
        if (root && (!next || next->value.state != phase::live)) return result::invalid;
        if (next && next->local_depth && next->local_cpu != index) return result::pending;
        if (!switch_and_flush()) return result::pending;
        const u64 bit = u64{1} << index;
        for (auto& item : spaces_) {
            if (item.value.state == phase::free || item.value.request.identity != cpus_[index].active_identity)
                continue;
            item.resident &= ~bit;
            if (item.value.state == phase::retiring || item.value.state == phase::quarantined)
                item.value.acknowledged |= item.value.targets & bit;
        }
        cpus_[index].active_identity = next ? next->value.request.identity : 0;
        if (next) next->resident |= bit;
        return result::complete;
    }
    result begin(u64 root, u64 now, u64 deadline, snapshot& output) {
        guard lock(*this);
        if (!lock.held) return result::contended;
        auto* item = find(root);
        if (!item || item->value.state == phase::reclaiming) return result::invalid;
        if (item->local_depth) { output = item->value; return result::pending; }
        if (item->value.state == phase::live) {
            if (deadline < now) return result::timed_out;
            if (item->value.request.generation == ~u64{0}) return result::exhausted;
            item->value.state = phase::retiring;
            ++item->value.request.generation;
            item->value.targets = item->resident;
            item->value.acknowledged = 0;
            item->value.deadline = deadline;
        }
        // Repeated collection uses the original generation and deadline.
        const auto status = observe(*item, now);
        output = item->value;
        return status;
    }
    // Reserve the next mapping generation before the page-table store. The
    // caller holds the shared mutation gate until all targets flush or the
    // original entry is restored; a failed mutation keeps its backing linked.
    result invalidate(u64 root, snapshot& output, u32 initiator = cpu_capacity) {
        guard lock(*this);
        if (!lock.held) return result::contended;
        auto* item = find(root);
        if (!item) return result::invalid;
        if (item->local_depth) {
            if (initiator != item->local_cpu || (item->resident & ~(u64{1} << initiator))) return result::pending;
            output = {item->value.request, phase::live, item->resident, 0, 0};
            return result::complete;
        }
        if (item->value.state != phase::live) {
            if ((item->value.state == phase::retiring || item->value.state == phase::quarantined) &&
                !item->resident && !(item->value.targets & ~item->value.acknowledged)) {
                output = {item->value.request, item->value.state, 0, 0, item->value.deadline};
                return result::complete;
            }
            return result::invalid;
        }
        if (item->value.request.generation == ~u64{0}) return result::exhausted;
        ++item->value.request.generation;
        output = {item->value.request, phase::live, item->resident, 0, 0};
        return result::complete;
    }
    // Reserve one mutation owner. Architectures supporting parallel users
    // must stop all other residents before publication. A live lease blocks
    // re-entry through switch_space until the owner completes the batch.
    result begin_local(u64 root, u32 index, ticket& output, bool (*park)(u64) = nullptr) {
        guard lock(*this);
        if (!lock.held) return result::contended;
        auto* item = find(root);
        if (!item || item->value.state != phase::live || index >= cpu_capacity || !cpus_[index].online)
            return result::invalid;
        const u64 peers = item->resident & ~(u64{1} << index);
        if (peers && (!park || !park(peers))) return result::pending;
        if (item->local_depth) {
            if (item->local_cpu != index) return result::pending;
            if (item->local_depth == ~u32{0}) return result::exhausted;
            ++item->local_depth;
            output = item->value.request;
            return result::complete;
        }
        if (item->value.request.generation == ~u64{0}) return result::exhausted;
        ++item->value.request.generation;
        item->local_generation = item->value.request.generation;
        item->local_cpu = index;
        item->local_depth = 1;
        output = item->value.request;
        return result::complete;
    }
    result end_local(ticket request, u32 index) {
        guard lock(*this);
        if (!lock.held) return result::contended;
        auto* item = find(request.root);
        if (!item || !request.generation || index >= cpu_capacity || item->value.request.identity != request.identity ||
            item->local_generation != request.generation || item->local_cpu != index ||
            (!item->local_depth && cpus_[index].online)) return result::invalid;
        if (item->local_depth) --item->local_depth;
        return result::complete;
    }
    result may_mutate(u64 root, u32 index) {
        guard lock(*this);
        if (!lock.held) return result::contended;
        auto* item = find(root);
        if (!item || index >= cpu_capacity || !cpus_[index].online) return result::invalid;
        if (item->local_depth && item->local_cpu != index) return result::pending;
        if (item->value.state == phase::live) return result::complete;
        return (item->value.state == phase::retiring || item->value.state == phase::quarantined) &&
            !item->resident && !(item->value.targets & ~item->value.acknowledged)
                ? result::complete : result::invalid;
    }
    result acknowledge(ticket request, u32 index, u64 incarnation) {
        guard lock(*this);
        if (!lock.held) return result::contended;
        auto* item = find(request.root);
        if (!item || !matches(*item, request) || index >= cpu_capacity ||
            !cpus_[index].online || cpus_[index].incarnation != incarnation ||
            (item->value.state != phase::retiring && item->value.state != phase::quarantined) ||
            !(item->value.targets & (u64{1} << index)) ||
            cpus_[index].active_identity == request.identity) return result::invalid;
        // The CPU must have left this space through switch_space's verified
        // flush, not merely received an IPI or observed a requested generation.
        item->value.acknowledged |= u64{1} << index;
        return result::complete;
    }
    // Only the platform may invoke this after independently proving the CPU
    // cannot execute or access translations. An IPI timeout is not that proof.
    result offline(u32 index, u64 incarnation) {
        guard lock(*this);
        if (!lock.held) return result::contended;
        if (index >= cpu_capacity || !cpus_[index].online || cpus_[index].incarnation != incarnation)
            return result::invalid;
        const u64 bit = u64{1} << index;
        cpus_[index].online = false;
        cpus_[index].active_identity = 0;
        for (auto& item : spaces_) {
            item.resident &= ~bit;
            // Only an independently verified platform offline transition may
            // cancel this CPU's lease. A timeout never reaches this operation.
            if (item.local_depth && item.local_cpu == index) item.local_depth = 0;
            if (item.value.state == phase::retiring || item.value.state == phase::quarantined)
                item.value.acknowledged |= item.value.targets & bit;
        }
        return result::complete;
    }
    result claim(ticket request) {
        guard lock(*this);
        if (!lock.held) return result::contended;
        auto* item = find(request.root);
        if (!item || !matches(*item, request) || observe(*item, 0) != result::complete || item->resident)
            return result::invalid;
        item->value.state = phase::reclaiming;
        return result::complete;
    }
    result finish(ticket request) {
        guard lock(*this);
        if (!lock.held) return result::contended;
        auto* item = find(request.root);
        if (!item || !matches(*item, request) || item->value.state != phase::reclaiming || item->resident)
            return result::invalid;
        *item = {};
        return result::complete;
    }
};
}
