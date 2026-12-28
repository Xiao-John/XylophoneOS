// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/sdk.hpp>
#include <xos/interactium_abi.hpp>
#include <xos/thread_abi.hpp>
#include <xos/ipc_v1.hpp>
#include <xos/vm_abi.hpp>

namespace xos::interactium {

// One serialized transaction per object. Every wait uses the caller's original
// absolute deadline. Failure closes this session: mutations are never replayed.
class client {
    ipc_channel channel_{};
    u64 service_pid_ = 0, session_ = 0, sequence_ = 0;
    u32 capabilities_ = 0;
    u64 shared_grant_ = 0, shared_token_ = 0, shared_address_ = 0;
    ipc_v1::grant_receive_state shared_receive_{};

    static void copy(void* out, const void* in, u32 size) {
        auto* destination = static_cast<u8*>(out);
        const auto* source = static_cast<const u8*>(in);
        for (u32 i = 0; i < size; ++i) destination[i] = source[i];
    }
    bool peer_matches() const {
        u64 send_peer = 0, receive_peer = 0;
        return service_pid_ != 0 && sdk::ipc_endpoint_peer(channel_.send, send_peer) == 0 &&
               sdk::ipc_endpoint_peer(channel_.receive, receive_peer) == 0 &&
               send_peer == service_pid_ && receive_peer == service_pid_;
    }
    i64 fail(i64 result) { close(); return result; }

public:
    client() = default;
    client(const client&) = delete;
    client& operator=(const client&) = delete;
    ~client() { close(); }
    u64 session() const { return session_; }
    u64 service_pid() const { return service_pid_; }
    u32 capabilities() const { return capabilities_; }
    u64 shared_buffer_handle() const { return shared_grant_; }
    u32 tile_capacity() const { return shared_grant_ ? shared_buffer_bytes : 4000; }
    // A transient pin/output failure retains the handle or authorization so a
    // later explicit retry can finish cleanup. No process-wide query/steal.
    i64 recover_shared_buffer() {
        const i64 pending = shared_receive_.discard();
        if (pending) return pending;
        if (shared_grant_) {
            const i64 released = ipc_v1::grant_release(shared_grant_);
            if (released && released != static_cast<i64>(ipc_v1_error::invalid_handle)) return released;
            shared_grant_ = shared_address_ = 0;
        }
        return 0;
    }
    void close() {
        if (channel_.send != 0) (void)sdk::ipc_channel_close(channel_.send);
        channel_ = {}; service_pid_ = session_ = sequence_ = 0;
        capabilities_ = 0;
        shared_token_ = 0;
        (void)recover_shared_buffer();
    }

    i64 exchange(message_type type, u64 object, const void* payload, u32 size,
                 const void* pixels, u32 pixel_bytes, wire_header& reply,
                 void* reply_body, u32 reply_capacity, u32& reply_bytes, u64 deadline) {
        reply = {}; reply_bytes = 0;
        const u64 total = sizeof(wire_header) + u64(size) + pixel_bytes;
        if (total > 4096 || (size && !payload) || (pixel_bytes && !pixels) || !reply_body ||
            !peer_matches() || sequence_ == ~u64(0)) return fail(process_error_invalid);
        if (static_cast<u64>(sdk::syscall(sys_clock_monotonic)) >= deadline)
            return fail(thread_error_timeout);
        alignas(8) u8 buffer[4096]{};
        const wire_header request{protocol_version, u32(total), type, 0, ++sequence_,
                                  session_, object, size + pixel_bytes, 0};
        copy(buffer, &request, sizeof(request));
        if (size) copy(buffer + sizeof(request), payload, size);
        if (pixel_bytes) copy(buffer + sizeof(request) + size, pixels, pixel_bytes);
        i64 result = sdk::ipc_wait_until(channel_.send, ipc_wait_mode::send, deadline);
        if (result == 0) result = sdk::ipc_send(channel_.send, buffer, total);
        if (result == 0) result = sdk::ipc_wait_until(channel_.receive, ipc_wait_mode::receive, deadline);
        if (result != 0) return fail(result);
        result = sdk::ipc_recv(channel_.receive, buffer, sizeof(buffer));
        if (result < i64(sizeof(wire_header)) || !peer_matches()) return fail(process_error_state);
        copy(&reply, buffer, sizeof(reply));
        if (reply.version != protocol_version || reply.size != u32(result) ||
            reply.sequence != request.sequence || reply.flags != 0 || reply.reserved != 0 ||
            reply.payload_length != u32(result) - sizeof(wire_header) ||
            reply.payload_length > reply_capacity ||
            (type != message_type::hello && reply.session != session_) ||
            (type != message_type::create_window && reply.object != object))
            return fail(process_error_invalid);
        if (static_cast<u64>(sdk::syscall(sys_clock_monotonic)) >= deadline)
            return fail(thread_error_timeout);
        reply_bytes = reply.payload_length;
        copy(reply_body, buffer + sizeof(wire_header), reply_bytes);
        return 0;
    }

private:
    i64 connect(u64 expected_service_pid, u64 deadline, u32 capabilities) {
        if (channel_.send != 0) return process_error_invalid;
        if (capabilities & ~known_capabilities) return process_error_invalid;
        const i64 cleanup = recover_shared_buffer();
        if (cleanup) return cleanup;
        i64 result = sdk::ipc_name_connect("interactium", channel_);
        if (result != 0) return result;
        service_pid_ = expected_service_pid;
        if (!service_pid_ && (sdk::ipc_endpoint_peer(channel_.send, service_pid_) || !service_pid_))
            return fail(process_error_denied);
        // exchange checks both endpoints against this PID before and after
        // every request, including hello. No message supplies the peer PID.
        const hello_payload hello{protocol_version, capabilities, 800, 600};
        hello_reply_payload body{}; wire_header reply{}; u32 bytes = 0;
        result = exchange(message_type::hello, 0, &hello, sizeof(hello), nullptr, 0,
                          reply, &body, sizeof(body), bytes, deadline);
        if (result != 0) return result;
        if (reply.type != message_type::hello_reply || bytes != sizeof(body) ||
            body.server_version != protocol_version || (body.capabilities & ~capabilities) != 0 || body.reserved != 0 ||
            body.screen_width != 800 || body.screen_height != 600 || reply.session == 0 ||
            body.session_epoch != reply.session) return fail(process_error_invalid);
        session_ = reply.session;
        capabilities_ = body.capabilities;
        return 0;
    }

public:
    i64 open(u64 expected_service_pid, u64 deadline, u32 capabilities = 0) {
        if (!expected_service_pid) return process_error_invalid;
        return connect(expected_service_pid, deadline, capabilities);
    }

    // Ordinary window clients that receive no controller channel can bind to
    // the named channel's kernel-reported peer. This grants no management role.
    i64 open_named(u64 deadline, u32 capabilities = 0) {
        return connect(0, deadline, capabilities);
    }

    i64 application_windows(u64 pid, u64 generation, application_windows_reply& out, u64 deadline) {
        out = {};
        if (!(capabilities_ & capability_shell_windows)) return -4;
        if (!pid || !generation) return process_error_invalid;
        const application_windows_payload request{pid, generation};
        application_windows_reply body{};
        wire_header reply{};
        u32 bytes = 0;
        const i64 result = exchange(message_type::application_windows, 0, &request, sizeof(request),
                                    nullptr, 0, reply, &body, sizeof(body), bytes, deadline);
        if (result) return result;
        if (reply.type == message_type::ack && bytes == sizeof(status_payload)) {
            status_payload value{};
            copy(&value, &body, sizeof(value));
            return value.result < 0 ? value.result : fail(process_error_invalid);
        }
        if (reply.type != message_type::application_windows || bytes != sizeof(body) ||
            body.count > max_windows_per_session || body.reserved) return fail(process_error_invalid);
        for (u32 i = 0; i < max_windows_per_session; ++i) {
            const auto& item = body.windows[i];
            if (item.reserved) return fail(process_error_invalid);
            if (i >= body.count) {
                if (item.object || item.x || item.y || item.width || item.height || item.flags)
                    return fail(process_error_invalid);
                continue;
            }
            if (!item.object || !item.width || !item.height || item.width > 800 || item.height > 600 ||
                (item.flags & ~(window_visible | window_active | window_minimized | window_accepts_close)) ||
                ((item.flags & window_active) && !(item.flags & window_visible)) ||
                ((item.flags & window_minimized) && (item.flags & window_visible)))
                return fail(process_error_invalid);
            for (u32 j = 0; j < i; ++j)
                if (item.object == body.windows[j].object) return fail(process_error_invalid);
        }
        out = body;
        return 0;
    }

    i64 manage_window(u64 object, u64 pid, u64 generation, window_action action, u64 deadline) {
        if (!(capabilities_ & capability_shell_windows)) return -4;
        if (!object || !pid || !generation || action < window_action::activate || action > window_action::request_close)
            return process_error_invalid;
        const manage_window_payload request{pid, generation, action, 0};
        return status(message_type::manage_window, object, &request, sizeof(request), deadline);
    }

    // Existing callers request one exact address. A client that owns its
    // placement policy may also offer adjacent lower, non-overlapping slots.
    i64 acquire_shared_buffer(u64 address, u64 deadline, u32 candidate_count = 1) {
        if (!(capabilities_ & capability_shared_tiles)) return -4;
        if (shared_token_ || shared_grant_ || shared_receive_.pending()) return -3;
        if (!candidate_count || candidate_count > ipc_v1_max_grant_mappings_system ||
            address < vm_arena_begin || address % vm_page_size ||
            address > vm_arena_end - shared_buffer_bytes ||
            (candidate_count - 1) > (address - vm_arena_begin) / shared_buffer_bytes ||
            !peer_matches()) return process_error_invalid;
        ipc_v1_feature_query features{};
        const u64 needed = static_cast<u64>(ipc_v1_feature::bulk_grant) |
            static_cast<u64>(ipc_v1_feature::grant_release) | static_cast<u64>(ipc_v1_feature::delegation_consent);
        if (ipc_v1::query_features(features, false, true, true) ||
            (features.supported_features & needed) != needed) return -4;
        i64 result = shared_receive_.authorize(service_pid_, 3);
        if (result) return result;
        wire_header reply{}; shared_buffer_payload binding{}; u32 bytes = 0;
        result = exchange(message_type::acquire_shared_buffer, 0, nullptr, 0, nullptr, 0,
                          reply, &binding, sizeof(binding), bytes, deadline);
        const i64 finished = shared_receive_.finish();
        if (result || finished) return fail(result ? result : finished);
        if (reply.type == message_type::ack && bytes == sizeof(status_payload)) {
            status_payload status{}; copy(&status, &binding, sizeof(status));
            const i64 cleanup = shared_receive_.discard();
            if (cleanup) return fail(cleanup);
            return status.result ? status.result : fail(process_error_invalid);
        }
        if (reply.type != message_type::acquire_shared_buffer || bytes != sizeof(binding) ||
            binding.bytes != shared_buffer_bytes || binding.reserved || !binding.grant_handle ||
            shared_receive_.received_handle() != binding.grant_handle) return fail(process_error_invalid);
        u64 map = 0, length = 0;
        // Only an address refusal leaves this grant available for another
        // placement. Never repeat authorization, acquisition or an IPC exchange.
        for (;;) {
            result = ipc_v1::grant_map(binding.grant_handle, address, ipc_v1_grant_access::read_write, map, length);
            if (result != static_cast<i64>(ipc_v1_error::address) || --candidate_count == 0) break;
            if (static_cast<u64>(sdk::syscall(sys_clock_monotonic)) >= deadline)
                return fail(thread_error_timeout);
            address -= shared_buffer_bytes;
        }
        if (result || length != shared_buffer_bytes) return fail(result ? result : process_error_state);
        shared_grant_ = shared_receive_.take_handle();
        shared_token_ = binding.grant_handle;
        shared_address_ = address;
        return 0;
    }

    i64 release_shared_buffer(u64 deadline) {
        if (!shared_token_) return recover_shared_buffer();
        const i64 cleanup = recover_shared_buffer();
        if (cleanup) return cleanup;
        const shared_buffer_payload binding{shared_token_, 0, 0};
        const i64 result = status(message_type::release_shared_buffer, 0, &binding, sizeof(binding), deadline);
        if (!result) shared_token_ = 0;
        return result;
    }

    i64 status(message_type type, u64 object, const void* payload, u32 size, u64 deadline,
               const void* pixels = nullptr, u32 pixel_bytes = 0, u64* created = nullptr) {
        status_payload body{}; wire_header reply{}; u32 bytes = 0;
        const i64 result = exchange(type, object, payload, size, pixels, pixel_bytes, reply,
                                    &body, sizeof(body), bytes, deadline);
        if (result != 0) return result;
        if (reply.type != message_type::ack || bytes != sizeof(body)) return fail(process_error_invalid);
        if (created && body.result == 0) {
            if (reply.object == 0) return fail(process_error_invalid);
            *created = reply.object;
        }
        return body.result;
    }
    i64 create(const create_window_payload& request, u64& object, u64 deadline) {
        object = 0;
        return status(message_type::create_window, 0, &request, sizeof(request), deadline, nullptr, 0, &object);
    }
    i64 configure(u64 object, const configure_payload& request, u64 deadline) {
        return status(message_type::configure, object, &request, sizeof(request), deadline);
    }
    i64 begin(u64 object, const frame_payload& request, u64 deadline) {
        return status(message_type::begin_frame, object, &request, sizeof(request), deadline);
    }
    i64 tile(u64 object, const tile_payload& request, const void* pixels, u32 size, u64 deadline) {
        if (shared_grant_) {
            if (!pixels || !size || size != request.source_length || size > shared_buffer_bytes ||
                !peer_matches()) return fail(process_error_invalid);
            const i64 sampled = sdk::syscall(sys_clock_monotonic);
            if (sampled < 0 || static_cast<u64>(sampled) >= deadline) return fail(thread_error_timeout);
            // This upload mapping is connection-scoped, not a durable shared
            // allocation. A failed transport closes it and stops future writes.
            auto* destination = reinterpret_cast<volatile u8*>(shared_address_);
            const auto* source = static_cast<const u8*>(pixels);
            for (u32 i = 0; i < size; ++i) destination[i] = source[i];
            const shared_tile_payload upload{request, shared_token_, 0, 0};
            return status(message_type::write_shared_tile, object, &upload, sizeof(upload), deadline);
        }
        return status(message_type::write_tile, object, &request, sizeof(request), deadline, pixels, size);
    }
    i64 commit(u64 object, u64 serial, u64 deadline) {
        const commit_payload request{serial, 0, 0};
        return status(message_type::commit_frame, object, &request, sizeof(request), deadline);
    }
    i64 write_clipboard(u64 object, u64 input_sequence, const u8* data, u32 size, u64 deadline) {
        if (!(capabilities_ & capability_text_clipboard)) return -4;
        if (!object || !input_sequence || size > clipboard_limit || (size && !data)) return process_error_invalid;
        u32 offset = 0;
        do {
            const clipboard_part part{input_sequence, offset, size};
            const u32 count = clipboard_amount(offset, size);
            const i64 result = status(message_type::clipboard_write, object, &part, sizeof(part), deadline,
                                      count ? data + offset : nullptr, count);
            if (result) return result < 0 ? result : fail(process_error_invalid);
            offset += count;
        } while (offset < size);
        return 0;
    }
    // The caller publishes the assembled text only after the last valid part.
    i64 read_clipboard(u64 object, u64 input_sequence, u32 offset, clipboard_packet& packet, u64 deadline) {
        if (!(capabilities_ & capability_text_clipboard)) return -4;
        if (!object || !input_sequence || offset >= clipboard_limit) return process_error_invalid;
        const clipboard_part request{input_sequence, offset, 0};
        wire_header reply{};
        u32 bytes = 0;
        const i64 result = exchange(message_type::clipboard_read, object, &request, sizeof(request),
                                    nullptr, 0, reply, &packet, sizeof(packet), bytes, deadline);
        if (result) return result;
        if (reply.type == message_type::ack && bytes == sizeof(status_payload)) {
            status_payload ack{};
            copy(&ack, &packet, sizeof(ack));
            return ack.result < 0 ? ack.result : fail(process_error_invalid);
        }
        const auto& part = packet.part;
        if (reply.type != message_type::clipboard_read || bytes < sizeof(part) ||
            part.input_sequence != input_sequence || part.offset != offset || part.total > clipboard_limit ||
            (offset && part.total <= offset) || bytes != sizeof(part) + clipboard_amount(offset, part.total))
            return fail(process_error_invalid);
        return 0;
    }
    i64 publish_appearance(u64 object, appearance_scheme scheme, u64 deadline) {
        if (!(capabilities_ & capability_appearance)) return -4;
        const appearance_payload value{scheme, 0};
        if (!object || !valid_appearance(value)) return process_error_invalid;
        const auto rc = status(message_type::publish_appearance, object, &value, sizeof(value), deadline);
        return rc > 0 ? fail(process_error_invalid) : rc;
    }
private:
    i64 poll_state(u64 object, input_state_reply& state, appearance_snapshot* appearance, u64 deadline) {
        if (!(capabilities_ & capability_input_state) ||
            (appearance && !(capabilities_ & capability_appearance))) return -4;
        const auto op = appearance ? message_type::input_appearance : message_type::input_state;
        const u32 expected = appearance ? sizeof(input_appearance_reply) : sizeof(input_state_reply);
        wire_header reply{};
        input_appearance_reply packet{};
        const auto& value = packet.input;
        u32 bytes = 0;
        const auto result = exchange(op, object, nullptr, 0, nullptr, 0,
                                     reply, &packet, expected, bytes, deadline);
        if (result) return result;
        if (reply.type == message_type::ack && bytes == sizeof(status_payload)) {
            status_payload status{};
            copy(&status, &value, sizeof(status));
            return status.result < 0 ? status.result : fail(process_error_invalid);
        }
        if (reply.type != op || bytes != expected || value.reserved ||
            (value.flags & ~(input_focused | input_present))) return fail(process_error_invalid);
        if (value.flags & input_present) {
            if (!value.event.input_sequence || value.event.kind < input_kind::key_press ||
                value.event.kind > input_kind::close ||
                (value.event.kind == input_kind::close && !(capabilities_ & capability_close_event)))
                return fail(process_error_invalid);
        } else {
            const auto* empty = reinterpret_cast<const u8*>(&value.event);
            for (u32 i = 0; i < sizeof(value.event); ++i)
                if (empty[i]) return fail(process_error_invalid);
        }
        if (appearance) {
            const auto& snapshot = packet.appearance;
            if (!valid_appearance(snapshot.value) ||
                (!snapshot.revision && snapshot.value.scheme != appearance_scheme::midnight))
                return fail(process_error_invalid);
            *appearance = snapshot;
        }
        state = value;
        return 0;
    }
public:
    i64 input_state(u64 object, input_state_reply& state, u64 deadline) {
        return poll_state(object, state, nullptr, deadline);
    }
    i64 input_appearance(u64 object, input_appearance_reply& reply, u64 deadline) {
        return poll_state(object, reply.input, &reply.appearance, deadline);
    }
    i64 input(u64 object, input_payload& event, u64 deadline) {
        wire_header reply{}; u8 body[sizeof(input_payload)]{}; u32 bytes = 0;
        const i64 result = exchange(message_type::input, object, nullptr, 0, nullptr, 0,
                                    reply, body, sizeof(body), bytes, deadline);
        if (result != 0) return result;
        if (reply.type == message_type::ack && bytes == sizeof(status_payload)) {
            status_payload value{}; copy(&value, body, sizeof(value)); return value.result;
        }
        if (reply.type != message_type::input || bytes != sizeof(event)) return fail(process_error_invalid);
        copy(&event, body, sizeof(event)); return 0;
    }
};

} // namespace xos::interactium
