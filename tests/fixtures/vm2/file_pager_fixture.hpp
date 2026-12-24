// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/file_client.hpp>
#include <xos/ipc_v1.hpp>
#include <xos/thread_abi.hpp>
#include <xos/vm.hpp>

namespace pager_fixture {
using namespace xos;
namespace sdk = xos::sdk;

constexpr u64 page_bytes = vm_page_size;
constexpr u64 address = vm_arena_begin + 0x50000000;
constexpr u64 mapping_bytes = 3 * page_bytes;
constexpr u32 file_bytes = 2 * vm_page_size + 37;
constexpr u64 cookie = 0x468135, badge = 0x274831;
constexpr u32 call_right = static_cast<u32>(ipc_v1_right::call);
constexpr u64 short_timeout = 2'000'000'000;
constexpr u64 long_timeout = 20'000'000'000;
constexpr char control_name[] = "f22_pager_control";

[[noreturn]] inline void fail(const char* check, i64 value = 0) {
    sdk::print("F22_PAGER_FAIL ");
    sdk::print(check);
    sdk::print(" result=");
    sdk::signed_decimal(value);
    sdk::print("\n");
    sdk::exit(1);
}

inline void expect(i64 actual, i64 wanted, const char* check) {
    if (actual != wanted) fail(check, actual);
}

inline void need(bool good, const char* check) {
    if (!good) fail(check);
}

inline u64 now() {
    const auto result = sdk::syscall(sys_clock_monotonic);
    if (result <= 0) fail("clock", result);
    return static_cast<u64>(result);
}

inline u64 parse(const char* value) {
    u64 result = 0;
    for (; *value; ++value) {
        need(*value >= '0' && *value <= '9' && result <= (~u64{0} - 9) / 10, "decimal");
        result = result * 10 + static_cast<u64>(*value - '0');
    }
    need(result != 0, "nonzero_decimal");
    return result;
}

inline void number(char*& text, u64 value) {
    char digits[20];
    u32 count = 0;
    do {
        digits[count++] = static_cast<char>('0' + value % 10);
        value /= 10;
    } while (value);
    while (count) *text++ = digits[--count];
}

inline void receipt(const char* prefix, u64 first, u64 second) {
    char line[100];
    char* end = line;
    while (*prefix) *end++ = *prefix++;
    *end++ = ' ';
    number(end, first);
    *end++ = ' ';
    number(end, second);
    *end++ = '\n';
    *end = 0;
    sdk::print(line);
}

inline void gate(file::client& files, const char* path) {
    if (sdk::equal(path, "-")) return;
    const u64 deadline = now() + long_timeout;
    for (;;) {
        u32 size = 0, version = 0;
        const i64 result = files.stat(path, size, version);
        if (!result) return;
        if (result != static_cast<i64>(file::status::not_found) || now() >= deadline) fail("gate", result);
        expect(sdk::syscall(sys_sleep_until, now() + 10'000'000), 0, "gate_sleep");
    }
}

inline void send(ipc_channel channel, const u64& value) {
    expect(sdk::ipc_wait_until(channel.send, ipc_wait_mode::send, now() + long_timeout), 0, "control_send_ready");
    expect(sdk::ipc_send(channel.send, &value, sizeof(value)), 0, "control_send");
}

inline u64 receive(ipc_channel channel) {
    u64 value = 0;
    expect(sdk::ipc_wait_until(channel.receive, ipc_wait_mode::receive, now() + long_timeout), 0, "control_receive_ready");
    expect(sdk::ipc_recv(channel.receive, &value, sizeof(value)), sizeof(value), "control_receive");
    return value;
}

inline u8 expected_byte(u64 offset) {
    return static_cast<u8>(((offset * 37) ^ (offset / 31)) + 9);
}
}
