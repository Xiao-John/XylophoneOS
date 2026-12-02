// SPDX-License-Identifier: Apache-2.0
#include <xos/ipc_v1.hpp>

extern "C" int xos_user_main(const xos::startup_info*) {
    using namespace xos;
    ipc_v1_resource_snapshot denied{};
    denied.sampled_at_ns = 42;
    if (ipc_v1::query_resource_snapshot(denied) != static_cast<i64>(ipc_v1_error::denied) ||
        denied.sampled_at_ns != 42) return 1;
    // An ordinary caller is denied before the kernel evaluates the address.
    if (sdk::syscall(sys_ipc_v1, static_cast<u64>(ipc_v1_action::resource_snapshot), 1) !=
        static_cast<i64>(ipc_v1_error::denied)) return 1;
    u64 endpoint = 0;
    for (u32 i = 0; i < ipc_v1_max_handles_per_process; ++i) {
        const auto result = ipc_v1::endpoint_create(ipc_v1_right_all, endpoint);
        if (i == 0 && result == static_cast<i64>(ipc_v1_error::resources)) {
            sdk::print("F20_IPC_RESOURCE_FULL\n");
            return 0;
        }
        if (result != 0 || !endpoint) return 2;
    }

    u64 notification = 0, wait_set = 0, grant = 0, bytes = 0, mapping = 0;
    constexpr u64 map_address = 0x100060000000ull;
    alignas(8) u8 source[4096]{};
    constexpr auto rights = static_cast<u32>(ipc_v1_grant_right::read_mapping);
    if (ipc_v1::notification_create(ipc_v1_notification_right_all, notification) != 0 ||
        ipc_v1::wait_set_create(ipc_v1_wait_set_right_all, wait_set) != 0 ||
        ipc_v1::grant_create(reinterpret_cast<u64>(source), sizeof(source), rights, grant, bytes) != 0 ||
        bytes != sizeof(source) ||
        ipc_v1::grant_map(grant, map_address, ipc_v1_grant_access::read, mapping, bytes) != 0 ||
        bytes != sizeof(source)) return 3;

    sdk::print("F20_IPC_RESOURCES_HELD\n");
    u64 signals = 0;
    (void)ipc_v1::notification_wait(notification, ipc_v1_deadline_infinite, signals);
    return 4;
}
