// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <xos/execution_domain.hpp>

namespace xos::mwh {
using target_copy = i64 (*)(u64, void*, u64, bool);
enum class thread_action { unhandled, reply, consumed, fatal };
struct thread_result { thread_action action; i64 value; };
thread_result linux_thread_call(u64 binding, const execution_domain::event& event,
                                target_copy copy);
void configure_linux_signal_frames(bool available);
thread_result linux_signal_on_reply(u64 binding, const execution_domain::event& event,
                                    target_copy copy, i64 value);
}
