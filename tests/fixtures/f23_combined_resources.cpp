// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "vm2/file_pager_fixture.hpp"
#include <xos/net_service_client.hpp>

namespace {
using namespace xos;
using namespace pager_fixture;
constexpr u64 hold_ns = 600'000'000'000ull;
constexpr char file_path[] = "/f23dat";
constexpr char file_bytes[] = "f23-combined-retained";

bool present(file::client& files, const char* path) {
    u32 bytes = 0, version = 0;
    const auto result = files.stat(path, bytes, version);
    if (!result) return true;
    expect(result, static_cast<i64>(file::status::not_found), "gate_stat");
    return false;
}
void wait_gate(file::client& files, const char* path) {
    const auto deadline = now() + hold_ns;
    while (!present(files, path)) {
        need(now() < deadline, "combined_gate_timeout");
        expect(sdk::syscall(sys_sleep_until, now() + 50'000'000), 0, "combined_gate_sleep");
    }
}
u32 open_file(file::client& files) {
    u32 handle = 0, size = 0, version = 0;
    expect(files.open(file_path, file::read_only, handle, size, version), 0, "combined_open");
    need(handle && size == sizeof(file_bytes) - 1, "combined_file_open_shape");
    return handle;
}
void verify_contents(file::client& files, u32 handle) {
    char data[64]{};
    expect(files.read_at(handle, data, sizeof(data), 0), sizeof(file_bytes) - 1, "combined_read");
    need(sdk::equal(data, file_bytes), "combined_file_content");
}
void pipe_hold(const char* end_gate) {
    file::client files{}; need(files.init(), "pipe_files");
    pipe_handles pipes[8]{};
    for (auto& pipe : pipes) expect(sdk::syscall(sys_pipe_create, reinterpret_cast<u64>(&pipe)), 0, "pipe_create");
    receipt("COMBINED_PIPE_READY", sdk::pid(), 8);
    wait_gate(files, "/p_test");
    char value = 'P', result = 0;
    expect(sdk::syscall(sys_pipe_write, pipes[0].write_token, reinterpret_cast<u64>(&value), 1), 1, "pipe_write");
    expect(sdk::syscall(sys_pipe_read, pipes[0].read_token, reinterpret_cast<u64>(&result), 1), 1, "pipe_read");
    need(value == result, "pipe_roundtrip"); receipt("COMBINED_PIPE_PROGRESS", sdk::pid(), 1);
    wait_gate(files, end_gate);
    for (const auto& pipe : pipes) {
        expect(sdk::syscall(sys_pipe_close, pipe.read_token), 0, "pipe_close_read");
        expect(sdk::syscall(sys_pipe_close, pipe.write_token), 0, "pipe_close_write");
    }
}
void pipe_probe(bool allowed) {
    pipe_handles pipe{0x11223344, 0x55667788};
    const auto result = sdk::syscall(sys_pipe_create, reinterpret_cast<u64>(&pipe));
    if (!allowed) {
        expect(result, process_error_resources, "pipe_full");
        need(pipe.read_token == 0x11223344 && pipe.write_token == 0x55667788, "pipe_atomic");
    } else {
        expect(result, 0, "pipe_recovered");
        expect(sdk::syscall(sys_pipe_close, pipe.read_token), 0, "pipe_probe_close_read");
        expect(sdk::syscall(sys_pipe_close, pipe.write_token), 0, "pipe_probe_close_write");
    }
    receipt("COMBINED_PIPE_PROBE", sdk::pid(), allowed);
}
void files_hold() {
    file::client files{}; need(files.init(), "files_init");
    const u32 source = open_file(files); u32 pin = 0, bytes = 0, inode = 0;
    expect(files.retain_pin(source, pin, bytes, inode), 0, "files_pin");
    expect(files.close(source), 0, "files_close_source");
    u32 handles[file::max_open - 1]{};
    for (auto& handle : handles) handle = open_file(files);
    u32 denied = 31, denied_size = 32, denied_version = 33;
    expect(files.open(file_path, file::read_only, denied, denied_size, denied_version),
           static_cast<i64>(file::status::full), "files_full");
    need(denied == 31 && denied_size == 32 && denied_version == 33, "files_atomic");
    verify_contents(files, pin); receipt("COMBINED_FILES_READY", sdk::pid(), file::max_open);
    wait_gate(files, "/f_one");
    const auto old = handles[0]; expect(files.close(old), 0, "files_return_one");
    expect(files.close(old), static_cast<i64>(file::status::bad_handle), "files_stale");
    handles[0] = open_file(files); need(handles[0] != old, "files_fresh_token");
    receipt("COMBINED_FILES_REUSED", sdk::pid(), file::max_open);
    wait_gate(files, "/f_end");
    for (const auto handle : handles) expect(files.close(handle), 0, "files_close");
    expect(files.close(pin), 0, "files_close_pin");
}
void files_peer() {
    file::client files{}; need(files.init(), "peer_files");
    const auto handle = open_file(files); verify_contents(files, handle);
    expect(files.close(handle), 0, "peer_close"); receipt("COMBINED_FILES_PEER", sdk::pid(), 1);
}
void ipc_hold() {
    file::client files{}; need(files.init(), "ipc_files");
    expect(ipc_v1::configure_handle_profile(16), 0, "ipc_profile");
    u64 grants[8]{}, bytes = 0, endpoint = 0, notification = 0, signal = 0, wait_set = 0;
    for (auto& grant : grants) expect(ipc_v1::grant_create(0, 4096, 15, grant, bytes), 0, "ipc_grant");
    expect(ipc_v1::endpoint_create(ipc_v1_right_all, endpoint), 0, "ipc_endpoint");
    expect(ipc_v1::notification_create(ipc_v1_notification_right_all, notification), 0, "ipc_notification");
    expect(ipc_v1::notification_delegate(notification, sdk::pid(), 1,
           static_cast<u32>(ipc_v1_notification_right::signal), signal), 0, "ipc_signal_handle");
    expect(ipc_v1::wait_set_create(ipc_v1_wait_set_right_all, wait_set), 0, "ipc_wait_set");
    receipt("COMBINED_IPC_READY", sdk::pid(), 8);
    wait_gate(files, "/i_test");
    expect(ipc_v1::notification_signal(signal), 0, "ipc_signal");
    u64 bits = 0; expect(ipc_v1::notification_wait(notification, 0, bits), 0, "ipc_wait");
    need(bits == 1, "ipc_notification_bits");
    receipt("COMBINED_IPC_PROGRESS", sdk::pid(), bits);
    wait_gate(files, "/i_one");
    expect(ipc_v1::grant_close(grants[0]), 0, "ipc_return_one"); grants[0] = 0;
    receipt("COMBINED_IPC_RETURNED", sdk::pid(), 1);
    wait_gate(files, "/i_end");
    for (const auto grant : grants) if (grant) expect(ipc_v1::grant_close(grant), 0, "ipc_close_grant");
    expect(ipc_v1::endpoint_close(endpoint), 0, "ipc_close_endpoint");
    expect(ipc_v1::handle_release(signal, ipc_v1_object_kind::notification), 0, "ipc_release_signal");
    expect(ipc_v1::notification_close(notification), 0, "ipc_close_notification");
    expect(ipc_v1::wait_set_close(wait_set), 0, "ipc_close_wait_set");
}
void grant_probe(bool allowed) {
    u64 grant = 0, bytes = 0;
    const auto result = ipc_v1::grant_create(0, 4096, 15, grant, bytes);
    if (allowed) { expect(result, 0, "grant_recovered"); expect(ipc_v1::grant_close(grant), 0, "grant_probe_close"); }
    else { expect(result, static_cast<i64>(ipc_v1_error::resources), "grant_full"); need(!grant && !bytes, "grant_atomic"); }
    receipt("COMBINED_GRANT_PROBE", sdk::pid(), allowed);
}
void network_gate(file::client& files, net2::session_client& client, const char* path) {
    const auto deadline = now() + hold_ns;
    while (!present(files, path)) {
        need(now() < deadline, "network_gate_timeout");
        net2::resource_snapshot sample{};
        expect(client.query_resources(now() + 5'000'000'000ull, sample), 0, "network_keepalive");
        expect(sdk::syscall(sys_sleep_until, now() + 250'000'000ull), 0, "network_gate_sleep");
    }
}
void network_hold(u64 service, u16 port, const char* nonce) {
    using namespace net2;
    need(sdk::length(nonce) == 32, "network_nonce");
    file::client files{}; need(files.init(), "network_files");
    session_client client; expect(client.connect(service), 0, "network_connect");
    capability_snapshot caps{}; expect(client.capabilities(now() + 5'000'000'000ull, caps, true), 0, "network_capabilities");
    need(caps.flags & capability_readiness_page, "network_readiness_capability");
    readiness_binding binding{}; expect(client.readiness_bind(now() + 5'000'000'000ull, binding), 0, "network_bind");
    u64 mapping = 0, length = 0;
    expect(ipc_v1::grant_map(binding.grant, 0x100000d00000ull, ipc_v1_grant_access::read, mapping, length), 0,
           "network_map");
    need(mapping && length == readiness_page_bytes, "network_mapping_shape");
    message request{}, reply{};
    request.action = operation::open; request.address = permitted_address; request.port = port;
    request.transport = protocol::udp; request.deadline = now() + 5'000'000'000ull;
    expect(client.request(request, reply), 0, "network_open_udp");
    const auto handle = reply.object; need(handle, "network_handle");
    receipt("COMBINED_NET_READY", sdk::pid(), binding.grant);
    network_gate(files, client, "/n_test");
    request = {}; request.action = operation::send; request.object = handle; request.length = 32;
    request.deadline = now() + 5'000'000'000ull;
    __builtin_memcpy(request.data, nonce, 32);
    expect(client.request(request, reply), 32, "network_send");
    const u64 deadline = now() + 10'000'000'000ull;
    for (;;) {
        request = {}; request.action = operation::receive; request.object = handle; request.flags = 32;
        request.deadline = deadline;
        const auto result = client.request(request, reply);
        if (result == would_block) { need(now() < deadline, "network_echo_timeout"); continue; }
        expect(result, 0, "network_echo");
        need(reply.length == 32 && !__builtin_memcmp(reply.data, nonce, 32), "network_echo_content"); break;
    }
    receipt("COMBINED_NET_PROGRESS", sdk::pid(), handle);
    network_gate(files, client, "/n_end");
    request = {}; request.action = operation::cancel; request.object = handle;
    request.deadline = now() + 5'000'000'000ull;
    expect(client.request(request, reply), 0, "network_cancel");
    expect(ipc_v1::grant_release(binding.grant), 0, "network_release_page");
    client.close();
}
}

extern "C" int xos_user_main(const xos::startup_info* startup) {
    using namespace xos;
    need(startup && startup->argc >= 2 && startup->argv, "combined_arguments");
    const auto args = reinterpret_cast<const char* const*>(startup->argv);
    if (sdk::equal(args[1], "pipe_hold")) { need(startup->argc == 3, "pipe_hold_args"); pipe_hold(args[2]); }
    else if (sdk::equal(args[1], "pipe_full")) pipe_probe(false);
    else if (sdk::equal(args[1], "pipe_free")) pipe_probe(true);
    else if (sdk::equal(args[1], "files_hold")) files_hold();
    else if (sdk::equal(args[1], "files_peer")) files_peer();
    else if (sdk::equal(args[1], "ipc_hold")) ipc_hold();
    else if (sdk::equal(args[1], "grant_full")) grant_probe(false);
    else if (sdk::equal(args[1], "grant_free")) grant_probe(true);
    else if (sdk::equal(args[1], "network_hold")) {
        need(startup->argc == 5, "network_args"); const u64 port = parse(args[3]);
        need(port <= 65535, "network_port"); network_hold(parse(args[2]), static_cast<u16>(port), args[4]);
    } else fail("combined_mode");
    return 0;
}
