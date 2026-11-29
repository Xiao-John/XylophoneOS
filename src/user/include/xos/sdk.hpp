// SPDX-License-Identifier: MIT AND Apache-2.0
// Historical MIT base; XOS changes from 2026-10-24 are Apache-2.0.
#pragma once
#include <xos/process_abi.hpp>
#include <xos/file_abi.hpp>
#include <xos/spawn.hpp>

namespace xos::sdk {
i64 syscall(u64 number, u64 first = 0, u64 second = 0, u64 third = 0);
u16 target_elf_machine();
inline i64 write(u32 handle, const void* data, u64 length) {
    return syscall(sys_handle_write, handle, reinterpret_cast<u64>(data), length);
}
inline i64 read(u32 handle, void* data, u64 length) {
    return syscall(sys_handle_read, handle, reinterpret_cast<u64>(data), length);
}
inline i64 close(u32 handle) { return syscall(sys_handle_close, handle); }
inline i64 ipc_send(u32 handle, const void* data, u64 length) {
    return syscall(4, handle, reinterpret_cast<u64>(data), length);
}
inline i64 ipc_recv(u32 handle, void* data, u64 length) {
    return syscall(5, handle, reinterpret_cast<u64>(data), length);
}
inline i64 ipc_send_buffer(u32 handle, const void* message, u64 message_bytes,
                           const void* buffer, u64 buffer_bytes) {
    const ipc_buffer_send_request request{reinterpret_cast<u64>(message), message_bytes,
                                          reinterpret_cast<u64>(buffer), buffer_bytes};
    return syscall(sys_ipc_buffer, static_cast<u64>(ipc_buffer_action::send), handle,
                   reinterpret_cast<u64>(&request));
}
inline i64 ipc_receive_buffer(u32 handle, void* message, u64 message_capacity,
                              void* buffer, u64 buffer_capacity, u64& buffer_bytes) {
    const ipc_buffer_receive_request request{reinterpret_cast<u64>(message), message_capacity,
        reinterpret_cast<u64>(buffer), buffer_capacity, reinterpret_cast<u64>(&buffer_bytes)};
    return syscall(sys_ipc_buffer, static_cast<u64>(ipc_buffer_action::receive), handle,
                   reinterpret_cast<u64>(&request));
}
inline i64 ipc_handles(u32& send_handle, u32& recv_handle) {
    u32 values[2]{};
    const i64 result = syscall(sys_ipc_handles, reinterpret_cast<u64>(values), 0, 0);
    if (result == 0) { send_handle = values[0]; recv_handle = values[1]; }
    return result;
}
inline i64 ipc_channel_create(u64 peer_pid, ipc_channel& channel) {
    return syscall(sys_ipc_endpoint, static_cast<u64>(ipc_endpoint_action::create), peer_pid,
                   reinterpret_cast<u64>(&channel));
}
inline i64 ipc_channel_revoke(u32 endpoint) {
    return syscall(sys_ipc_endpoint, static_cast<u64>(ipc_endpoint_action::revoke), endpoint, 0);
}
inline i64 ipc_endpoint_peer(u32 endpoint, u64& peer_pid) {
    return syscall(sys_ipc_endpoint, static_cast<u64>(ipc_endpoint_action::query_peer), endpoint,
                   reinterpret_cast<u64>(&peer_pid));
}
inline i64 ipc_channel_close(u32 endpoint) {
    return syscall(sys_ipc_endpoint, static_cast<u64>(ipc_endpoint_action::close), endpoint, 0);
}
inline i64 ipc_wait(u32 endpoint, ipc_wait_mode mode) {
    return syscall(sys_ipc_wait, endpoint, static_cast<u64>(mode), 0);
}
inline ipc_channel ipc_channel_for_peer(const ipc_channel& channel) {
    return {channel.receive, channel.send};
}
inline i64 ipc_name_publish(const char* name) {
    return syscall(sys_ipc_name, static_cast<u64>(ipc_name_action::publish),
                   reinterpret_cast<u64>(name), 0);
}
inline i64 ipc_name_unpublish(const char* name) {
    return syscall(sys_ipc_name, static_cast<u64>(ipc_name_action::unpublish),
                   reinterpret_cast<u64>(name), 0);
}
inline i64 ipc_name_connect(const char* name, ipc_channel& channel) {
    return syscall(sys_ipc_name, static_cast<u64>(ipc_name_action::connect),
                   reinterpret_cast<u64>(name), reinterpret_cast<u64>(&channel));
}
inline i64 ipc_name_try_accept(ipc_channel& channel) {
    return syscall(sys_ipc_name, static_cast<u64>(ipc_name_action::accept),
                   reinterpret_cast<u64>(&channel), 0);
}
inline i64 ipc_name_wait_accept() {
    return syscall(sys_ipc_name, static_cast<u64>(ipc_name_action::wait_accept), 0, 0);
}
inline i64 ipc_name_accept(ipc_channel& channel) {
    for (;;) {
        const i64 result = ipc_name_try_accept(channel);
        if (result != process_error_would_block) return result;
        const i64 waited = ipc_name_wait_accept();
        if (waited < 0) return waited;
    }
}
inline void yield() { (void)syscall(3); }
inline u64 ticks() { return static_cast<u64>(syscall(7)); }
inline u64 pid() { return static_cast<u64>(syscall(6)); }
[[noreturn]] void exit(i32 code);
usize length(const char* text);
void print(const char* text, u32 handle = 1);
void decimal(u64 value);
void signed_decimal(i64 value);
bool equal(const char* left, const char* right);
i64 spawn(u32 image, u32 argc, const char* const* argv);
i64 spawn_buffer(const char* name, const u8* bytes, u64 size, u32 argc,
                 const char* const* argv);
i64 spawn_file(const char* path, u32 argc, const char* const* argv);
inline i64 wait(u64 child, process_status& status) {
    return syscall(sys_process_wait, child, reinterpret_cast<u64>(&status));
}
inline process_stats stats() {
    process_stats result{};
    (void)syscall(sys_process_stats, reinterpret_cast<u64>(&result));
    return result;
}
}
