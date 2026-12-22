// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include "tlb_rendezvous.hpp"

namespace xos::tlb {
// One publisher under the kernel gate, one consumer on each target CPU. The
// consumer never takes that gate or the address-space registry lock. All data
// fields are atomic because a timed-out publisher may replace an old request.
// The non-wrapping sequence binds the complete identity/generation snapshot.
template<u32 cpu_count> class mailboxes {
    struct slot {
        u64 sequence = 0, acknowledged = 0;
        u64 root = 0, identity = 0, generation = 0;
    } slots_[cpu_count]{};
    u64 next_sequence_ = 2;
public:
    u64 publish(u32 cpu, ticket request) {
        if (cpu >= cpu_count || !request.root || !request.identity || !request.generation ||
            next_sequence_ > ~u64{0} - 2) return 0;
        auto& entry = slots_[cpu];
        const u64 sequence = next_sequence_;
        next_sequence_ += 2;
        __atomic_store_n(&entry.sequence, sequence - 1, __ATOMIC_SEQ_CST);
        __atomic_store_n(&entry.root, request.root, __ATOMIC_SEQ_CST);
        __atomic_store_n(&entry.identity, request.identity, __ATOMIC_SEQ_CST);
        __atomic_store_n(&entry.generation, request.generation, __ATOMIC_SEQ_CST);
        __atomic_store_n(&entry.sequence, sequence, __ATOMIC_SEQ_CST);
        return sequence;
    }
    bool complete(u32 cpu, u64 sequence) const {
        return cpu < cpu_count && sequence &&
            __atomic_load_n(&slots_[cpu].acknowledged, __ATOMIC_SEQ_CST) == sequence;
    }
    template<class deadline, class relax_cpu>
    bool wait(const u64 (&sequences)[cpu_count], deadline expired, relax_cpu relax,
              u64* missing = nullptr) const {
        static_assert(cpu_count <= 64);
        const auto pending = [&]() {
            u64 mask = 0;
            for (u32 i = 0; i < cpu_count; ++i)
                if (sequences[i] && !complete(i, sequences[i])) mask |= u64{1} << i;
            return mask;
        };
        while (pending()) {
            if (expired()) {
                // A target may have flushed while the initiator was reading
                // the clock or descheduled. Confirm the same sequences once.
                const u64 remaining = pending();
                if (missing) *missing = remaining;
                return remaining == 0;
            }
            relax();
        }
        if (missing) *missing = 0;
        return true;
    }
    template<class flush_function> bool consume(u32 cpu, flush_function flush) {
        if (cpu >= cpu_count) return false;
        auto& entry = slots_[cpu];
        const u64 sequence = __atomic_load_n(&entry.sequence, __ATOMIC_SEQ_CST);
        if (!sequence || (sequence & 1) || complete(cpu, sequence)) return false;
        const ticket request{__atomic_load_n(&entry.root, __ATOMIC_SEQ_CST),
            __atomic_load_n(&entry.identity, __ATOMIC_SEQ_CST),
            __atomic_load_n(&entry.generation, __ATOMIC_SEQ_CST)};
        if (__atomic_load_n(&entry.sequence, __ATOMIC_SEQ_CST) != sequence || !flush(request)) return false;
        // A superseding request requires another flush. A late old flush must
        // never acknowledge a replacement root or a newer generation.
        if (__atomic_load_n(&entry.sequence, __ATOMIC_SEQ_CST) != sequence) return false;
        __atomic_store_n(&entry.acknowledged, sequence, __ATOMIC_SEQ_CST);
        return true;
    }
};
}
