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
#include "layout.hpp"

namespace xos::pci {
namespace {
using apple_vz::ecam;
constexpr u64 reset_mapping_begin = arch::translation::direct + 0x05000000;
u64 console, work, channel, balloon;
bool host_resources_unchanged() {
    return read32({0, 0, 0}, 0) == apple_vz::host_identity;
}
}
#include "../aarch64_ecam.inc"

bool initialize_resources(const boot_info& info, const memory_region* regions) {
    using namespace apple_vz;
    const auto& record = reinterpret_cast<const handoff*>(&info)->record;
    if (state != resource_state::empty || !regions || !info.region_count || !valid(record)) return false;
    platform::set_cpu_topology(reinterpret_cast<const handoff*>(&info)->cpus);
    platform::set_boot_utc(record.utc_seconds);
    state = resource_state::building;
    if (!protect(0, mmio32) || !protect(mmio32_end, mmio64 - mmio32_end)) return false;
    for (u32 i = 0; i < info.region_count; ++i)
        if (!protect(regions[i].base, regions[i].length)) return false;
    // Accept one root bus, one console and one work disk. The EFI device
    // path names the boot function independently of enumeration order.
    bool esp = false;
    for (u8 slot = 0; slot < 32; ++slot) {
        for (u8 number = 0; number < 8; ++number) {
            const function f{0, slot, number};
            if (!arch::map_boot_device(config(f, 0) & ~arch::translation::direct)) return false;
            const u32 identity = read32(f, 0);
            if (!slot && !number) {
                if (!host_resources_unchanged()) return false;
                continue;
            }
            if (static_cast<u16>(identity) == 0xffff) continue;
            if ((read32(f, 12) & 0x7f0000) || !snapshot(f, mmio64_end)) return false;
            const u64 instance = 1 + u64{slot} * 8 + number;
            if (instance == record.esp_instance) {
                if (identity != 0x10421af4) return false;
                esp = true;
            } else if (identity == 0x10431af4) {
                if (console) return false;
                console = instance;
            } else if (identity == 0x10531af4) {
                if (channel) return false;
                channel = instance;
            } else if (identity == 0x10451af4) {
                if (balloon) return false;
                balloon = instance;
            } else if (identity == 0x10421af4) {
                if (work) return false;
                work = instance;
            } else return false;
        }
    }
    if (!esp || !console || !work) return false;
    state = resource_state::ready;
    format::text("[apple_vz] pci=ecam esp="); format::decimal(record.esp_instance);
    format::text(" work="); format::decimal(work);
    format::text(" console="); format::decimal(console);
    if (channel) { format::text(" socket="); format::decimal(channel); }
    format::text(" dma=trusted\r\n");
    return true;
}
}

namespace xos::platform {
bool pci_observer_slot(u64 address) {
    return !(address % page_size) && address >= pci::reset_mapping_begin &&
           address - pci::reset_mapping_begin < device_max_grants * page_size;
}
bool pci_mmio_page(u64 physical) {
    using namespace apple_vz;
    return !(physical % page_size) && ((physical >= mmio32 && physical < mmio32_end) ||
                                      (physical >= mmio64 && physical < mmio64_end));
}
namespace {
bool exclusive_irq(pci::function, u8) { return false; }
#include "../pci_grants.inc"
bool assigned(u64 instance) {
    if (!instance || pci::state != pci::resource_state::ready) return false;
    const u32 id = pci::read32(device_function(instance), 0);
    return (instance == pci::balloon && id == 0x10451af4) ||
           (instance == pci::channel && id == 0x10531af4) ||
           (instance == pci::work && id == 0x10421af4) ||
           (instance == pci::console && id == 0x10431af4);
}
}
u64 console_device_instance() { return pci::console; }
u64 console_device_rights() { return device_right_query | device_right_mmio | device_right_dma; }
u64 memory_device_instance() { return pci::balloon; }
u64 host_channel_instance() { return pci::channel; }
u64 work_device_instance() { return pci::work; }
bool dma_unisolated_compatibility_enabled() { return pci::state == pci::resource_state::ready; }
bool dma_isolation_required() { return false; }
bool dma_isolation_active() { return false; }

i64 device_inspect(u64, u64, device_grants::description& out) {
    out = {};
    return device_denied;
}
i64 device_bootstrap_inspect(u64 instance, u64 rights, device_grants::description& out) {
    out = {};
    if (!assigned(instance) || (instance == pci::console && !debug_serial_attached()))
        return device_no_device;
    const i64 result = inspect_device(instance, rights, out, true, instance == pci::console || instance == pci::channel || instance == pci::balloon);
    // VZ uses BAR0 exclusively for Virtio capabilities. Keep the MSI-X
    // table and PBA in BAR2 outside the driver's grant.
    if (!result)
        for (u32 index = 1; index < 6; ++index) out.bars[index] = {};
    return result;
}
bool device_memory_enable(u64 instance) { return assigned(instance) && pci_memory_enable(instance); }
bool device_dma_start(u64 instance) { return assigned(instance) && pci_dma_start(instance); }
bool device_dma_stop(u64 instance) { return assigned(instance) && pci_dma_stop(instance); }
void device_disable(u64 instance) {
    if (instance == pci::console) stop_console_transport();
    if (assigned(instance)) pci_disable(instance);
}
bool device_irq_enable(u64, u8) { return false; }
i64 device_dma_allow(u64 instance, u64 physical, u64 bytes, device_dma_direction direction) {
    if (!assigned(instance) || !bytes || physical % page_size || bytes % page_size ||
        physical >= dma32_physical_limit || bytes > dma32_physical_limit - physical ||
        direction != device_dma_direction::bidirectional) return device_denied;
    for (u64 page = 0; page < bytes; page += page_size)
        if (!user_page_references(physical + page)) return device_denied;
    return 0;
}
bool device_dma_forbid(u64 instance, u64, u64) {
    return assigned(instance) && !(pci::read16(device_function(instance), 4) & 4);
}
bool device_dma_revoke(u64 instance) { return device_dma_forbid(instance, 0, 0); }
}
