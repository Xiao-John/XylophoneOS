// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "build_info.hpp"
#include <xos/dma_isolation.hpp>
#include <xos/device_backend.hpp>
#include <xos/format.hpp>
#include <xos/memory.hpp>
#include <xos/pci.hpp>
#include "arch/x86_64/boot_device_map.hpp"
#include "platform/pc/vtd_remapping.hpp"

namespace xos::platform {
bool dma_isolation_required() {
#if XOS_DMA_IOMMU_REQUIRED
    return true;
#else
    return false;
#endif
}
bool dma_unisolated_compatibility_enabled() {
#if XOS_DMA_TRUSTED_COMPATIBILITY
    return true;
#else
    return false;
#endif
}
#if XOS_DMA_IOMMU_REQUIRED
namespace {
vtd::remapper mappings;
bool locked;
u32 cache_line;
struct guard {
    guard() { while (__atomic_test_and_set(&locked, __ATOMIC_ACQUIRE)) __asm__ volatile("pause"); }
    ~guard() { __atomic_clear(&locked, __ATOMIC_RELEASE); }
};
u64 read(void* context, u32 offset, u32 bytes) {
    auto* address = static_cast<volatile u8*>(context) + offset;
    return bytes == 4 ? *reinterpret_cast<volatile u32*>(address) : *reinterpret_cast<volatile u64*>(address);
}
void write(void* context, u32 offset, u32 bytes, u64 value) {
    auto* address = static_cast<volatile u8*>(context) + offset;
    if (bytes == 4) *reinterpret_cast<volatile u32*>(address) = static_cast<u32>(value);
    else *reinterpret_cast<volatile u64*>(address) = value;
}
void wait(void*) { __asm__ volatile("pause"); }
bool cache_writeback_available() {
    u32 eax = 1, ebx, ecx = 0, edx;
    __asm__ volatile("cpuid" : "+a"(eax), "=b"(ebx), "+c"(ecx), "=d"(edx));
    cache_line = (edx & (1u << 19)) ? ((ebx >> 8) & 255) * 8 : 0;
    return cache_line >= 8 && cache_line <= 4096 && !(cache_line & (cache_line - 1));
}
void flush(void*, const void* pointer, u64 bytes) {
    const u64 address = reinterpret_cast<u64>(pointer), end = address + bytes;
    // ECAP.C=0 tables are not snooped. Write back every affected cache line
    // before publishing a parent pointer or requesting cache invalidation.
    __asm__ volatile("mfence" : : : "memory");
    for (u64 line = address & ~(u64{cache_line} - 1); line < end; line += cache_line)
        __asm__ volatile("clflush (%0)" : : "r"(line) : "memory");
    __asm__ volatile("mfence" : : : "memory");
}
bool pause_devices(void*) {
    for (u32 bus = 0; bus < 256; ++bus) for (u8 slot = 0; slot < 32; ++slot) {
        const pci::function first{static_cast<u8>(bus), slot, 0};
        if (static_cast<u16>(pci::read32(first, 0)) == 0xffff) continue;
        const u8 functions = (pci::read32(first, 12) & 0x800000) ? 8 : 1;
        for (u8 number = 0; number < functions; ++number) {
            const pci::function device{static_cast<u8>(bus), slot, number};
            if (static_cast<u16>(pci::read32(device, 0)) == 0xffff) continue;
            // The normalized single unit covers all root endpoints. Reject
            // bridge/secondary-bus topologies before allocator admission.
            if (bus || ((pci::read32(device, 12) >> 16) & 0x7f)) return false;
            const u16 command = pci::read16(device, 4);
            if (command & 4) pci::write16(device, 4, static_cast<u16>(command & ~4u));
            const u16 current = pci::read16(device, 4);
            if (current == 0xffff || (current & 4)) return false;
        }
    }
    return true; // pause only; VT-d translation enable supplies the drain proof
}
u64 physical(void*, const void* pointer) { return physical_address(pointer); }
bool allocate(void*, u64& address) {
    return allocate_page_in_range(0, dma32_physical_limit, &address) == memory_result::none;
}
void release(void*, u64 address) { (void)release_page(address); }
u64* pointer(void*, u64 address) { return static_cast<u64*>(physical_pointer(address)); }
}
#endif
bool dma_isolation_init(const boot_info& info, const memory_region* regions) {
#if XOS_DMA_IOMMU_REQUIRED
    const auto* description = boot_dma(info);
    if (!description || description->status != 1) return false;
    void* registers = arch::map_boot_device_page(description->register_base, info, regions);
    if (!registers) return false;
    const vtd::transport io{registers, read, write, wait, pause_devices, physical, allocate, release, pointer,
                           cache_writeback_available() ? flush : nullptr};
    if (!mappings.initialize(io)) return false;
    format::text("[dma] isolation=vtd active=1 default=deny root_bus=0 allocator_started=0\r\n");
    format::text((read(registers, 0x10, 8) & 1) ? "[dma] table_walk=coherent\r\n" :
                 "[dma] table_walk=noncoherent cache_flush=clflush\r\n");
    return true;
#else
    (void)info; (void)regions;
#if XOS_DMA_TRUSTED_COMPATIBILITY
    format::text("[dma] isolation=none trusted_compatibility=1 malicious_device_boundary=0\r\n");
#else
    format::text("[dma] isolation=none dma=denied default=deny\r\n");
#endif
    return true;
#endif
}
bool dma_isolation_active() {
#if XOS_DMA_IOMMU_REQUIRED
    guard hold;
    return mappings.active();
#else
    return false;
#endif
}
i64 device_dma_allow(u64 instance, u64 physical, u64 bytes, device_dma_direction direction) {
#if XOS_DMA_IOMMU_REQUIRED
    guard hold;
    return mappings.allow(instance, physical, bytes, direction);
#elif XOS_DMA_TRUSTED_COMPATIBILITY
    (void)instance; (void)physical; (void)bytes; (void)direction;
    return 0;
#else
    (void)instance; (void)physical; (void)bytes; (void)direction;
    return device_denied;
#endif
}
bool device_dma_forbid(u64 instance, u64 physical, u64 bytes) {
#if XOS_DMA_IOMMU_REQUIRED
    guard hold;
    return mappings.forbid(instance, physical, bytes);
#else
    (void)instance; (void)physical; (void)bytes;
    return true;
#endif
}
bool device_dma_revoke(u64 instance) {
#if XOS_DMA_IOMMU_REQUIRED
    guard hold;
    return mappings.revoke(instance);
#else
    (void)instance;
    return true;
#endif
}
}
