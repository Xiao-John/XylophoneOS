// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/types.hpp>
namespace xos::platform {
// The transport bridges inherited console routes to one authenticated EL0
// byte-stream service. Device registers are never part of the stream ABI.
// Resolve bootstrap identities from the selected platform's sealed inventory.
// Zero means no matching endpoint. Callers can never choose these values.
u64 console_device_instance();
u64 console_device_rights();
u64 work_device_instance();
// Optional authenticated host-service transport on profiles that select it.
u64 host_channel_instance();
u64 memory_device_instance();
void start_console_transport();
void stop_console_transport();
i64 take_console_output(u8* bytes, u64 length);
i64 submit_console_input(const u8* bytes, u64 length);
}
