// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/console_transport.hpp>
#include <xos/device_backend.hpp>
#include <xos/dma_isolation.hpp>
#include <xos/format.hpp>
#include <xos/memory.hpp>
#include <xos/pci.hpp>
#include "../../arch/aarch64/bootstrap.hpp"
#include "../../arch/aarch64/cpu.hpp"
#include "../../arch/aarch64/translation.hpp"
#include "build_info.hpp"

namespace xos::pci {
namespace {
constexpr u64 ecam = 0x3f000000, mmio_begin = 0x10000000, mmio_end = 0x3eff0000;
constexpr u64 reset_mapping_begin = arch::translation::direct + 0x05000000;
constexpr u32 host_identity = 0x00081b36;
bool host_resources_unchanged() { return read32({0, 0, 0}, 0) == host_identity; }
u64 config(function f, u16 offset) {
    return arch::translation::direct + ecam + (u64{f.slot} << 15) + (u64{f.number} << 12) + offset;
}
}
#include "../pci_resources.inc"

u32 read32(function f, u16 offset) {
    if (f.bus || f.slot > 31 || f.number > 7 || offset > 252) return ~u32{0};
    return *reinterpret_cast<volatile u32*>(config(f, offset & 0xfc));
}
u16 read16(function f, u16 offset) {
    return static_cast<u16>(read32(f, offset) >> ((offset & 2) * 8));
}
void write32(function f, u16 offset, u32 value) {
    if (f.bus || f.slot > 31 || f.number > 7 || offset > 252 || (offset & 3)) return;
    *reinterpret_cast<volatile u32*>(config(f, offset)) = value;
    arch::device_barrier();
}
void write16(function f, u16 offset, u16 value) {
    if (f.bus || f.slot > 31 || f.number > 7 || offset > 254 || (offset & 1)) return;
    *reinterpret_cast<volatile u16*>(config(f, offset)) = value;
    arch::device_barrier();
}
bool initialize_resources(const boot_info& info, const memory_region* regions) {
    if (state != resource_state::empty || !regions || !info.region_count) return false;
    state = resource_state::building;
    if (!protect(0, mmio_begin) || !protect(mmio_end, dma32_physical_limit - mmio_end)) return false;
    for (u32 i = 0; i < info.region_count; ++i)
        if (regions[i].kind != memory_kind::reserved && !protect(regions[i].base, regions[i].length))
            return false;
    // Only the root bus is supported. Reject bridges, so a hidden secondary
    // bus cannot alias an apparently unclaimed BAR on this machine.
    for (u8 slot = 0; slot < 32; ++slot) {
        for (u8 number = 0; number < 8; ++number) {
            const function f{0, slot, number};
            if (!arch::map_boot_device(config(f, 0) & ~arch::translation::direct)) return false;
            if (read16(f, 0) == 0xffff) continue;
            if (read32(f, 12) & 0x7f0000) return false;
            if (slot == 0 && !number) {
                if (!host_resources_unchanged()) return false;
                continue;
            }
            if (!snapshot(f)) return false;
        }
    }
    state = resource_state::ready;
    format::text("[virt] pci=ecam functions="); format::decimal(function_count);
    format::text(" dma="); format::text(XOS_BLOCK_VIRTIO_INSTANCE ? "trusted-files" : "denied");
    format::text("\r\n");
    return true;
}
}

namespace xos::platform {
bool pci_observer_slot(u64 address) {
    return !(address % page_size) && address >= pci::reset_mapping_begin &&
           address - pci::reset_mapping_begin < device_max_grants * page_size;
}
bool pci_mmio_page(u64 physical) {
    return !(physical % page_size) && physical >= pci::mmio_begin && physical < pci::mmio_end;
}
namespace {
constexpr u64 work_instance = 17;
static_assert(!XOS_BLOCK_VIRTIO_INSTANCE || XOS_BLOCK_VIRTIO_INSTANCE == work_instance);
bool exclusive_irq(pci::function, u8) { return false; } // Only polling grants on virt.
#include "../pci_grants.inc"
bool storage(u64 instance) {
    return XOS_BLOCK_VIRTIO_INSTANCE && instance == work_instance &&
        pci::read32({0, 2, 0}, 0) == 0x10421af4;
}
}
bool dma_unisolated_compatibility_enabled() { return XOS_BLOCK_VIRTIO_INSTANCE == work_instance; }
bool dma_isolation_required() { return false; }
bool dma_isolation_active() { return false; }

i64 device_inspect(u64, u64, device_grants::description& out) {
    out = {};
    return device_denied; // The sealed boot services are the only hardware principals.
}
i64 device_bootstrap_inspect(u64 instance, u64 rights, device_grants::description& out) {
    out = {};
    if (instance == console_instance && rights == (device_right_query | device_right_mmio)) {
        if (!debug_serial_attached() || physical_range_overlaps_ram(debug_uart_address(), page_size))
            return device_no_device;
        out.bars[0] = {debug_uart_address(), page_size};
        return 0;
    }
    if (!storage(instance)) return device_no_device;
    return inspect_device(instance, rights, out, true);
}
bool device_memory_enable(u64 instance) {
    if (instance == console_instance) return debug_serial_attached();
    return storage(instance) && pci_memory_enable(instance);
}
bool device_dma_start(u64 instance) { return storage(instance) && pci_dma_start(instance); }
bool device_dma_stop(u64 instance) { return storage(instance) && pci_dma_stop(instance); }
void device_disable(u64 instance) {
    if (instance == console_instance) stop_console_transport();
    else if (storage(instance)) pci_disable(instance);
}
bool device_irq_enable(u64, u8) { return false; }
i64 device_dma_allow(u64 instance, u64 physical, u64 bytes, device_dma_direction direction) {
    if (!storage(instance) || !bytes || physical % page_size || bytes % page_size ||
        physical >= dma32_physical_limit || bytes > dma32_physical_limit - physical ||
        direction != device_dma_direction::bidirectional) return device_denied;
    for (u64 page = 0; page < bytes; page += page_size)
        if (!user_page_references(physical + page)) return device_denied;
    return 0; // Explicit trusted profile, with a coherent identity DMA aperture.
}
bool device_dma_forbid(u64 instance, u64, u64) {
    return storage(instance) && !(pci::read16({0, 2, 0}, 4) & 4);
}
bool device_dma_revoke(u64 instance) {
    return instance == console_instance || device_dma_forbid(instance, 0, 0);
}
}
