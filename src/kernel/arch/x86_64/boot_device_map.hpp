// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/boot_info.hpp>
namespace xos::arch {
// One permanent supervisor UC page, installed before the allocator and AP
// admission. It never allocates or changes mappings after this initial call.
void* map_boot_device_page(u64 physical, const boot_info&, const memory_region*);
}
