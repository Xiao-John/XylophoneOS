// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/boot_info.hpp>

namespace xos::platform {
u64 debug_uart_address();
using early_writer = bool (*)(const char*);
early_writer begin_early_console();
bool pci_observer_slot(u64 address);
bool pci_mmio_page(u64 physical);
}
namespace xos::arch {
bool bootstrap_verified(const boot_info& info);
bool map_boot_ram(const boot_info& info, const memory_region* regions);
bool map_boot_device(u64 physical);
bool protection_probes();
u64 kernel_address_space();
}
