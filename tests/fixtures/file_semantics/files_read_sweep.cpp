// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/file_client.hpp>
#include <xos/sdk.hpp>
#include <xos/thread_abi.hpp>
#ifdef XOS_TEST_PIN_SNAPSHOT
#include <xos/vm.hpp>
#endif

namespace {
using namespace xos;
file::client files;
#ifdef XOS_TEST_PIN_SNAPSHOT
u8 buffer[file::pin_snapshot_bytes];
file::pin_snapshot_source source;

bool check_snapshot(u32 handle, u32 size) {
    const auto invalid = static_cast<i64>(file::status::invalid);
    const auto denied = static_cast<i64>(file::status::access_denied);
    u32 other = 0, length = 0, version = 0;
    if (files.open("/payload.bin", file::read_only, other, length, version) ||
        files.read_pin_snapshot(other, buffer, 1, 0, source) != denied || files.close(other)) return false;
    if (files.read_pin_snapshot(handle, buffer, 0, 0, source) != invalid ||
        files.read_pin_snapshot(handle, buffer, sizeof(buffer) + 1, 0, source) != invalid ||
        files.read_pin_snapshot(handle, buffer, 4, size - 3, source) != invalid ||
        files.read_pin_snapshot(handle, buffer, 2, ~u64{0}, source) != invalid) return false;
    // Occupying the SDK's temporary grant window must leave the reservation
    // intact and release the unusable grant. The same pin stays usable.
    constexpr u64 window = 0x1f8000000000ull;
    if (sdk::vm_reserve(window, vm_page_size, vm_page_size, true) != window ||
        files.read_pin_snapshot(handle, buffer, 1, 0, source) != static_cast<i64>(file::status::not_supported) ||
        sdk::vm_change(vm_operation::unmap, window, vm_page_size)) return false;
    if (files.seek(handle, 135) != 135 ||
        files.read_pin_snapshot(handle, buffer, 2, 1025, source) != 2 ||
        buffer[0] != 5 || buffer[1] != 6 ||
        files.read(handle, buffer, 1) != 1 || buffer[0] != 135) return false;
    sdk::print("SNAPSHOT_CHECKS_PASSED\n");
    return true;
}
#else
u8 buffer[file::response_data_size];
#endif

bool read_pass(u32 handle, u32 size, bool background) {
    u32 calls = 0;
    for (u32 offset = 0; offset < size;) {
        const u32 remaining = size - offset;
        const u32 amount = remaining > sizeof(buffer) ? sizeof(buffer) : remaining;
#ifdef XOS_TEST_PIN_SNAPSHOT
        if (files.read_pin_snapshot(handle, buffer, amount, offset, source) != amount) return false;
        constexpr u32 progress_every = 2;
#else
        if (files.read_at(handle, buffer, amount, offset) != amount) return false;
        constexpr u32 progress_every = 128;
#endif
        for (u32 i = 0; i < amount; ++i) {
            const u32 position = offset + i;
            if (buffer[i] != static_cast<u8>(position ^ (position >> 8) ^ (position >> 16))) return false;
        }
        offset += amount;
        if (background && (++calls % progress_every) == 0) sdk::print("STREAM_PROGRESS\n");
    }
    return true;
}
}

extern "C" int xos_user_main(const xos::startup_info* startup) {
    using namespace xos;
    if (!startup || startup->argc != 2 || !startup->argv) return 1;
    const char* mode = reinterpret_cast<const char* const*>(startup->argv)[1];
    const bool background = sdk::equal(mode, "repeat");
    if (!background && !sdk::equal(mode, "once")) return 2;
    u32 handle = 0, size = 0, version = 0;
    if (!files.init() || files.open("/payload.bin", file::read_only | file::open_pin,
                                   handle, size, version) != 0 || size != 2 * 1024 * 1024 + 3) return 3;
#ifdef XOS_TEST_PIN_SNAPSHOT
    if (!check_snapshot(handle, size)) return 7;
#endif
    sdk::print(background ? "STREAM_BACKGROUND\n" : "STREAM_FOREGROUND\n");
    const i64 before = sdk::syscall(sys_clock_monotonic);
    if (before < 0) return 4;
    do {
        if (!read_pass(handle, size, background)) return 5;
    } while (background);
    const i64 after = sdk::syscall(sys_clock_monotonic);
    if (after < before || files.close(handle) != 0) return 6;
    sdk::print("STREAM_PASSED elapsed_ns=");
    sdk::decimal(static_cast<u64>(after - before));
    sdk::print("\n");
    return 0;
}
