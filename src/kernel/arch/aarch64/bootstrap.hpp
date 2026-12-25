// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/boot_info.hpp>

namespace xos::platform {
u64 debug_uart_address();
}
namespace xos::arch {
bool bootstrap_verified(const boot_info& info);
}
