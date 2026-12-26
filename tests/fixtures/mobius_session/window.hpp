// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/interactium_client.hpp>

namespace mu1_fixture {
inline xos::u64 now() { return xos::u64(xos::sdk::syscall(xos::sys_clock_monotonic)); }
inline xos::i64 open_window(xos::interactium::client& client, xos::u64& object) {
    using namespace xos;
    // Discover the kernel-reported PID behind the public service name. The
    // native client checks both endpoints of its actual session against it.
    ipc_channel discovery{};
    i64 result = sdk::ipc_name_connect("interactium", discovery);
    if (result) return result;
    u64 service = 0;
    result = sdk::ipc_endpoint_peer(discovery.send, service);
    (void)sdk::ipc_channel_close(discovery.send);
    (void)sdk::ipc_channel_close(discovery.receive);
    if (result) return result;
    const u64 deadline = now() + 5000000000ULL;
    result = client.open(service, deadline);
    if (result) return result;
    return client.create({32, 32, 64, 64, interactium::window_role::normal, 0, 0},
                         object, deadline);
}
}
