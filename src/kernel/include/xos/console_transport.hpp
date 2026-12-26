// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/types.hpp>
namespace xos::platform {
// The transport bridges inherited console routes to one authenticated EL0
// byte-stream service. Device registers are never part of the stream ABI.
inline constexpr u64 console_instance = 65536;
void start_console_transport();
void stop_console_transport();
i64 take_console_output(u8* bytes, u64 length);
i64 submit_console_input(const u8* bytes, u64 length);
}
