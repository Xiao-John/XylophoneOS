// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <cassert>
#include <cstdio>
#include <thread>
#include "core/scheduler_core.hpp"

using namespace xos;
using namespace xos::scheduler;

int main() {
    thread_lifetime first{}, second{};
    first.tid = 10;
    second.tid = 20;
    second.scheduler_wait.owner_cpu = 1;
    int process = 0;
    core_state<thread_lifetime, int, 2> cpu0{0}, cpu1{1};
    assert(cpu0.select(&first, &process, first.tid));
    assert(!cpu1.select(&first, &process, first.tid));
    assert(!cpu0.select(&first, &process, second.tid));
    assert(cpu1.select(&second, &process, second.tid));
    assert(cpu0.current_thread == &first && cpu1.current_thread == &second);
    assert(cpu0.schedule_sequence == 1 && cpu1.schedule_sequence == 1);
    cpu1.schedule_sequence = ~u64{0};
    assert(!cpu1.select(&second, &process, second.tid));
    assert(first.scheduler_wait.arm());
    wake_record wake{3, 0, first.tid, first.scheduler_wait.generation, -9};
    assert(matches_wait(first, wake, 0));
    assert(!matches_wait(first, wake, 1));
    assert(first.scheduler_wait.arm() && !matches_wait(first, wake, 0));
    first.scheduler_wait.generation = ~u64{0};
    assert(!first.scheduler_wait.arm() && first.scheduler_wait.generation == ~u64{0});
    assert(cpu1.wakes.push(wake) == queue_result::wrong_cpu);
    auto invalid = wake;
    invalid.tid = 0;
    assert(cpu0.wakes.push(invalid) == queue_result::invalid);
    assert(cpu0.wakes.sequence() == 0);
    assert(cpu0.wakes.push(wake) == queue_result::success);
    wake.result = 12;
    assert(cpu0.wakes.push(wake) == queue_result::success);
    assert(cpu0.wakes.push(wake) == queue_result::full && cpu0.wakes.sequence() == 2);
    wake_record output{};
    assert(cpu0.wakes.pop(1, output) == queue_result::wrong_cpu && output.tid == 0);
    assert(cpu0.wakes.pop(0, output) == queue_result::success && output.result == -9);
    assert(cpu0.wakes.pop(0, output) == queue_result::success && output.result == 12);
    assert(cpu0.wakes.pop(0, output) == queue_result::empty);
    std::puts("PASS core ownership, non-reused wait identity, FIFO, overflow and wrong-CPU rejection");

    // Real concurrent producers exercise the same freestanding queue code.
    // Retry is fixture policy; each failed attempt is required to be inert.
    constexpr u32 count = 1000;
    wake_inbox<7> shared{1};
    auto publish = [&](u64 producer) {
        for (u32 item = 1; item <= count; ++item) {
            const wake_record record{static_cast<u32>(producer), 1, producer, item,
                                     static_cast<i64>(item * 17)};
            for (;;) {
                const auto result = shared.push(record);
                if (result == queue_result::success) break;
                assert(result == queue_result::full || result == queue_result::contended);
                std::this_thread::yield();
            }
        }
    };
    std::thread sender1(publish, 1), sender2(publish, 2);
    u64 previous[3]{};
    for (u32 received = 0; received < count * 2;) {
        const auto result = shared.pop(1, output);
        if (result != queue_result::success) {
            assert(result == queue_result::empty || result == queue_result::contended);
            std::this_thread::yield();
            continue;
        }
        assert(output.tid == 1 || output.tid == 2);
        assert(output.slot == output.tid && output.owner_cpu == 1);
        assert(output.wait_generation == ++previous[output.tid]);
        assert(output.result == static_cast<i64>(output.wait_generation * 17));
        ++received;
    }
    sender1.join();
    sender2.join();
    assert(previous[1] == count && previous[2] == count);
    assert(shared.sequence() == count * 2);
    assert(shared.pop(1, output) == queue_result::empty);
    std::puts("PASS concurrent producers: 2000 complete, ordered, exactly-once records through seven slots");
}
