// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Production shared-buffer backend and dispatcher over modeled sys88 results.
// This checks userspace state machines, not kernel mapping/permission execution.
#include <cassert>
#include <cstdio>
#include <cstring>
#include "../src/user/interactium/dispatcher.hpp"
#include "../src/user/interactium/ipc_shared_buffer.hpp"
using namespace xos;
using namespace xos::interactium;
namespace model {
struct grant { u64 handle = 0, address = 0, peer = 0; bool delegated = false; };
grant grants[4]{};
u64 next_handle = 100;
bool consent = true, pinned = false, fail_map = false;
u32 allocated() { u32 count = 0; for (const auto& item : grants) count += item.handle != 0; return count; }
grant* find(u64 handle) { for (auto& item : grants) if (item.handle == handle) return &item; return nullptr; }
}
namespace xos::sdk {
i64 syscall(u64 number, u64 action, u64 argument, u64) {
    assert(number == sys_ipc_v1);
    using namespace model;
    if (action == static_cast<u64>(ipc_v1_action::grant_create)) {
        auto& request = *reinterpret_cast<ipc_v1_grant_create*>(argument);
        assert(request.source == 0 && request.length == shared_buffer_bytes && request.rights == 15);
        for (auto& item : grants) if (!item.handle) {
            item.handle = ++next_handle;
            request.handle_out = item.handle; request.length_out = request.length; return 0;
        }
        return static_cast<i64>(ipc_v1_error::resources);
    }
    if (action == static_cast<u64>(ipc_v1_action::grant_map)) {
        auto& request = *reinterpret_cast<ipc_v1_grant_map*>(argument);
        assert(request.access == static_cast<u32>(ipc_v1_grant_access::read));
        if (fail_map) return static_cast<i64>(ipc_v1_error::address);
        auto* item = find(request.handle); assert(item);
        item->address = request.address;
        std::memset(reinterpret_cast<void*>(request.address), 0, shared_buffer_bytes);
        request.map_id_out = request.handle; request.length_out = shared_buffer_bytes; return 0;
    }
    if (action == static_cast<u64>(ipc_v1_action::grant_delegate)) {
        auto& request = *reinterpret_cast<ipc_v1_object_delegate*>(argument);
        auto* item = find(request.handle); assert(item && request.rights == 3 && !request.badge);
        if (!consent) return static_cast<i64>(ipc_v1_error::denied);
        item->peer = request.target_pid; item->delegated = true;
        request.handle_out = request.handle; return 0;
    }
    if (action == static_cast<u64>(ipc_v1_action::grant_close)) {
        const auto& request = *reinterpret_cast<const ipc_v1_object_close*>(argument);
        auto* item = find(request.handle);
        if (!item) return static_cast<i64>(ipc_v1_error::invalid_handle);
        if (pinned) return static_cast<i64>(ipc_v1_error::busy);
        *item = {}; return 0;
    }
    assert(false); return -1;
}
}
static surface_buffer surfaces[surface_capacity];
static u8 mapped[2][shared_buffer_bytes], snapshot[shared_buffer_bytes];
static u32 output[800 * 600];
struct peer {
    protocol_dispatcher dispatcher;
    u64 sequence = 0;
    wire_header reply{};
    u8 body[128]{};
    peer(service& manager, u64 owner, shared_buffer_backend* shared, u32 capabilities)
        : dispatcher(manager, owner, shared) {
        const hello_payload hello{protocol_version, capabilities, 800, 600};
        assert(call(message_type::hello, 0, &hello, sizeof(hello)) == 0);
    }
    i64 call(message_type type, u64 object, const void* payload = nullptr, u32 bytes = 0) {
        u8 request[4096]{}, response[4096]{}; u32 response_size = 0;
        const wire_header header{protocol_version, u32(sizeof(wire_header)) + bytes, type, 0,
            ++sequence, dispatcher.session().value, object, bytes, 0};
        std::memcpy(request, &header, sizeof(header));
        if (bytes) std::memcpy(request + sizeof(header), payload, bytes);
        const auto result = dispatcher.dispatch(request, header.size, response, sizeof(response), response_size);
        if (result) return result;
        std::memcpy(&reply, response, sizeof(reply));
        assert(reply.payload_length <= sizeof(body));
        std::memcpy(body, response + sizeof(reply), reply.payload_length);
        if (reply.type == message_type::ack) { status_payload status{};
            std::memcpy(&status, body, sizeof(status)); return status.result; }
        return 0;
    }
    u64 acquire() {
        assert(call(message_type::acquire_shared_buffer, 0) == 0);
        shared_buffer_payload binding{}; std::memcpy(&binding, body, sizeof(binding));
        assert(binding.grant_handle && binding.bytes == shared_buffer_bytes && !binding.reserved);
        return binding.grant_handle;
    }
    i64 release(u64 token) {
        const shared_buffer_payload binding{token, 0, 0};
        return call(message_type::release_shared_buffer, 0, &binding, sizeof(binding));
    }
};
int main() {
    service manager(surfaces);
    ipc_shared_buffer upload(reinterpret_cast<u64>(mapped[0]), snapshot, true);
    ipc_shared_buffer other_upload(reinterpret_cast<u64>(mapped[1]), snapshot, true);
    peer legacy(manager, 99, nullptr, 0);
    assert(legacy.call(message_type::acquire_shared_buffer, 0) == -4);
    peer a(manager, 100, &upload, capability_shared_tiles);
    hello_reply_payload hello{}; std::memcpy(&hello, a.body, sizeof(hello));
    assert(hello.capabilities == capability_shared_tiles);
    model::consent = false;
    assert(a.call(message_type::acquire_shared_buffer, 0) == -5 && model::allocated() == 0);
    model::consent = true; model::fail_map = true;
    assert(a.call(message_type::acquire_shared_buffer, 0) == -5 && model::allocated() == 0);
    model::fail_map = false;
    const u64 token = a.acquire();
    assert(upload.owned_by(100) && !upload.reusable() && model::allocated() == 1);
    assert(a.call(message_type::acquire_shared_buffer, 0) == -3);
    peer b(manager, 200, &other_upload, capability_shared_tiles);
    const u64 other_token = b.acquire();
    assert(model::allocated() == 2 && other_token != token);
    const create_window_payload create{0, 0, 128, 128, window_role::normal, 0, 0};
    assert(a.call(message_type::create_window, 0, &create, sizeof(create)) == 0);
    const u64 window = a.reply.object;
    const frame_payload frame{1, 128, 128, 512, pixel_format::argb8888_premultiplied, shared_buffer_bytes};
    assert(a.call(message_type::begin_frame, window, &frame, sizeof(frame)) == 0);
    const u32 color = 0xff208050;
    for (u32 i = 0; i < shared_buffer_bytes; i += 4) std::memcpy(mapped[0] + i, &color, 4);
    shared_tile_payload tile{{1, 0, 0, 128, 128, 0, shared_buffer_bytes, 0}, token, 0, 0};
    auto invalid = tile; invalid.buffer_offset = 4;
    assert(a.call(message_type::write_shared_tile, window, &invalid, sizeof(invalid)) == -1);
    invalid = tile; invalid.buffer_token = other_token;
    assert(a.call(message_type::write_shared_tile, window, &invalid, sizeof(invalid)) == -2);
    assert(a.call(message_type::write_shared_tile, window, &tile, sizeof(tile)) == 0);
    std::memset(mapped[0], 0xff, shared_buffer_bytes); // cannot alter accepted private staging
    assert(manager.compose(output, 800, 600, 0) && output[0] == 0x00101820);
    const commit_payload commit{1, 0, 0};
    assert(a.call(message_type::commit_frame, window, &commit, sizeof(commit)) == 0);
    assert(manager.compose(output, 800, 600, 0) && output[0] == (color & 0xffffff));
    auto next_frame = frame; next_frame.frame_serial = 2;
    assert(a.call(message_type::begin_frame, window, &next_frame, sizeof(next_frame)) == 0);
    tile.tile.frame_serial = 2;
    mapped[0][3] = 0; // invalid premultiplied alpha; complete validation before staging
    assert(a.call(message_type::write_shared_tile, window, &tile, sizeof(tile)) == -2);
    assert(a.call(message_type::cancel_frame, window) == 0);
    assert(manager.compose(output, 800, 600, 0) && output[0] == (color & 0xffffff));
    model::pinned = true;
    assert(a.release(token) == -3 && model::allocated() == 2 && !upload.reusable());
    assert(a.call(message_type::acquire_shared_buffer, 0) == -3);
    const u8* private_copy = nullptr;
    assert(!upload.snapshot(token, 0, 4, private_copy));
    model::pinned = false; upload.reap();
    assert(a.release(token) == 0 && model::allocated() == 1);
    assert(a.release(token) == -2);
    for (u32 i = 0; i < 32; ++i) {
        const u64 current = a.acquire();
        assert(current != token && model::allocated() == 2);
        assert(a.release(current) == 0 && model::allocated() == 1);
    }
    (void)a.acquire();
    a.dispatcher.transport_closed();
    assert(model::allocated() == 1 && upload.reusable() && other_upload.owned_by(200));
    assert(manager.observe_resources().windows.used == 0);
    b.dispatcher.transport_closed(); legacy.dispatcher.transport_closed();
    assert(model::allocated() == 0 && manager.observe_resources().sessions.used == 0);
    std::puts("MOBIUS_SHARED_BUFFER_HOST_PASS protocol_snapshot_revoke_recovery=1");
}
