// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/types.hpp>

namespace xos::io_permissions {
struct snapshot {
    u32 first = 0;
    u32 length = 0;
    bool pc_speaker = false;
};

// One publisher under the kernel gate, one lock-independent consumer on each
// target CPU. Odd generations denote publication in progress; an even
// generation binds the complete bitmap snapshot to its acknowledgement.
template<u32 cpu_count> class mailboxes {
    struct slot {
        u64 generation = 0;
        u64 acknowledged = 0;
        u32 first = 0;
        u32 length = 0;
        u32 pc_speaker = 0;
    } slots_[cpu_count]{};
public:
    bool publish(u32 cpu, u64 generation, snapshot permissions) {
        if (cpu >= cpu_count || generation < 2 || (generation & 1)) return false;
        auto& entry = slots_[cpu];
        __atomic_store_n(&entry.generation, generation - 1, __ATOMIC_SEQ_CST);
        __atomic_store_n(&entry.first, permissions.first, __ATOMIC_SEQ_CST);
        __atomic_store_n(&entry.length, permissions.length, __ATOMIC_SEQ_CST);
        __atomic_store_n(&entry.pc_speaker, permissions.pc_speaker ? 1u : 0u,
                         __ATOMIC_SEQ_CST);
        __atomic_store_n(&entry.generation, generation, __ATOMIC_SEQ_CST);
        return true;
    }
    bool complete(u32 cpu, u64 generation) const {
        return cpu < cpu_count && generation >= 2 && !(generation & 1) &&
            __atomic_load_n(&slots_[cpu].generation, __ATOMIC_SEQ_CST) == generation &&
            __atomic_load_n(&slots_[cpu].acknowledged, __ATOMIC_SEQ_CST) == generation;
    }
    template<class apply_function> bool consume(u32 cpu, apply_function apply) {
        if (cpu >= cpu_count) return false;
        auto& entry = slots_[cpu];
        const u64 generation = __atomic_load_n(&entry.generation, __ATOMIC_SEQ_CST);
        if (generation < 2 || (generation & 1) || complete(cpu, generation)) return false;
        const snapshot permissions{
            __atomic_load_n(&entry.first, __ATOMIC_SEQ_CST),
            __atomic_load_n(&entry.length, __ATOMIC_SEQ_CST),
            __atomic_load_n(&entry.pc_speaker, __ATOMIC_SEQ_CST) != 0};
        if (__atomic_load_n(&entry.generation, __ATOMIC_SEQ_CST) != generation ||
            !apply(permissions)) return false;
        // A late consumer must not acknowledge a snapshot replaced while its
        // bitmap write was in progress.
        if (__atomic_load_n(&entry.generation, __ATOMIC_SEQ_CST) != generation) return false;
        __atomic_store_n(&entry.acknowledged, generation, __ATOMIC_SEQ_CST);
        return true;
    }
};
}
