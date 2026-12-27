// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Notes uses native SDK staging and libc reads on the same authenticated session.
#include "xos_file_runtime.h"
#include "xos_terminal_runtime.h"
#include <xos/file_client.hpp>
#include <xos/sdk.hpp>
#include <algorithm>
#include <cassert>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <string>

extern "C" void identity_service_mount(const char*);
extern "C" void identity_service_request(const xos::file::request*, xos::file::response*);
extern "C" void identity_service_finished();
extern int write_short_by;
extern "C" { const void* __xos_startup = nullptr; }
#ifdef __APPLE__
// Mach-O needs definitions for the SDK's optional ELF weak hooks. This
// single-threaded fixture uses glibc's real exchange lock and sequence.
extern "C" void xos_file_session_lock() {}
extern "C" void xos_file_session_unlock() {}
extern "C" xos::i64 xos_file_session_lock_until(xos::u64) { std::abort(); }
extern "C" xos::u32 xos_file_request_id() { std::abort(); }
#endif
extern "C" int __xos_file_test_startup_range(xos_u64, xos_u64) { std::abort(); }
extern "C" xos_i64 __xos_wait_word(xos_u32*, xos_u32, xos_u64) { std::abort(); }
extern "C" xos_i64 __xos_wake_word(xos_u32*, xos_u32) { return 0; }
extern "C" long __xos_terminal_restore(const xos_file_startup*) { std::abort(); }
extern "C" long __xos_terminal_close() { std::abort(); }
extern "C" long __xos_terminal_read(void*, size_t, unsigned int) { std::abort(); }
extern "C" long __xos_terminal_write(const void*, size_t, unsigned int) { std::abort(); }

namespace {
using namespace xos;
using namespace xos::file;
constexpr char path[] = "/note.txt";
response pending{};
bool has_pending;
unsigned sends;
const response* synthetic;
}

namespace xos::sdk {
i64 syscall(u64 number, u64 first, u64 second, u64) {
    if (number == 6) return 10;
    if (number == sys_ipc_handles) {
        auto* handles = reinterpret_cast<u32*>(first);
        handles[0] = 100;
        handles[1] = 101;
    } else if (number == sys_process_guard) {
        *reinterpret_cast<process_guard_info*>(second) = {};
    } else {
        std::abort();
    }
    return 0;
}
}

extern "C" long __xos_file_test_trap(xos_u64 number, xos_u64 first, xos_u64 second, xos_u64 third) {
    if (number == 6 || number == 22) return xos::sdk::syscall(number, first, second, third);
    if (number == 46) return 100;
    if (number == 4) {
        assert(first == 100 && third == sizeof(request) && !has_pending);
        request in{};
        std::memcpy(&in, reinterpret_cast<const void*>(second), sizeof(in));
        ++sends;
        if (synthetic) {
            pending = *synthetic;
            pending.magic = response_magic;
            pending.version = abi_version;
            pending.request_id = in.request_id;
        } else {
            identity_service_request(&in, &pending);
        }
        has_pending = true;
        return 0;
    }
    if (number == 5) {
        assert(first == 101 && third == sizeof(pending) && has_pending);
        std::memcpy(reinterpret_cast<void*>(second), &pending, sizeof(pending));
        has_pending = false;
        return sizeof(pending);
    }
    std::abort();
}

namespace {
void verify(const std::string& expected) {
    const auto fd = static_cast<int>(__xos_file_open(path, O_RDONLY));
    assert(fd >= 0);
    std::string actual(expected.size(), '\0');
    size_t at = 0;
    while (at < actual.size()) {
        const auto count = __xos_file_read(fd, actual.data() + at, actual.size() - at);
        assert(count > 0 && static_cast<size_t>(count) <= actual.size() - at);
        at += static_cast<size_t>(count);
    }
    char extra;
    assert(__xos_file_read(fd, &extra, 1) == 0);
    assert(__xos_file_close(fd) == 0 && actual == expected);
}

void save(client& files, const std::string& bytes, bool exists) {
    u32 size = 0, version = 0, handle = 0;
    const auto result = files.stat(path, size, version);
    if (exists) {
        assert(result == 0 && files.open(path, read_write, handle, size, version) == 0);
        assert(files.close(handle) == 0);
    } else {
        assert(result == static_cast<i64>(status::not_found));
    }
    assert(files.begin_replace(path, static_cast<u32>(bytes.size())) == 0);
    for (u32 at = 0; at < bytes.size();) {
        const auto count = std::min(request_data_size, static_cast<u32>(bytes.size()) - at);
        assert(files.chunk_replace(at, bytes.data() + at, count) == 0);
        at += count;
    }
    assert(files.sync() == 0 && files.commit_replace() == 0 && files.sync() == 0);
    verify(bytes);
}

// Isolate malformed successes from the real service and from one another.
// A delivered request must never be sent again after a malformed receipt.
void reject(op operation, u64 offset, u32 length, response reply) {
    xos_file_session session{};
    xos_file_request in{};
    xos_file_response out{};
    in.operation = static_cast<u16>(operation);
    in.offset = offset;
    in.length = length;
    const unsigned before = sends;
    synthetic = &reply;
    assert(__xos_file_session_call(&session, &in, &out) == -EIO);
    assert(session.phase == xos_file_session_failed);
    assert(__xos_file_session_call(&session, &in, &out) == -EIO && sends == before + 1);
    synthetic = nullptr;
}
}

int main(int argc, char** argv) {
    assert(argc == 2);
    identity_service_mount(argv[1]);
    client files{};
    assert(files.init());
    save(files, "original\n", false);
    const std::string replacement = std::string(request_data_size, 'x') + "end";
    save(files, replacement, true);
    std::puts("PASS Notes create and overwrite, cumulative chunk receipt, sync and libc readback");
    assert(files.begin_replace(path, 4) == 0 && files.chunk_replace(0, "ab", 2) == 0);
    assert(files.commit_replace() == static_cast<i64>(status::invalid));
    assert(files.abort_replace() == 0);
    verify(replacement);
    assert(files.begin_replace(path, 4) == 0);
    write_short_by = 1;
    assert(files.chunk_replace(0, "1234", 4) == static_cast<i64>(status::no_space));
    assert(files.abort_replace() == 0);
    verify(replacement);
    save(files, std::string(1024 * 1024, 'z'), true);
    save(files, "", true);
    save(files, "saved again\n", true);
    identity_service_finished();
    std::puts("PASS incomplete commit and short write preserve original, 1 MiB, empty and subsequent saves");
    reject(op::replace_begin, 0, 4, {.value = 3});
    reject(op::replace_begin, 0, 0xffffffffU, {.value = 0xffffffffU});
    reject(op::replace_chunk, request_data_size, 3, {.value = 3});
    reject(op::replace_chunk, 0, request_data_size + 1, {.value = request_data_size + 1});
    reject(op::replace_chunk, fat32_max_file_bytes, 1, {.value = 0xffffffffU});
    reject(op::replace_chunk, ~u64{0}, 1, {.value = 0});
    reject(op::replace_commit, 0, 0, {.value = 0xffffffffU});
    reject(op::replace_commit, 0, 0, {.handle = 1});
    reject(op::replace_begin, 0, 4, {.flags = 1, .value = 4});
    reject(op::replace_chunk, 0, 4, {.reserved = 1, .value = 4});
    reject(op::replace_commit, 0, 0, {.length = 1});
    reject(op::replace_commit, 0, 0, {.name_length = 1});
    reject(op::replace_abort, 0, 0, {.value = 1});
    std::puts("PASS malformed staged-save receipts fail the session without replay");
}
