// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
// Host-side identities and byte frames for the production Interactium dispatcher.
#include <cassert>
#include <initializer_list>
#include <cstdio>
#include <cstring>
#include "../../src/user/interactium/dispatcher.hpp"

using namespace xos;
using namespace xos::interactium;
using control_wire::client_role;

namespace {
struct endpoint final : session_transport {
    u64 pid = 0, generation = 0;
    bool alive = true;
    u64 authenticated_owner() const override { return pid; }
    bool authenticates_image(u64 owner, u64 image) const override {
        return alive && pid == owner && generation == image;
    }
    bool closed() const override { return !alive; }
    bool reply_drained() const override { return true; }
    i32 receive(u8*, u32, u32&) override { return transport_again; }
    i32 send(const u8*, u32) override { return transport_again; }
};

struct peer {
    endpoint transport;
    protocol_dispatcher dispatcher;
    u64 sequence = 0;
    wire_header reply{};
    u8 body[4096 - sizeof(wire_header)]{};
    peer(service& model, admission_table& grants, u64 issuer, u64 pid, client_role role,
         u32 requested, u32 granted) : dispatcher(model, pid) {
        transport.pid = pid;
        transport.generation = 7;
        assert(grants.authorize(issuer, pid, 7, role, 1) == 0);
        const auto ticket = grants.attach(pid, 7, &transport);
        assert(ticket);
        dispatcher.bind(model, pid, true, &grants, ticket);
        const hello_payload hello{1, requested, 800, 600};
        assert(call(message_type::hello, 0, &hello, sizeof(hello)) == 0);
        assert(reply.type == message_type::hello_reply && read<hello_reply_payload>().capabilities == granted);
    }
    template<class T> T read() const {
        assert(reply.payload_length == sizeof(T));
        T result{};
        std::memcpy(&result, body, sizeof(T));
        return result;
    }
    i64 call(message_type type, u64 object, const void* data = nullptr, u32 bytes = 0, u32 capacity = 4096) {
        u8 request[4096]{}, response[4096]{};
        u32 size = 0;
        const wire_header header{protocol_version, u32(sizeof(wire_header)) + bytes, type, 0, ++sequence,
                                 dispatcher.session().value, object, bytes, 0};
        std::memcpy(request, &header, sizeof(header));
        if (bytes) std::memcpy(request + sizeof(header), data, bytes);
        const auto status = dispatcher.dispatch(request, header.size, response, capacity, size);
        if (status) { assert(!size); return status; }
        std::memcpy(&reply, response, sizeof(reply));
        assert(reply.sequence == sequence && reply.size == size && size == sizeof(reply) + reply.payload_length);
        assert(reply.payload_length <= sizeof(body));
        std::memcpy(body, response + sizeof(reply), reply.payload_length);
        return reply.type == message_type::ack ? read<status_payload>().result : 0;
    }
    u64 create(window_role role = window_role::normal, i32 x = 10) {
        const create_window_payload request{x, 10, 20, 20, role, 0, 0};
        assert(!call(message_type::create_window, 0, &request, sizeof(request)));
        return reply.object;
    }
    i64 list(u64 pid, u64 generation = 7) {
        const application_windows_payload query{pid, generation};
        return call(message_type::application_windows, 0, &query, sizeof(query));
    }
    application_windows_reply windows(u64 pid) {
        assert(!list(pid) && reply.type == message_type::application_windows && !reply.object);
        const auto answer = read<application_windows_reply>();
        assert(!answer.reserved && answer.count <= max_windows_per_session);
        const application_window empty{};
        for (u32 i = answer.count; i < max_windows_per_session; ++i)
            assert(!std::memcmp(&answer.windows[i], &empty, sizeof(empty)));
        return answer;
    }
    i64 manage(u64 pid, u64 object, window_action action, u64 generation = 7, u32 capacity = 4096) {
        const manage_window_payload operation{pid, generation, action, 0};
        return call(message_type::manage_window, object, &operation, sizeof(operation), capacity);
    }
    bool take(u64 object, input_kind kind, u32 code = 0) {
        if (call(message_type::input, object)) return false;
        const auto input = read<input_payload>();
        return input.kind == kind && input.code == code && input.input_sequence;
    }
    bool empty(u64 object) { return call(message_type::input, object) == -3; }
};

void key(service& model, u32 kind, u32 code, u32 modifiers = 0) {
    display_event event{};
    event.kind = kind; event.code = code; event.modifiers = modifiers;
    event.sequence = 1;
    assert(model.queue_input(event));
}
}
