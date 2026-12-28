// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/execution_domain.hpp>

namespace xos::mwh {
using target_copy = i64 (*)(u64, void*, u64, bool);
enum class thread_action { unhandled, reply, consumed, fatal };
struct thread_result {
    thread_action action;
    i64 value;
    bool retired = false; // complete_exit already retired this binding.
};
thread_result linux_thread_call(u64 binding, const execution_domain::event& event,
                                target_copy copy, bool spawn_helper = false);
// The broker serializes process selection, including all callbacks into a
// shared description pool. A child is initialized before its first event.
void select_linux_process(u32 index, bool has_children);
i64 prepare_linux_process(const execution_domain::event& event, bool spawn = false);
void inherit_linux_process(u32 index, u64 binding, u64 clear_tid);
bool linux_can_replace(const execution_domain::event& event);
void linux_image_replaced();
u32 linux_exit_signal();
void configure_linux_signal_frames(bool available, bool interrupt_available = false,
                                   bool deadlines_available = false);
void configure_linux_word_updates(bool available);
class linux_descriptors;
struct linux_description;
bool notify_linux_display(u64 binding, const linux_description& peer, bool input, bool output);
void configure_linux_descriptors(linux_descriptors* table);
bool notify_linux_pollers(u64 binding, u64 except_tid = 0, bool shared_io = false);
bool service_linux_deadlines(u64 binding, u64& next_deadline);
bool release_linux_io_waits();
thread_result linux_signal_on_reply(u64 binding, const execution_domain::event& event,
                                    target_copy copy, i64 value);
thread_result linux_signal_on_interrupt(u64 binding, const execution_domain::event& event,
                                        execution_domain::event_kind kind, target_copy copy);
}
