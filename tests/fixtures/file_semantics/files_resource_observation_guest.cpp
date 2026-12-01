// SPDX-License-Identifier: Apache-2.0
#include <xos/file_client.hpp>
#include <xos/sdk.hpp>
#include <xos/thread_abi.hpp>

namespace {
xos::file::client files;
xos::u32 handles[xos::file::max_open];

int fail(const char* stage) {
    xos::sdk::print("F20_FILES_GUEST_FAIL ");
    xos::sdk::print(stage);
    xos::sdk::print("\n");
    return 1;
}
}

extern "C" int xos_user_main(const xos::startup_info*) {
    using namespace xos;
    using namespace xos::file;
    if (!files.init()) { return fail("init"); }
    u32 size = 0, version = 0;
    for (auto& handle : handles) {
        if (files.open("/", read_only | open_directory, handle, size, version) != 0) {
            return fail("admit");
        }
    }
    u32 excess = 0;
    if (files.open("/", read_only | open_directory, excess, size, version) !=
        static_cast<i64>(status::full)) {
        return fail("reject");
    }
    constexpr i64 hold_for_ns = 1500000000;
    const i64 busy = sdk::syscall(sys_clock_monotonic);
    if (busy <= 0 || sdk::syscall(sys_sleep_until, static_cast<u64>(busy) + hold_for_ns) != 0) {
        return fail("hold");
    }
    for (const auto handle : handles) {
        if (files.close(handle) != 0) { return fail("close"); }
    }
    if (files.begin_replace("/f20_unused", fat32_max_file_bytes) != static_cast<i64>(status::no_space)) {
        return fail("space");
    }
    sdk::print("F20_FILES_GUEST_OK handles_released rejection_preserved\n");
    return 0;
}
