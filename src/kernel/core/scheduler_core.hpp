// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include "cpu_accounting.hpp"
#include "thread_lifecycle.hpp"

namespace xos::scheduler {
enum class queue_result : u32 { success, empty, full, contended, wrong_cpu, invalid, exhausted };

// A slot is only a lookup hint. The non-reused TID and wait generation must
// still match the live thread before a consumer may touch its saved frame.
struct wake_record {
    u32 slot;
    u32 owner_cpu;
    u64 tid;
    u64 wait_generation;
    i64 result;
};

inline bool matches_wait(const thread_lifetime& thread, const wake_record& wake, u32 cpu) {
    return wake.tid == thread.tid && thread.tid != 0 && wake.wait_generation != 0 &&
        wake.wait_generation == thread.scheduler_wait.generation &&
        wake.owner_cpu == cpu && thread.scheduler_wait.owner_cpu == cpu;
}

template<class table_type> auto thread_at(table_type& table, u32 slot) {
    return table.get(slot);
}
template<class thread_type, __SIZE_TYPE__ capacity>
thread_type* thread_at(thread_type (&table)[capacity], u32 slot) {
    return slot < capacity ? &table[slot] : nullptr;
}

// Bounded MPSC inbox. The single consumer is the owning CPU. All queue fields
// are protected by one acquire/release try-lock; neither side spins while an
// interrupted producer owns it. A failed publication has no side effects and
// must be retried or reported by its caller. An IPI is only a delivery hint:
// the queue retains every accepted record until the owner consumes it.
template<u32 capacity> class wake_inbox {
    static_assert(capacity > 0);
    bool locked_ = false;
    const u32 owner_cpu_;
    u32 head_ = 0;
    u32 count_ = 0;
    u64 sequence_ = 0;
    wake_record records_[capacity]{};

    bool acquire() { return !__atomic_test_and_set(&locked_, __ATOMIC_ACQUIRE); }
    void release() { __atomic_clear(&locked_, __ATOMIC_RELEASE); }
public:
    constexpr explicit wake_inbox(u32 cpu) : owner_cpu_(cpu) {}
    wake_inbox(const wake_inbox&) = delete;
    wake_inbox& operator=(const wake_inbox&) = delete;

    queue_result push(const wake_record& wake) {
        if (wake.owner_cpu != owner_cpu_) return queue_result::wrong_cpu;
        if (wake.tid == 0 || wake.wait_generation == 0) return queue_result::invalid;
        if (!acquire()) return queue_result::contended;
        queue_result result = queue_result::success;
        if (count_ == capacity) result = queue_result::full;
        else if (sequence_ == ~u64{0}) result = queue_result::exhausted;
        else {
            records_[(head_ + count_) % capacity] = wake;
            ++count_;
            // Publication follows the initialized record, independently of
            // x86's memory-ordering defaults. Never wrap a wake sequence.
            __atomic_store_n(&sequence_, sequence_ + 1, __ATOMIC_RELEASE);
        }
        release();
        return result;
    }
    queue_result pop(u32 cpu, wake_record& wake) {
        if (cpu != owner_cpu_) return queue_result::wrong_cpu;
        if (!acquire()) return queue_result::contended;
        const queue_result result = count_ ? queue_result::success : queue_result::empty;
        if (count_) {
            wake = records_[head_];
            head_ = (head_ + 1) % capacity;
            --count_;
        }
        release();
        return result;
    }
    u64 sequence() const { return __atomic_load_n(&sequence_, __ATOMIC_ACQUIRE); }
};

// Selected by the architecture adapter, never by a userspace CPU number.
// The current BSP adapter has one instance; AP discovery and IPIs are separate.
template<class thread_type, class process_type, u32 wake_capacity> struct core_state {
    const u32 cpu_id;
    thread_type* current_thread = nullptr;
    process_type* current_process = nullptr;
    u32 cursor = 0;
    u64 schedule_sequence = 0;
    u64 running_tid = 0;
    bool idle = true;
    cpu_accounting accounting{};
    wake_inbox<wake_capacity> wakes;

    constexpr explicit core_state(u32 cpu) : cpu_id(cpu), wakes(cpu) {}
    bool select(thread_type* thread, process_type* process, u64 tid) {
        if (!thread || !process || tid == 0 || thread->tid != tid ||
            thread->scheduler_wait.owner_cpu != cpu_id || schedule_sequence == ~u64{0}) return false;
        current_thread = thread;
        current_process = process;
        running_tid = tid;
        ++schedule_sequence;
        idle = false;
        return true;
    }
};
}
