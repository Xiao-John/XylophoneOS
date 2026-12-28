// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/device_abi.hpp>
namespace xos::device_grants {
struct resource { u64 physical, length; };
struct description { resource bars[6]; u32 configuration[64]; u8 irq; bool irq_available; };
}
namespace xos::platform {
i64 device_pci_boot_entry(u64 index, device_pci_entry& out);
i64 device_inspect(u64 instance, u64 rights, device_grants::description& out);
i64 device_bootstrap_inspect(u64 instance, u64 rights, device_grants::description& out);
bool device_memory_enable(u64 instance);
bool device_dma_start(u64 instance);
bool device_dma_stop(u64 instance);
i64 device_dma_allow(u64 instance, u64 physical, u64 bytes, device_dma_direction);
bool device_dma_forbid(u64 instance, u64 physical, u64 bytes);
bool device_dma_revoke(u64 instance);
void device_disable(u64 instance);
bool device_irq_enable(u64 instance, u8 irq);
}
