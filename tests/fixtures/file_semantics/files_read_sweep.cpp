// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/file_client.hpp>
#include <xos/sdk.hpp>
#include <xos/thread_abi.hpp>

namespace {
using namespace xos;
file::client files;
u8 buffer[file::response_data_size];

bool read_pass(u32 handle, u32 size, bool background) {
    u32 calls = 0;
    for (u32 offset = 0; offset < size;) {
        const u32 remaining = size - offset;
        const u32 amount = remaining > sizeof(buffer) ? sizeof(buffer) : remaining;
        if (files.read_at(handle, buffer, amount, offset) != amount) return false;
        for (u32 i = 0; i < amount; ++i) {
            const u32 position = offset + i;
            if (buffer[i] != static_cast<u8>(position ^ (position >> 8) ^ (position >> 16))) return false;
        }
        offset += amount;
        if (background && (++calls % 128) == 0) sdk::print("STREAM_PROGRESS\n");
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
