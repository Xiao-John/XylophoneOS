// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/boot_info.hpp>
#include <xos/device_abi.hpp>
namespace xos::platform {
bool dma_isolation_required();
// Boot only, after CPU paging and before allocation or AP admission.
bool dma_isolation_init(const boot_info&, const memory_region*);
bool dma_isolation_active();
}
