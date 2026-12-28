// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once

#include <xos/device_abi.hpp>
#include <xos/net_abi.hpp>
#include <xos/net_service_client.hpp>
#include <xos/pcm_service_abi.hpp>

namespace xos::driver_probe {

enum class kind : u8 { net_stack, net_raw, pcm_output };

namespace detail {

// One deadline covers publication, connection, handshake and the final reply.
// Only the appearance of a name is retried. No command is ever resubmitted.
template<typename connect_fn>
inline i64 await_publication(u64 deadline, i64 timeout, i64 io, i64 missing, connect_fn connect) {
    for (;;) {
        const i64 now = sdk::syscall(sys_clock_monotonic);
        if (now < 0) return io;
        if (u64(now) >= deadline) return timeout;
        const i64 result = connect();
        if (result != missing) return result;
        const u64 wake = deadline - u64(now) < thread_tick_ns ? deadline : u64(now) + thread_tick_ns;
        if (sdk::syscall(sys_sleep_until, wake)) return io;
    }
}

// The raw SDK authenticates only one endpoint, and PCM connect starts a new
// independent deadline. Keep the stricter controller transport private here.
struct control_channel {
    ipc_channel channel{};
    const bool audio;
    explicit control_channel(bool pcm_driver) : audio(pcm_driver) {}
    control_channel(const control_channel&) = delete;
    control_channel& operator=(const control_channel&) = delete;
    ~control_channel() {
        if (channel.send) (void)sdk::ipc_channel_close(channel.send);
        if (channel.receive) (void)sdk::ipc_channel_close(channel.receive);
    }
    i64 open(u64 pid, u64 deadline) {
        const char* name = audio ? pcm::service_name : net::service_name;
        const i64 result = await_publication(deadline, audio ? pcm::timeout : device_timeout,
            audio ? pcm::io : device_io, ipc_error_name_not_found,
            [&] { return sdk::ipc_name_connect(name, channel); });
        if (result) return result;
        u64 sender = 0, receiver = 0;
        if (sdk::ipc_endpoint_peer(channel.send, sender) || sdk::ipc_endpoint_peer(channel.receive, receiver) ||
            sender != pid || receiver != pid) return audio ? pcm::denied : device_denied;
        return 0;
    }

    // Reuse one message buffer. A successful send is the point after which a
    // lost stop reply must be reported as an unknown outcome.
    template<typename message>
    i64 exchange(message& buffer, u32 bytes, u64 deadline, bool& submitted) {
        const i64 timeout = audio ? pcm::timeout : device_timeout;
        const i64 io = audio ? pcm::io : device_io;
        const i64 closed = audio ? pcm::closed : device_closed;
        const i64 before = sdk::syscall(sys_clock_monotonic);
        if (before < 0) return io;
        if (u64(before) >= deadline) return timeout;
        if (sdk::ipc_send(channel.send, &buffer, bytes)) return closed;
        submitted = true;
        const i64 waited = sdk::ipc_wait_until(channel.receive, ipc_wait_mode::receive, deadline);
        if (waited) return waited == thread_error_timeout ? timeout : closed;
        const i64 received = sdk::ipc_recv(channel.receive, &buffer, sizeof(buffer));
        const i64 after = sdk::syscall(sys_clock_monotonic);
        if (after < 0) return io;
        if (u64(after) >= deadline) return timeout;
        return received < 0 ? closed : received;
    }
};

inline i64 network(control_channel& client, bool stopping, u64 deadline, bool& submitted, bool* rejected) {
    const auto action = stopping ? net::operation::stop : net::operation::information;
    net::message message{};
    message.version = net::version;
    message.action = action;
    message.sequence = 1;
    const i64 received = client.exchange(message, net::header_bytes, deadline, submitted);
    if (received < 0) return received;
    const u32 payload = stopping || message.result ? 0 : 6;
    if (received != net::header_bytes + payload || message.version != net::version ||
        message.action != action || message.sequence != 1 || message.reserved ||
        message.length != payload || message.result > 0) return device_io;
    if (rejected && stopping && message.result) *rejected = true;
    return message.result;
}

inline i64 audio(control_channel& client, bool stopping, u64 deadline, bool& submitted, bool* rejected) {
    u64 generation = 0;
    for (u64 sequence = 1; sequence <= 2; ++sequence) {
        const auto action = sequence == 1 ? pcm::operation::information :
                            stopping ? pcm::operation::stop : pcm::operation::status;
        pcm::message message{};
        message.revision = pcm::version;
        message.action = action;
        message.sequence = sequence;
        message.object = generation;
        message.deadline = deadline;
        bool sent = false;
        const i64 received = client.exchange(message, pcm::header_bytes, deadline, sent);
        if (action == pcm::operation::stop) submitted = sent;
        if (received < 0) return received;
        const u32 payload = action == pcm::operation::stop || message.result ? 0 : sizeof(pcm::snapshot);
        if (received != pcm::header_bytes + payload || message.revision != pcm::version ||
            message.action != action || message.sequence != sequence || message.deadline ||
            !message.object || (generation && message.object != generation) || message.result > 0 ||
            message.frames != payload || message.rate || message.channel_count || message.format ||
            message.flags || message.reserved) return pcm::io;
        if (rejected && action == pcm::operation::stop && message.result) *rejected = true;
        if (message.result || !payload) return message.result;
        generation = message.object;
        pcm::snapshot state{};
        __builtin_memcpy(&state, message.data, sizeof(state));
        if (state.rate != pcm::sample_rate || state.channel_count != pcm::channels ||
            state.format != pcm::format_s16le || state.capacity_frames != pcm::queue_frames ||
            state.session_capacity != pcm::max_sessions || state.sessions > pcm::max_sessions ||
            state.generation != generation || state.consumed > state.submitted ||
            state.submitted > state.accepted || state.cancelled > state.accepted - state.submitted) return pcm::io;
    }
    return 0;
}

inline i64 control(kind driver, u64 pid, u64 deadline, bool stopping, bool& submitted, bool* rejected) {
    if (rejected) *rejected = false;
    submitted = false;
    if (!pid || deadline == thread_deadline_infinite ||
        (driver != kind::net_stack && driver != kind::net_raw && driver != kind::pcm_output))
        return process_error_invalid;
    if (!stopping && driver == kind::net_stack) {
        net2::session_client client;
        // The SDK folds unsuccessful name lookups into closed. Only connect
        // failures are retried, never a failure after the request was issued.
        const i64 result = await_publication(deadline, net2::timeout, net2::io, net2::closed,
                                             [&] { return client.connect(pid); });
        if (result) return result;
        net2::resource_snapshot state{};
        return client.query_resources(deadline, state);
    }
    // Both network profiles implement the original controller-only v1 stop.
    const bool pcm_driver = driver == kind::pcm_output;
    control_channel client(pcm_driver);
    const i64 result = client.open(pid, deadline);
    if (result) return result;
    return pcm_driver ? audio(client, stopping, deadline, submitted, rejected)
                      : network(client, stopping, deadline, submitted, rejected);
}

} // namespace detail

inline i64 check(kind driver, u64 pid, u64 deadline_ns) {
    bool ignored = false;
    return detail::control(driver, pid, deadline_ns, false, ignored, nullptr);
}

inline i64 stop(kind driver, u64 pid, u64 deadline_ns, bool& submitted, bool* rejected = nullptr) {
    return detail::control(driver, pid, deadline_ns, true, submitted, rejected);
}

} // namespace xos::driver_probe
