// SPDX-License-Identifier: MIT AND LicenseRef-MITNC-1.0
// Historical MIT content and prior Apache-2.0 grants are retained.
#include <xos/boot_info.hpp>
#include <xos/console.hpp>
#include <xos/fault.hpp>
#include <xos/format.hpp>
#include <xos/memory.hpp>
#include <xos/platform.hpp>
#include <xos/task.hpp>
#include <xos/block.hpp>
#include <xos/display.hpp>
#include <xos/dma_isolation.hpp>
#include <xos/pci.hpp>
#include "build_info.hpp"

namespace xos {
const u8* boot_payload;
u64 boot_payload_size;
}

// The PC profile brings up the x86 interrupt, memory and device backends
// before starting the E04 services. Other targets supply their own continuation.
[[noreturn]] void xos::platform::continue_boot(const xos::boot_info& info,
                                              const xos::memory_region* regions) {
    xos::arch::cpu_topology_init(info);
    xos::arch::exceptions_init();
    xos::format::text("[cpu] event=exceptions_ready idt=");
    xos::format::hex(xos::arch::exception_idt_address());
    xos::format::text(" vectors=32 double_fault_ist=1\r\n");

    xos::arch::paging_init(info, regions);
    if (!xos::platform::dma_isolation_init(info, regions)) {
        xos::format::text("[boot] result=failed reason=dma_isolation\r\n");
        xos::arch::halt();
    }
    if (info.reserved != 0) {
        const auto& payload = *reinterpret_cast<const xos::boot_payload_descriptor*>(info.reserved);
        xos::boot_payload = static_cast<const xos::u8*>(xos::physical_pointer(payload.address));
        xos::boot_payload_size = payload.size;
        xos::format::text("[boot] payload_bytes=");
        xos::format::decimal(payload.size);
        xos::format::text(" source=");
        xos::format::hex(payload.address);
        xos::format::text("\r\n");
    }
    xos::memory_init(info, regions);
    xos::format::text(xos::pci::initialize_resources(info, regions)
        ? "[pci] resources=immutable ownership=verified\r\n"
        : "[pci] resources=disabled reason=ownership_unverified\r\n");
    xos::display::init(info);
    const xos::memory_stats stats = xos::memory_status();
    xos::format::text("[mem] event=initialized usable_kib=");
    xos::format::decimal(stats.usable_bytes / 1024);
    xos::format::text(" managed_kib=");
    xos::format::decimal(stats.managed_bytes / 1024);
    xos::format::text(" pages=");
    xos::format::decimal(stats.total_pages);
    xos::format::text(" free_pages=");
    xos::format::decimal(stats.free_pages);
    xos::format::text(" allocated_pages=");
    xos::format::decimal(stats.allocated_pages);
    xos::format::text("\r\n[mem] event=window low=");
    xos::format::hex(stats.low_address);
    xos::format::text(" high=");
    xos::format::hex(stats.high_address);
    xos::format::text("\r\n");

    if (!xos::memory_self_check()) {
        xos::format::text("[boot] result=failed reason=memory_self_check\r\n");
        xos::arch::halt();
    }
    if (xos::block::init()) {
        xos::format::text("[block] event=ready device=ata sectors=");
        xos::format::decimal(xos::block::sector_count());
        xos::format::text("\r\n");
    } else {
        xos::format::text("[block] event=absent device=ata\r\n");
    }
    if (!xos::tasks_init()) {
        xos::format::text("[boot] result=failed reason=tasks_init\r\n");
        xos::arch::halt();
    }
    xos::platform::interrupts_init();

    xos::format::text("[boot] result=ready stage=E04\r\n");
#if XOS_EASTER_EGGS
    xos::format::text("The underscores made it to 64 bits.\r\n");
#endif
#if XOS_START_RUNTIME
    xos::tasks_start();
#else
    xos::run_console();
#endif
}
