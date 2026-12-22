// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/boot_info.hpp>
#include <xos/types.hpp>
namespace xos::pci {
struct function {u8 bus,slot,number;};
struct bar {u64 address,size;bool memory;};
u32 read32(function f,u16 offset);
void write32(function f,u16 offset,u32 value);
u16 read16(function f,u16 offset);
void write16(function f,u16 offset,u16 value);
bool find(u16 vendor,u16 device,function& result);
// Freeze firmware-assigned PCI apertures before any driver can receive or map
// one. Failure leaves PCI MMIO unavailable while the rest of the kernel boots.
bool initialize_resources(const boot_info& info,const memory_region* regions);
bool memory_bar(function f,u8 index,bar& result);
// Revalidate every recorded function and aperture before enabling writable
// decoding for a grant. A changed owner or peer invalidates the whole map.
bool resources_unchanged(function owner);
// Kernel-only, bounded UC mapping of validated BAR subranges; no user mapping.
void* map_bar_range(const bar& range,u32 offset,u32 length);
}
