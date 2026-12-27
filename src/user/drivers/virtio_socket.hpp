// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/abi_types.hpp>

namespace xos::virtio_socket {
// One outbound STREAM connection owned by this bootstrap process.
bool connect(u32 host_port);
bool read(void* bytes, u32 count, bool wait_for_first = false);
bool write(const void* bytes, u32 count);
void close();
}
