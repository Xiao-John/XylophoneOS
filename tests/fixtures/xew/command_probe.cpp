// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Imported through XEW itself, then run as an ordinary Files-backed ELF.
#include <xos/device.hpp>
#include <xos/file_client.hpp>
#include <xos/sdk.hpp>
#include <xos/thread_abi.hpp>

namespace {
using namespace xos;
file::client files;
u8 data[256];
bool emit(u32 stream, u32 bytes) {
    u32 offset = 0;
    while (bytes) {
        const auto available = sizeof(data) - offset;
        const auto count = bytes > available ? available : bytes;
        const i64 sent = sdk::write(stream, data + offset, count);
        if (sent == process_error_would_block) { sdk::yield(); continue; }
        if (sent <= 0 || static_cast<u64>(sent) > count) return false;
        bytes -= static_cast<u32>(sent);
        offset = (offset + static_cast<u32>(sent)) % sizeof(data);
    }
    return true;
}

bool consume(u32 expected) {
    u32 total = 0;
    for (;;) {
        const i64 n = sdk::read(0, data, 197);
        if (n == process_error_would_block) { sdk::yield(); continue; }
        if (n < 0 || n > 197) return false;
        if (!n) return total == expected && sdk::read(0, data, 1) == 0;
        for (i64 i = 0; i < n; ++i) {
            if (total >= expected || data[i] != static_cast<u8>(total)) return false;
            ++total;
        }
    }
}
}

extern "C" int xos_user_main(const xos::startup_info* start) {
    using namespace xos;
    if (!start || start->argc < 2) return 1;
    const auto* argv = reinterpret_cast<const char* const*>(start->argv);
    const auto* mode = argv[1];
    if (sdk::equal(mode, "boundary")) {
        u32 bytes = 8;
        for (u32 i = 0; i < start->argc; ++i) bytes += sdk::length(argv[i]) + 1;
        return bytes < 65536 && consume(65536 - bytes) ? 0 : 8;
    }
    if (start->argc != 2) return 1;
    for (u32 i = 0; i < sizeof(data); ++i) data[i] = static_cast<u8>(i);
    if (sdk::equal(mode, "overflow")) return emit(1, 65505) ? 0 : 2;
    if (sdk::equal(mode, "close")) {
        if (sdk::close(0) || !emit(1, 8193)) return 9;
        sdk::print("stdin closed\n", 2);
        return 37;
    }
    if (sdk::equal(mode, "duplex")) {
        // Fill more than one pipe in each direction before reading a byte.
        if (!emit(1, 32752) || !emit(2, 32752) || !consume(61440)) return 10;
        return 23;
    }
    if (sdk::equal(mode, "streams")) {
        for (u32 i = 0; i < 96; ++i)
            if (!emit(1, 256) || !emit(2, 256)) return 3;
        return -7;
    }
    device_output claim{};
    image_info image{};
    file_session_info session{};
    channel_info channel{};
    if (sdk::channel_get(0, channel) != thread_error_not_found) return 7;
    if (device::bootstrap_claim(claim) != device_denied || claim.token ||
        sdk::syscall(sys_process_create, 7) != process_error_denied ||
        sdk::syscall(sys_image_info, 1, reinterpret_cast<u64>(&image)) != process_error_denied ||
        sdk::syscall(sys_file_session, 0, reinterpret_cast<u64>(&session)) != process_error_denied) return 4;
    if (sdk::read(0, data, 1) != 0 || !files.init()) return 5;
    const char message[] = "written by XOS\n";
    if (files.replace("/xew/proof.txt", message, sizeof(message) - 1)) return 6;
    sdk::print("XEW_CHILD_PASS stdin=eof grant=denied create=denied image=denied files=ordinary\n");
    return 0;
}
