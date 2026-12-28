// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/abi_types.hpp>

namespace xos::interactium { class client; }

namespace xos::mwh::x11_bridge {
void bind(interactium::client& session, u64 service);
// One display connection per broker. open() either establishes a real
// display session or returns a negative Linux errno without retaining it.
i64 open();
// Nonblocking byte streams. Short counts are allowed, -11 means retry,
// zero means disconnected. The caller supplies at least one byte.
i64 send(const u8* data, u32 bytes);
i64 receive(u8* data, u32 capacity);
void close();
} // namespace xos::mwh::x11_bridge
