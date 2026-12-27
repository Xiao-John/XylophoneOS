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
    while (bytes) {
        const auto count = bytes > sizeof(data) ? sizeof(data) : bytes;
        const i64 sent = sdk::write(stream, data, count);
        if (sent == process_error_would_block) { sdk::yield(); continue; }
        if (sent <= 0 || static_cast<u64>(sent) > count) return false;
        bytes -= static_cast<u32>(sent);
    }
    return true;
}
}

extern "C" int xos_user_main(const xos::startup_info* start) {
    using namespace xos;
    if (!start || start->argc != 2) return 1;
    const auto* mode = reinterpret_cast<const char* const*>(start->argv)[1];
    for (u32 i = 0; i < sizeof(data); ++i) data[i] = static_cast<u8>(i);
    if (sdk::equal(mode, "overflow")) return emit(1, 65505) ? 0 : 2;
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
