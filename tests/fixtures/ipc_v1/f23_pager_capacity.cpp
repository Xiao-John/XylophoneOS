// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "../vm2/shared_pager_fixture.hpp"
#include <xos/thread_core.hpp>

namespace {
using namespace shared_pager_fixture;

constexpr char service_name[] = "f23_pager_capacity";
constexpr u32 group_size = ipc_v1_max_queue_per_endpoint;
constexpr u32 groups = ipc_v1_max_pending_calls / group_size;
constexpr u64 rpc_window = 90'000'000'000ull;
constexpr u64 probe_window = 5'000'000'000ull;
constexpr u64 read_address = address;
constexpr u64 write_address = address + peer_stride;
constexpr u32 changed_at = 13;
constexpr u8 changed = 0xac;
static_assert(groups * group_size == ipc_v1_max_pending_calls);

u64 rpc_endpoints[groups]{};
alignas(page_bytes) u8 source[page_bytes];

u64 rpc_caller(void* argument) {
    const auto index = static_cast<u32>(reinterpret_cast<u64>(argument));
    ipc_v1_call call{};
    call.handle = rpc_endpoints[index / group_size];
    call.label = index + 1;
    call.deadline_ns = now() + rpc_window;
    expect(ipc_v1::call(call), 0, "f23_rpc_delivered");
    need(call.phase_out == static_cast<u32>(ipc_v1_call_phase::replied) &&
         call.reply_label_out == call.label, "f23_rpc_reply_identity");
    return index + 1;
}

void reply_one(u32 group) {
    ipc_v1_receive receive_request{};
    receive_request.handle = rpc_endpoints[group];
    expect(ipc_v1::receive(receive_request), 0, "f23_receive_ordinary");
    need(receive_request.reply_token_out && receive_request.label_out > group * group_size &&
         receive_request.label_out <= (group + 1) * group_size, "f23_rpc_group_identity");
    ipc_v1_reply reply{};
    reply.reply_token = receive_request.reply_token_out;
    reply.label = receive_request.label_out;
    expect(ipc_v1::reply(reply), 0, "f23_reply_ordinary");
}

int hold_rpc(file::client& files, const char* prefix) {
    expect(thread::configure_extended(ipc_v1_max_pending_calls + 1), 0, "f23_extended_thread_profile");
    for (auto& endpoint : rpc_endpoints)
        expect(ipc_v1::endpoint_create(ipc_v1_right_all, endpoint), 0, "f23_create_rpc_endpoint");
    u64 workers[ipc_v1_max_pending_calls]{};
    for (u32 i = 0; i < ipc_v1_max_pending_calls; ++i)
        expect(thread::create(workers[i], rpc_caller, reinterpret_cast<void*>(static_cast<u64>(i)),
                              thread_stack_min), 0, "f23_create_rpc_caller");

    receipt("F23_RPC_WORKERS", sdk::pid(), ipc_v1_max_pending_calls);
    wait_gate(files, prefix, 'a');
    reply_one(0);
    receipt("F23_RPC_RELEASED_ONE", sdk::pid(), 1);
    wait_gate(files, prefix, 'd');
    for (u32 group = 0; group < groups; ++group)
        for (u32 index = (group == 0 ? 1u : 0u); index < group_size; ++index) reply_one(group);
    for (u32 i = 0; i < ipc_v1_max_pending_calls; ++i) {
        u64 reply = 0;
        expect(thread::join(workers[i], reply), 0, "f23_join_rpc_caller");
        need(reply == i + 1, "f23_all_rpc_completed");
    }
    receipt("F23_RPC_DRAINED", sdk::pid(), ipc_v1_max_pending_calls);
    return 0;
}

int probe_rpc(bool admitted) {
    u64 endpoint = 0;
    expect(ipc_v1::endpoint_create(ipc_v1_right_all, endpoint), 0, "f23_spare_rpc_endpoint");
    ipc_v1_call call{};
    call.handle = endpoint;
    call.deadline_ns = now() + (admitted ? probe_window : short_timeout);
    receipt("F23_PROBE_STARTED", sdk::pid(), admitted ? 1 : 0);
    expect(ipc_v1::call(call), ipc_error(admitted ? ipc_v1_error::timeout : ipc_v1_error::resources),
           "f23_system_admission_result");
    need(call.phase_out == static_cast<u32>(ipc_v1_call_phase::not_delivered) &&
         call.reply_length_out == 0 && call.reply_label_out == 0, "f23_no_rpc_delivery");
    receipt("F23_PROBE_FINISHED", sdk::pid(), admitted ? 1 : 0);
    return 0;
}

void offer(ipc_channel stream, u64 endpoint, u64 peer) {
    send(stream, endpoint);
    need(receive(stream) == cookie, "f23_client_consent_ready");
    u64 delegated = 0;
    expect(ipc_v1::endpoint_delegate(endpoint, peer, badge, call_right, delegated),
           0, "f23_delegate_pager");
    need(delegated != 0, "f23_delegated_handle");
    send(stream, delegated);
    need(receive(stream) == badge, "f23_confirm_delegation");
}

u64 accept(ipc_channel stream, u64 peer) {
    const u64 offered = receive(stream);
    u64 authorization = 0;
    expect(ipc_v1::delegation_authorize(peer, ipc_v1_object_kind::endpoint, call_right,
        authorization, offered, badge), 0, "f23_accept_pager");
    send(stream, cookie);
    const u64 alias = receive(stream);
    u64 confirmed = 0;
    expect(ipc_v1::delegation_finish(authorization, confirmed), 0, "f23_finish_consent");
    need(alias && alias == confirmed, "f23_confirm_received_alias");
    send(stream, badge);
    return alias;
}

u64 hold_fault(u64 endpoint, const char* phase) {
    ipc_v1_page_fault_message fault{};
    u64 token = 0, caller = 0;
    expect(ipc_v1::pager_receive(endpoint, fault, token, caller, now() + long_timeout), 0,
           "f23_receive_cold_fault");
    need(caller == badge && fault.backing_cookie == cookie && fault.page_index == 0 &&
         fault.deadline_ns > now(), "f23_fault_authority");
    receipt(phase, sdk::pid(), fault.page_index);
    return token;
}

int provider(file::client& files, const char* path, const char* prefix) {
    u64 endpoints[2]{};
    for (auto& endpoint : endpoints)
        expect(ipc_v1::pager_endpoint_create(endpoint), 0, "f23_create_pager_endpoint");
    u32 handle = 0, size = 0, version = 0;
    expect(files.open(path, file::read_only, handle, size, version), 0, "f23_open_source_file");
    file::retained_page_source pin(files);
    expect(pin.retain(handle), 0, "f23_retain_source");
    expect(files.close(handle), 0, "f23_close_original_file");
    need(pin.size() == page_bytes && pin.inode(), "f23_pin_identity");
    expect(pin.read_page(0, source), page_bytes, "f23_read_immutable_file_page");

    expect(sdk::ipc_name_publish(service_name), 0, "f23_publish_control");
    receipt("F23_PROVIDER_READY", sdk::pid(), 2);
    ipc_channel stream{};
    expect(sdk::ipc_name_accept(stream), 0, "f23_accept_control");
    u64 peer = 0;
    expect(sdk::ipc_endpoint_peer(stream.receive, peer), 0, "f23_authenticate_client");
    need(peer && peer != sdk::pid(), "f23_distinct_client");
    for (const auto endpoint : endpoints) offer(stream, endpoint, peer);
    expect(sdk::ipc_name_unpublish(service_name), 0, "f23_remove_control_name");

    const u64 read = hold_fault(endpoints[0], "F23_READ_PENDING");
    wait_gate(files, prefix, 'r');
    expect(ipc_v1::pager_supply(read, reinterpret_cast<u64>(source)), 0, "f23_supply_cold_read");
    const u64 grant = make_grant(reinterpret_cast<u64>(source), page_bytes, read_grant | manage_grant);
    const u64 write = hold_fault(endpoints[1], "F23_WRITE_PENDING");
    wait_gate(files, prefix, 's');
    expect(ipc_v1::pager_supply_grant(write, grant, 0), 0, "f23_supply_cold_cow");
    wait_gate(files, prefix, 'z');
    expect(ipc_v1::grant_release(grant), 0, "f23_release_grant");
    expect(pin.read_page(0, source), page_bytes, "f23_read_source_after_cow");
    need(source[changed_at] == expected_byte(changed_at), "f23_original_file_unchanged");
    expect(pin.close(), 0, "f23_release_content_pin");
    receipt("F23_PROVIDER_DONE", sdk::pid(), 0);
    return 0;
}

int consumer(file::client& files, u64 provider_pid, const char* prefix) {
    ipc_channel stream{};
    expect(sdk::ipc_name_connect(service_name, stream), 0, "f23_connect_provider");
    u64 provider = 0;
    expect(sdk::ipc_endpoint_peer(stream.receive, provider), 0, "f23_authenticate_provider");
    need(provider == provider_pid, "f23_expected_provider");
    const u64 read = accept(stream, provider);
    const u64 write = accept(stream, provider);
    vm_capacity_info before{}, after{};
    expect(sdk::vm_capacity(before), 0, "f23_before_pager_usage");
    expect(sdk::vm_map_pager(read_address, page_bytes, read, cookie, long_timeout),
           vm_error_resources, "f23_no_credit_when_all_calls_occupied");
    expect(sdk::vm_capacity(after), 0, "f23_after_denied_usage");
    need(after.other_used == before.other_used &&
         after.other_reserved_bytes == before.other_reserved_bytes &&
         after.other_committed_bytes == before.other_committed_bytes, "f23_denial_preserves_vm");
    receipt("F23_MAP_DENIED", sdk::pid(), 0);
    wait_gate(files, prefix, 'm');
    expect(sdk::vm_map_pager(read_address, page_bytes, read, cookie, long_timeout),
           static_cast<i64>(read_address), "f23_retry_original_alias");
    expect(sdk::vm_map_pager_private(write_address, page_bytes, write, cookie, long_timeout),
           static_cast<i64>(write_address), "f23_second_range_shares_credit");
    receipt("F23_TWO_MAPPED", sdk::pid(), 2);
    wait_gate(files, prefix, 'g');
    const auto* left = reinterpret_cast<const volatile u8*>(read_address);
    need(left[changed_at] == expected_byte(changed_at), "f23_cold_read_bytes");
    receipt("F23_READ_DONE", sdk::pid(), left[changed_at]);
    wait_gate(files, prefix, 'w');
    auto* right = reinterpret_cast<volatile u8*>(write_address);
    *right = changed; // First access to the private region is a real CPU store.
    need(*right == changed && left[0] == expected_byte(0), "f23_private_write_isolated");
    receipt("F23_WRITE_DONE", sdk::pid(), *right);
    wait_gate(files, prefix, 'u');
    expect(sdk::vm_unmap_pager(read_address, page_bytes), 0, "f23_unmap_first");
    receipt("F23_ONE_UNMAPPED", sdk::pid(), 1);
    wait_gate(files, prefix, 'v');
    expect(sdk::vm_unmap_pager(write_address, page_bytes), 0, "f23_unmap_last");
    receipt("F23_BOTH_UNMAPPED", sdk::pid(), 0);
    return 0;
}
}

extern "C" int xos_user_main(const xos::startup_info* startup) {
    using namespace pager_fixture;
    need(startup && startup->argc >= 2, "f23_fixture_arguments");
    const auto args = reinterpret_cast<const char* const*>(startup->argv);
    if (sdk::equal(args[1], "probe") && startup->argc == 3)
        return probe_rpc(sdk::equal(args[2], "admitted"));
    file::client files{};
    need(files.init(), "f23_files");
    if (sdk::equal(args[1], "rpc") && startup->argc == 3) return hold_rpc(files, args[2]);
    if (sdk::equal(args[1], "provider") && startup->argc == 4) return provider(files, args[2], args[3]);
    if (sdk::equal(args[1], "consumer") && startup->argc == 4) return consumer(files, parse(args[2]), args[3]);
    fail("f23_mode");
}
