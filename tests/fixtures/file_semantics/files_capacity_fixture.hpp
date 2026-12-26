// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/file_client.hpp>
#include <xos/sdk.hpp>
#include <xos/thread_abi.hpp>

namespace files_capacity_fixture {
using namespace xos;
namespace sdk = xos::sdk;

constexpr char origin[] = "/retained.bin";
constexpr char moved[] = "/retained_old.bin";
constexpr char victim[] = "/victim.bin";
constexpr char origin_bytes[] = "retained handle payload";
constexpr char victim_bytes[] = "truncate must preserve this";
constexpr char new_bytes[] = "replacement file";

[[noreturn]] inline void fail(const char* check, i64 actual = 0) {
    sdk::print("F23_FILES_FAIL ");
    sdk::print(check);
    sdk::print(" result=");
    sdk::signed_decimal(actual);
    sdk::print("\n");
    sdk::exit(1);
}

inline void expect(i64 actual, i64 wanted, const char* check) { if (actual != wanted) fail(check, actual); }
inline void need(bool condition, const char* check) { if (!condition) fail(check); }
inline i64 code(file::status status) { return static_cast<i64>(status); }

inline void append(char*& end, u64 value) {
    char digits[20];
    unsigned size = 0;
    do { digits[size++] = static_cast<char>('0' + value % 10); value /= 10; } while (value);
    while (size) *end++ = digits[--size];
}

inline void receipt(const char* name, u64 first, u64 second) {
    char line[100];
    char* end = line;
    while (*name) *end++ = *name++;
    *end++ = ' ';
    append(end, first);
    *end++ = ' ';
    append(end, second);
    *end++ = '\n';
    *end = 0;
    sdk::print(line);
}

inline void gate(file::client& files, const char* prefix, char phase) {
    char name[32]{};
    const auto size = sdk::length(prefix);
    need(size > 0 && size < sizeof(name) - 1, "gate_name");
    for (usize index = 0; index < size; ++index) name[index] = prefix[index];
    name[size] = phase;
    const i64 started = sdk::syscall(sys_clock_monotonic);
    need(started > 0, "gate_clock_start");
    for (;;) {
        u32 bytes = 0, version = 0;
        const i64 found = files.stat(name, bytes, version);
        if (found == 0) return;
        expect(found, code(file::status::not_found), "gate_stat");
        const i64 current = sdk::syscall(sys_clock_monotonic);
        need(current >= started && current - started < 30'000'000'000, "gate_deadline");
        expect(sdk::syscall(sys_sleep_until, static_cast<u64>(current) + 20'000'000), 0, "gate_sleep");
    }
}

inline u32 open(file::client& files, const char* path, u32 flags = file::read_only) {
    u32 handle = 0, bytes = 0, version = 0;
    expect(files.open(path, flags, handle, bytes, version), 0, "open_owned_handle");
    need(handle != 0, "nonzero_handle");
    return handle;
}

inline void contents(file::client& files, u32 handle, const char* expected) {
    char bytes[64]{};
    const auto length = sdk::length(expected);
    expect(files.read_at(handle, bytes, sizeof(bytes), 0), static_cast<i64>(length), "exact_file_length");
    need(sdk::equal(bytes, expected), "exact_file_bytes");
}
}
