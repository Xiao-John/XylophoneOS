// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/pcm_service_abi.hpp>
#include <xos/sdk.hpp>
#include <xos/thread_abi.hpp>

namespace xos::pcm {
class session_client {
public:
    session_client() = default;
    session_client(const session_client&) = delete;
    session_client& operator=(const session_client&) = delete;
    ~session_client() { disconnect(); }
    i64 connect(u64 expected_pid) {
        if (!expected_pid || channel_.send) return invalid;
        if (sdk::ipc_name_connect(service_name, channel_)) { disconnect(); return closed; }
        u64 send_peer = 0, receive_peer = 0;
        if (sdk::ipc_endpoint_peer(channel_.send, send_peer) || sdk::ipc_endpoint_peer(channel_.receive, receive_peer) ||
            send_peer != expected_pid || receive_peer != expected_pid) { disconnect(); return denied; }
        generation_ = 0; sequence_ = 1;
        snapshot value{};
        const i64 clock = sdk::syscall(sys_clock_monotonic);
        if (clock < 0) { disconnect(); return io; }
        return status(value, u64(clock) + 3000000000ull);
    }
    void disconnect() {
        if (channel_.send) (void)sdk::ipc_channel_close(channel_.send);
        if (channel_.receive) (void)sdk::ipc_channel_close(channel_.receive);
        channel_ = {}; generation_ = 0;
    }
    i64 write(const void* samples, u32 frames, u64 deadline) {
        if ((!samples && frames) || frames > payload_bytes / frame_bytes) return invalid;
        message request{}, reply{};
        request.action = operation::write; request.frames = frames;
        request.rate = sample_rate; request.channel_count = channels; request.format = format_s16le;
        if (frames) __builtin_memcpy(request.data, samples, frames * frame_bytes);
        return exchange(request, reply, deadline);
    }
    i64 status(snapshot& value, u64 deadline) {
        message request{}, reply{};
        request.action = generation_ ? operation::status : operation::information;
        const i64 result = exchange(request, reply, deadline);
        if (result) return result;
        if (reply.frames != sizeof(value)) { disconnect(); return io; }
        __builtin_memcpy(&value, reply.data, sizeof(value));
        if (value.rate != sample_rate || value.channel_count != channels || value.format != format_s16le ||
            value.capacity_frames != queue_frames || value.session_capacity != max_sessions ||
            value.sessions > max_sessions || value.generation != generation_ ||
            value.consumed > value.submitted || value.submitted > value.accepted ||
            value.cancelled > value.accepted - value.submitted) { disconnect(); return io; }
        return 0;
    }
    i64 cancel(u64 deadline) { return simple(operation::cancel, deadline); }
    i64 close(u64 deadline) { const i64 result = simple(operation::close, deadline); disconnect(); return result; }
    i64 stop(u64 deadline) { return simple(operation::stop, deadline); }
    i64 drain(u64 deadline) {
        for (;;) {
            const i64 result = simple(operation::drain, deadline);
            if (result != would_block) return result;
            const i64 clock = sdk::syscall(sys_clock_monotonic);
            if (clock < 0) { disconnect(); return io; }
            if (u64(clock) >= deadline) return timeout;
            const u64 next = deadline - u64(clock) < 1000000 ? deadline : u64(clock) + 1000000;
            if (sdk::syscall(sys_sleep_until, next)) { disconnect(); return io; }
        }
    }
private:
    ipc_channel channel_{};
    u64 generation_ = 0, sequence_ = 1;
    i64 simple(operation action, u64 deadline) {
        message request{}, reply{}; request.action = action;
        return exchange(request, reply, deadline);
    }
    i64 exchange(message& request, message& reply, u64 deadline) {
        if (!channel_.send || !sequence_) return closed;
        request.revision = version; request.sequence = sequence_++;
        request.deadline = deadline; request.object = generation_;
        bool sent = false;
        for (;;) {
            const i64 clock = sdk::syscall(sys_clock_monotonic);
            if (clock < 0 || u64(clock) >= deadline || deadline - u64(clock) > max_request_ns) {
                disconnect(); return clock < 0 ? io : timeout;
            }
            if (!sent) {
                const u32 size = header_bytes + (request.action == operation::write ? request.frames * frame_bytes : 0);
                const i64 result = sdk::ipc_send(channel_.send, &request, size);
                if (!result) sent = true;
                else if (result != -4) { disconnect(); return closed; }
            }
            if (sent) {
                const i64 received = sdk::ipc_recv(channel_.receive, &reply, sizeof(reply));
                if (received != -3) {
                    const i64 finished = sdk::syscall(sys_clock_monotonic);
                    if (finished < 0 || u64(finished) >= deadline) { disconnect(); return finished < 0 ? io : timeout; }
                    const bool info = request.action == operation::information || request.action == operation::status;
                    const u32 payload = info && !reply.result ? sizeof(snapshot) : 0;
                    if (received != i64(header_bytes + payload) || reply.revision != version ||
                        reply.action != request.action || reply.sequence != request.sequence || reply.deadline ||
                        !reply.object || (generation_ && reply.object != generation_) || reply.reserved || reply.flags ||
                        reply.rate || reply.channel_count || reply.format || reply.frames != payload ||
                        (reply.result > 0 && (request.action != operation::write || u64(reply.result) > request.frames))) {
                        disconnect(); return received < 0 ? closed : io;
                    }
                    generation_ = reply.object;
                    return reply.result;
                }
            }
            const u64 next = deadline - u64(clock) < 1000000 ? deadline : u64(clock) + 1000000;
            if (sdk::syscall(sys_sleep_until, next)) { disconnect(); return io; }
        }
    }
};
}
