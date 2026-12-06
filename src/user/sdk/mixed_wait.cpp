// SPDX-License-Identifier: Apache-2.0
#include <xos/mixed_wait.hpp>
#include <xos/ipc_v1.hpp>
#include <xos/device.hpp>
#include <xos/thread_abi.hpp>

namespace xos::mixed_wait {
namespace {
constexpr i64 error(ipc_v1_error value) { return static_cast<i64>(value); }
constexpr u64 last_time = infinite >> 1;
i64 now(u64& value) {
    const i64 sampled = sdk::syscall(sys_clock_monotonic);
    if (sampled < 0) return error(ipc_v1_error::state);
    value = static_cast<u64>(sampled);
    return 0;
}
bool expired(u64 deadline, u64 sampled) {
    return deadline != immediate && deadline != infinite && sampled >= deadline;
}
result rejected(u64 id, i64 failure) { return {id, outcome::failed, 0, 0, failure}; }
bool released(i64 value) {
    return value == 0 || value == error(ipc_v1_error::invalid_handle) || value == error(ipc_v1_error::closed);
}
}

void context::lock() {
    while (__atomic_exchange_n(&lock_, 1u, __ATOMIC_ACQUIRE)) {}
}
void context::unlock() { __atomic_store_n(&lock_, 0u, __ATOMIC_RELEASE); }
bool context::owned() const { return owner_ && sdk::pid() == owner_; }

i64 context::cleanup() {
    i64 failure = 0;
    if (wait_set_) {
        const i64 closed = ipc_v1::wait_set_close(wait_set_);
        if (released(closed)) { wait_set_ = 0; cancel_source_ = 0; }
        else failure = closed;
    }
    if (cancel_note_) {
        const i64 closed = ipc_v1::notification_close(cancel_note_);
        if (released(closed)) { cancel_note_ = cancel_signal_ = 0; }
        else if (!failure) failure = closed;
    }
    if (!failure) for (auto& item : sources_) {
        if (item.release) item.release(item);
        item = {};
    }
    return failure;
}

i64 context::open() {
    lock();
    if (opened_ || wait_set_ || cancel_note_) { unlock(); return error(ipc_v1_error::state); }
    const i64 pid = sdk::syscall(6);
    if (pid <= 0) { unlock(); return error(ipc_v1_error::denied); }
    owner_ = static_cast<u64>(pid);
    ipc_v1_feature_query features{};
    i64 failure = ipc_v1::query_features(features);
    if (!failure && (features.supported_features & (ipc_v1_feature_ip2_mask | ipc_v1_feature_ip3_mask))
        != (ipc_v1_feature_ip2_mask | ipc_v1_feature_ip3_mask)) failure = error(ipc_v1_error::unsupported);
    if (!failure) failure = ipc_v1::wait_set_create(ipc_v1_wait_set_right_all, wait_set_);
    if (!failure) failure = ipc_v1::notification_create(ipc_v1_notification_right_all, cancel_note_);
    if (!failure) failure = ipc_v1::notification_delegate(cancel_note_, owner_, 1,
        static_cast<u32>(ipc_v1_notification_right::signal), cancel_signal_);
    if (!failure) {
        ipc_v1_wait_set_add request{};
        request.wait_set_handle = wait_set_; request.source_handle = cancel_note_;
        request.source_kind = static_cast<u32>(ipc_v1_wait_source::notification);
        failure = ipc_v1::wait_set_add(request);
        if (!failure) cancel_source_ = request.source_id_out;
    }
    if (failure) {
        const i64 cleanup_failure = cleanup();
        if (cleanup_failure) failure = cleanup_failure; // Retained handles can be retried with close().
    } else opened_ = true;
    unlock();
    return failure;
}

i64 context::close() {
    lock();
    if (!owned()) { unlock(); return error(ipc_v1_error::denied); }
    if (active() || waiting_) { unlock(); return error(ipc_v1_error::busy); }
    for (const auto& item : sources_) if (item.pending_bits)
        { unlock(); return error(ipc_v1_error::busy); }
    opened_ = false;
    const i64 failure = cleanup();
    unlock();
    return failure;
}

i64 context::add(source_kind kind, u64 value, u64& registration) {
    registration = 0;
    lock();
    if (!owned()) { unlock(); return error(ipc_v1_error::denied); }
    if (!opened_ || active()) { unlock(); return error(ipc_v1_error::busy); }
    if ((kind != source_kind::timer && !value) || (kind == source_kind::timer && value > last_time))
        { unlock(); return error(ipc_v1_error::invalid_argument); }
    source* available = nullptr;
    for (auto& item : sources_) {
        if (!item.registration && !available) available = &item;
        if (kind != source_kind::timer && item.registration && item.kind == kind && item.value == value)
            { unlock(); return error(ipc_v1_error::invalid_argument); }
    }
    if (!available || !next_registration_) { unlock(); return error(ipc_v1_error::resources); }
    u32 kernel_id = 0;
    if (kind != source_kind::timer) {
        ipc_v1_wait_set_add request{};
        request.wait_set_handle = wait_set_; request.source_handle = value;
        request.source_kind = static_cast<u32>(kind == source_kind::endpoint
            ? ipc_v1_wait_source::endpoint : ipc_v1_wait_source::notification);
        const i64 failure = ipc_v1::wait_set_add(request);
        if (failure) { unlock(); return failure; }
        kernel_id = request.source_id_out;
    }
    registration = next_registration_++;
    *available = {registration, value, kernel_id, kind, true};
    unlock();
    return 0;
}
i64 context::add_endpoint(u64 handle, u64& registration) { return add(source_kind::endpoint, handle, registration); }
i64 context::add_notification(u64 handle, u64& registration) { return add(source_kind::notification, handle, registration); }
i64 context::add_timer(u64 absolute_ns, u64& registration) { return add(source_kind::timer, absolute_ns, registration); }

i64 context::probe_device(source& item, u64, event& output) {
    device_output observed{};
    const i64 failure = device::irq_wait(item.value, item.acknowledged, immediate, observed);
    if (failure == device_timeout) return 0;
    if (failure == device_stale || failure == device_closed) {
        item.closed = true;
        output = {item.registration, event_kind::closed, 0}; return 1;
    }
    if (failure) return failure;
    if (observed.token != item.value || !observed.generation ||
        (item.generation && item.generation != observed.generation) || observed.offset <= item.acknowledged ||
        observed.attributes != device_attribute_irq || observed.rights || observed.length || observed.address)
        return device_io;
    item.generation = observed.generation;
    output = {item.registration, event_kind::device_irq, observed.offset}; return 1;
}

i64 context::add_device_irq(u64 token, u64 acknowledged, u64& registration) {
    registration = 0;
    lock();
    if (!owned()) { unlock(); return device_denied; }
    if (!opened_ || active()) { unlock(); return device_busy; }
    if (!token) { unlock(); return device_invalid; }
    source* available = nullptr;
    for (auto& item : sources_) {
        if (!item.registration && !available) available = &item;
        if (item.registration && item.kind == source_kind::device_irq && item.value == token)
            { unlock(); return device_invalid; }
    }
    if (!available || !next_registration_) { unlock(); return device_resources; }
    source candidate{};
    candidate.kind = source_kind::device_irq; candidate.value = token;
    candidate.acknowledged = acknowledged; candidate.probe = probe_device;
    event observed{};
    const i64 probed = probe_device(candidate, 0, observed);
    if (probed < 0 || candidate.closed) { unlock(); return candidate.closed ? device_stale : probed; }
    registration = candidate.registration = next_registration_++;
    *available = candidate;
    unlock(); return 0;
}

i64 context::acknowledge_device_irq(u64 registration, u64 sequence) {
    lock();
    if (!owned()) { unlock(); return device_denied; }
    if (!opened_ || active()) { unlock(); return device_busy; }
    for (auto& item : sources_) if (item.registration && item.registration == registration) {
        if (item.kind != source_kind::device_irq) { unlock(); return device_invalid; }
        if (!sequence || sequence != item.delivered || sequence <= item.acknowledged)
            { unlock(); return device_stale; }
        const i64 failure = device::irq_ack(item.value, sequence);
        if (!failure) { item.acknowledged = sequence; item.delivered = 0; }
        unlock(); return failure;
    }
    unlock(); return device_stale;
}

i64 context::probe_irq_event(source& item, u64, event& output) {
    const i64 observed = sdk::irq_event(irq_event_action::wait, item.value, immediate);
    if (observed == process_error_would_block) return 0;
    if (observed == process_error_denied) {
        item.closed = true;
        output = {item.registration, event_kind::closed, 0}; return 1;
    }
    if (observed <= 0) return observed ? observed : process_error_state;
    output = {item.registration, event_kind::irq_event, static_cast<u64>(observed)}; return 1;
}

i64 context::add_irq_event(u64 token, u64& registration) {
    registration = 0;
    lock();
    if (!owned()) { unlock(); return process_error_denied; }
    if (!opened_ || active()) { unlock(); return process_error_busy; }
    if (!token) { unlock(); return process_error_invalid; }
    source* available = nullptr;
    for (auto& item : sources_) {
        if (!item.registration && !available) available = &item;
        if (item.registration && item.kind == source_kind::irq_event && item.value == token)
            { unlock(); return process_error_invalid; }
    }
    if (!available || !next_registration_) { unlock(); return process_error_resources; }
    source candidate{};
    candidate.kind = source_kind::irq_event; candidate.value = token; candidate.probe = probe_irq_event;
    event observed{};
    const i64 probed = probe_irq_event(candidate, 0, observed);
    if (probed < 0 || candidate.closed)
        { unlock(); return candidate.closed ? process_error_denied : probed; }
    registration = candidate.registration = next_registration_++;
    *available = candidate;
    unlock(); return 0;
}

i64 context::remove(u64 registration) {
    lock();
    if (!owned()) { unlock(); return error(ipc_v1_error::denied); }
    if (!opened_ || active()) { unlock(); return error(ipc_v1_error::busy); }
    for (auto& item : sources_) if (item.registration && item.registration == registration) {
        if (item.pending_bits) { unlock(); return error(ipc_v1_error::busy); }
        if (item.kernel_id) {
            ipc_v1_wait_set_remove request{};
            request.wait_set_handle = wait_set_; request.source_id = item.kernel_id;
            const i64 failure = ipc_v1::wait_set_remove(request);
            if (failure) { unlock(); return failure; }
        }
        if (item.release) item.release(item);
        item = {};
        unlock(); return 0;
    }
    unlock(); return error(ipc_v1_error::stale_token);
}

i64 context::discard_notification(u64 registration) {
    lock();
    if (!owned()) { unlock(); return error(ipc_v1_error::denied); }
    if (!opened_ || active()) { unlock(); return error(ipc_v1_error::busy); }
    for (auto& item : sources_) if (item.registration && item.registration == registration) {
        if (item.kind != source_kind::notification) { unlock(); return error(ipc_v1_error::invalid_argument); }
        item.pending_bits = 0;
        unlock(); return 0;
    }
    unlock(); return error(ipc_v1_error::stale_token);
}

// A native notification wait consumes bits. Retain every returned bit before
// observing cancellation, expiry or output capacity, including blocking wakes.
// Coalescing is the notification's existing OR semantics, never an event count.
i64 context::retain(const ipc_v1_wait_event* events, u32 count) {
    if (count > ipc_v1_max_wait_set_sources) return error(ipc_v1_error::state);
    i64 failure = 0;
    for (u32 index = 0; index < count; ++index) {
        const auto& value = events[index];
        if (value.source_id == cancel_source_) {
            if (value.kind == static_cast<u32>(ipc_v1_wait_event_kind::closed))
                failure = error(ipc_v1_error::closed);
            else if (value.kind != static_cast<u32>(ipc_v1_wait_event_kind::notification))
                failure = error(ipc_v1_error::state);
            continue;
        }
        source* found = nullptr;
        for (auto& item : sources_) if (item.registration && item.kernel_id == value.source_id) found = &item;
        if (!found) { failure = error(ipc_v1_error::state); continue; }
        if (value.kind == static_cast<u32>(ipc_v1_wait_event_kind::closed)) found->closed = true;
        else if (found->kind == source_kind::notification &&
                 value.kind == static_cast<u32>(ipc_v1_wait_event_kind::notification) && value.value)
            found->pending_bits |= value.value;
        else if (found->kind != source_kind::endpoint ||
                 value.kind != static_cast<u32>(ipc_v1_wait_event_kind::endpoint_ready))
            failure = error(ipc_v1_error::state);
    }
    return failure;
}

i64 context::start(u64 deadline, u64& id) {
    id = 0;
    lock();
    if (!owned()) { unlock(); return error(ipc_v1_error::denied); }
    if (!opened_ || active() || waiting_) { unlock(); return error(ipc_v1_error::busy); }
    if (deadline != infinite && deadline > last_time) { unlock(); return error(ipc_v1_error::invalid_argument); }
    if (!next_wait_) { unlock(); return error(ipc_v1_error::resources); }
    u64 bits = 0;
    const i64 drained = ipc_v1::notification_wait(cancel_note_, immediate, bits);
    if (drained && drained != error(ipc_v1_error::would_block)) { unlock(); return drained; }
    const i64 failure = now(entered_);
    if (failure) { unlock(); return failure; }
    for (auto& item : sources_) if (item.registration && item.begin) item.begin(item);
    id = wait_id_ = next_wait_++;
    deadline_ = deadline; terminal_ = outcome::pending; terminal_error_ = 0; collected_ = false;
    terminal_domain_ = error_domain::ipc_v1; terminal_registration_ = 0;
    unlock(); return 0;
}

i64 context::cancel(u64 id) {
    lock();
    if (!owned()) { unlock(); return error(ipc_v1_error::denied); }
    if (!id || id != wait_id_) { unlock(); return error(ipc_v1_error::stale_token); }
    if (!active() || terminal_ != outcome::pending) { unlock(); return error(ipc_v1_error::state); }
    const i64 signalled = ipc_v1::notification_signal(cancel_signal_);
    if (signalled) { unlock(); return signalled; }
    u64 sampled = 0;
    const i64 failure = now(sampled);
    if (failure) {
        terminal_ = outcome::failed; terminal_error_ = failure;
        unlock(); return failure;
    }
    // A waiter awakened by signal cannot arbitrate until this lock is released.
    // Endpoint messages stay queued. Any business notification bits consumed
    // by a concurrent native wake are retained before the collector returns.
    terminal_ = expired(deadline_, sampled) ? outcome::timed_out : outcome::cancelled;
    const i64 answer = terminal_ == outcome::cancelled ? 0 : error(ipc_v1_error::timeout);
    unlock(); return answer;
}

result context::finish(outcome state, i64 failure, u32 count, u32 required,
                       error_domain domain, u64 registration) {
    if (terminal_ == outcome::pending) {
        terminal_ = state; terminal_error_ = failure;
        terminal_domain_ = domain; terminal_registration_ = registration;
    }
    collected_ = true; waiting_ = false;
    return {wait_id_, terminal_, count, required, terminal_error_, terminal_domain_, terminal_registration_};
}

result context::wait(u64 id, event* output, u32 capacity) {
    lock();
    if (!owned()) { unlock(); return rejected(id, error(ipc_v1_error::denied)); }
    if (!id || id != wait_id_) { unlock(); return rejected(id, error(ipc_v1_error::stale_token)); }
    if (!active() || waiting_) { unlock(); return rejected(id, error(ipc_v1_error::busy)); }
    if ((!output && capacity) || capacity > max_sources)
        { unlock(); return rejected(id, error(ipc_v1_error::invalid_argument)); }
    waiting_ = true;
    i64 unknown = 0;
    u64 unknown_source = 0;
    for (;;) {
        if (terminal_ != outcome::pending) {
            const auto answer = finish(terminal_); unlock(); return answer;
        }
        u64 sampled = 0;
        i64 failure = now(sampled);
        if (failure) { const auto answer = finish(outcome::failed, failure); unlock(); return answer; }
        if (expired(deadline_, sampled)) {
            const auto answer = unknown
                ? finish(outcome::failed, unknown, 0, 0, error_domain::descriptor, unknown_source)
                : finish(outcome::timed_out);
            unlock(); return answer;
        }
        ipc_v1_wait_event native[ipc_v1_max_wait_set_sources]{};
        ipc_v1_wait_set_wait request{};
        request.handle = wait_set_; request.deadline_ns = immediate;
        request.events = reinterpret_cast<u64>(native); request.capacity = ipc_v1_max_wait_set_sources;
        failure = ipc_v1::wait_set_wait(request);
        if (failure && failure != error(ipc_v1_error::would_block)) {
            const auto answer = finish(outcome::failed, failure); unlock(); return answer;
        }
        failure = retain(native, request.count_out);
        if (failure) { const auto answer = finish(outcome::failed, failure); unlock(); return answer; }
        event selected[max_sources]{};
        u32 count = 0;
        u64 next_deadline = deadline_;
        i64 source_failure = 0;
        error_domain source_domain = error_domain::ipc_v1;
        u64 failed_source = 0;
        unknown = 0; unknown_source = 0;
        for (auto& item : sources_) if (item.registration) {
            if (item.kind == source_kind::timer) {
                if (!item.armed) continue;
                if (item.value <= sampled) selected[count++] = {item.registration, event_kind::timer, item.value};
                else if (next_deadline != immediate && item.value < next_deadline) next_deadline = item.value;
            } else if (item.pending_bits) {
                selected[count++] = {item.registration, event_kind::notification, item.pending_bits};
            } else if (item.closed) {
                selected[count++] = {item.registration,
                    item.kind == source_kind::descriptor ? event_kind::descriptor_ready : event_kind::closed,
                    item.kind == source_kind::descriptor ? item.value : 0};
            } else if (item.probe) {
                event observed{};
                const i64 probed = item.probe(item, entered_, observed);
                if (probed == 1) selected[count++] = observed;
                else if (probed == probe_unknown) {
                    if (!unknown) { unknown = item.probe_error; unknown_source = item.registration; }
                } else if (probed < 0) {
                    if (!source_failure) {
                        source_failure = probed; failed_source = item.registration;
                        source_domain = item.kind == source_kind::descriptor
                            ? error_domain::descriptor : item.kind == source_kind::irq_event
                            ? error_domain::process : error_domain::device;
                    }
                }
                const u64 next_probe = sampled > last_time - probe_interval_ns ? last_time : sampled + probe_interval_ns;
                if (next_deadline != immediate && next_probe < next_deadline) next_deadline = next_probe;
            } else if (item.kind == source_kind::endpoint) for (u32 index = 0; index < request.count_out; ++index) {
                if (native[index].source_id != item.kernel_id) continue;
                if (native[index].kind != static_cast<u32>(ipc_v1_wait_event_kind::endpoint_ready) &&
                    native[index].kind != static_cast<u32>(ipc_v1_wait_event_kind::closed)) {
                    const auto answer = finish(outcome::failed, error(ipc_v1_error::state)); unlock(); return answer;
                }
                selected[count++] = {item.registration,
                    native[index].kind == static_cast<u32>(ipc_v1_wait_event_kind::closed)
                        ? event_kind::closed : event_kind::endpoint_ready, 0};
                break;
            }
        }
        // Recheck the original deadline at the one terminal serialization point.
        failure = now(sampled);
        if (failure) { const auto answer = finish(outcome::failed, failure); unlock(); return answer; }
        if (expired(deadline_, sampled)) {
            const auto answer = source_failure
                ? finish(outcome::failed, source_failure, 0, 0, source_domain, failed_source)
                : unknown ? finish(outcome::failed, unknown, 0, 0, error_domain::descriptor, unknown_source)
                : finish(outcome::timed_out);
            unlock(); return answer;
        }
        if (count > capacity) {
            const auto answer = finish(outcome::output_full, error(ipc_v1_error::buffer_too_small), 0, count);
            unlock(); return answer;
        }
        if (count) {
            for (u32 index = 0; index < count; ++index) {
                output[index] = selected[index];
                for (auto& item : sources_) if (item.registration == selected[index].registration) {
                    if (selected[index].kind == event_kind::timer) item.armed = false;
                    if (selected[index].kind == event_kind::notification) item.pending_bits = 0;
                    if (selected[index].kind == event_kind::device_irq) item.delivered = selected[index].value;
                }
            }
            const auto answer = finish(outcome::ready, 0, count, count); unlock(); return answer;
        }
        if (source_failure) {
            const auto answer = finish(outcome::failed, source_failure, 0, 0, source_domain, failed_source);
            unlock(); return answer;
        }
        if (deadline_ == immediate) {
            const auto answer = unknown
                ? finish(outcome::failed, unknown, 0, 0, error_domain::descriptor, unknown_source)
                : finish(outcome::not_ready);
            unlock(); return answer;
        }
        // The kernel rechecks readiness atomically when arming. Endpoint events
        // are hints, never receive/ACK. Consumed notifications are buffered
        // immediately on return, before collecting any terminal outcome.
        request = {};
        request.handle = wait_set_; request.deadline_ns = next_deadline;
        request.events = reinterpret_cast<u64>(native); request.capacity = ipc_v1_max_wait_set_sources;
        unlock();
        failure = ipc_v1::wait_set_wait(request);
        lock();
        if (!failure) failure = retain(native, request.count_out);
        if (failure && failure != error(ipc_v1_error::timeout) && failure != error(ipc_v1_error::would_block) &&
            terminal_ == outcome::pending) {
            const auto answer = finish(outcome::failed, failure); unlock(); return answer;
        }
    }
}
}
