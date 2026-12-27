// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include "root_path.hpp"
#include <xos/execution_domain.hpp>
#include <xos/file_client.hpp>
namespace xos::mwh {

// Private launcher protocol. The broker can request a new blank target,
// never supply a native PID, an entry point, authorities or parentage.
inline constexpr u64 reserve_process = 1;
struct process_reservation {
    u64 binding, target;
};
static_assert(sizeof(process_reservation) == 16);
struct initial_area {
    u64 begin, end;
    u32 protection, reserved;
};
struct launch_message {
    u64 binding, target;
    u32 ack_token, area_count;
    u64 display_service;
    initial_area areas[32];
};
static_assert(sizeof(launch_message) <= process_pipe_bytes);
bool read_exact(file::client &files, u32 handle, u64 offset, void *buffer, u32 length);

int broker_main();
int launch(int argc, const char *const *argv, bool enable_x11);
void diagnostic(const char *message, i64 value);
} // namespace xos::mwh
