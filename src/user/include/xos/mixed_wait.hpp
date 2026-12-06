// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <xos/abi_types.hpp>

namespace xos { struct ipc_v1_wait_event; }
namespace xos::mixed_wait {
inline constexpr u32 max_sources = 7; // The eighth kernel slot is private cancellation.
inline constexpr u64 immediate = 0;
inline constexpr u64 infinite = ~u64{0};

enum class source_kind : u32 { endpoint, timer, notification };
enum class event_kind : u32 { endpoint_ready, timer, closed, notification };
enum class outcome : u32 { pending, ready, cancelled, timed_out, not_ready, output_full, failed };
struct event { u64 registration; event_kind kind; u64 value; };
struct result {
    u64 wait_id = 0;
    outcome state = outcome::failed;
    u32 count = 0;
    u32 required = 0;
    i64 error = 0; // Existing ipc_v1_error domain; no new kernel ABI.
};

// One process owns this non-copyable context. Registration/start/close are
// serialized internally; one waiter and another same-process cancelling thread
// may run concurrently. Collect each started wait before starting another.
// Close explicitly after all callers have stopped; process exit is the fallback.
class context {
public:
    context() = default;
    context(const context&) = delete;
    context& operator=(const context&) = delete;
    i64 open();
    i64 close();
    i64 add_endpoint(u64 receive_handle, u64& registration);
    // This context becomes the consuming waiter; do not also wait directly on
    // this notification. Delivered event.value is its coalesced badge bitset.
    i64 add_notification(u64 wait_handle, u64& registration);
    i64 add_timer(u64 absolute_ns, u64& registration);
    i64 remove(u64 registration);
    // Explicitly abandon only adapter-buffered bits. remove/close otherwise
    // refuse to discard bits retained after cancellation or output_full.
    i64 discard_notification(u64 registration);
    i64 start(u64 absolute_deadline, u64& wait_id);
    i64 cancel(u64 wait_id);
    result wait(u64 wait_id, event* output, u32 capacity);

private:
    struct source {
        u64 registration = 0;
        u64 value = 0; // Borrowed native handle or absolute timer deadline.
        u32 kernel_id = 0;
        source_kind kind = source_kind::endpoint;
        bool armed = false;
        bool closed = false;
        u64 pending_bits = 0;
    };
    void lock();
    void unlock();
    bool owned() const;
    bool active() const { return wait_id_ && !collected_; }
    i64 cleanup();
    i64 add(source_kind kind, u64 value, u64& registration);
    i64 retain(const ipc_v1_wait_event* events, u32 count);
    result finish(outcome state, i64 error = 0, u32 count = 0, u32 required = 0);
    u32 lock_ = 0;
    u64 owner_ = 0, wait_set_ = 0, cancel_note_ = 0, cancel_signal_ = 0;
    u32 cancel_source_ = 0;
    bool opened_ = false, waiting_ = false, collected_ = true;
    u64 next_registration_ = 1, next_wait_ = 1, wait_id_ = 0, deadline_ = 0;
    outcome terminal_ = outcome::pending;
    i64 terminal_error_ = 0;
    source sources_[max_sources]{};
};
}
