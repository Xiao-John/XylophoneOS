// SPDX-License-Identifier: MIT AND LicenseRef-MITNC-1.0
// Historical MIT content and prior Apache-2.0 grants are retained.
#include <xos/boot_info.hpp>
using namespace xos;

namespace {
alignas(64) boot_payload_descriptor payload{};
// Translate only the synthetic address range. The descriptor is the sole
// address that the production validator dereferences on the host.
u64 fixture_base() { return reinterpret_cast<u64>(&payload) & ~u64{0xfffff}; }
}

namespace xos {
u64 supported_physical_address_limit() { return fixture_base() + (64ull << 30); }
}

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (false)

int main() {
    boot_info info{boot_magic, boot_version, 64, 2, 24, 0x100000, 0x100000,
                   0x108000, firmware_kind::bios, 1, 0};
    memory_region regions[] = {{0, 0xa0000, memory_kind::usable, 1},
                               {0x100000, 0x3e00000, memory_kind::usable, 1}};
    CHECK(validate_boot_info(info, regions) == boot_error::none);
    struct platform_record {
        boot_info header;
        boot_display display;
        boot_cpu_topology cpus;
        boot_dma_remapping dma;
    } extended{info, {}, {1, sizeof(boot_cpu_topology), 1, 2, 0xfee00000,
                         {0, 7, 0, 0}, {0, 0}}, {0xfed90000, 1, 48}};
    static_assert(sizeof(platform_record) == boot_info_platform_size);
    extended.header.version = boot_platform_version;
    extended.header.size = boot_info_platform_size;
    CHECK(validate_boot_info(extended.header, regions) == boot_error::none);
    CHECK(boot_has_display(extended.header));
    CHECK(boot_cpus(extended.header) == &extended.cpus);
    CHECK(boot_dma(extended.header) == &extended.dma);
    extended.cpus.hardware_ids[1] = 0;
    CHECK(validate_boot_info(extended.header, regions) == boot_error::invalid_header);
    extended.cpus.hardware_ids[1] = 7;
    extended.cpus.count = 5;
    CHECK(validate_boot_info(extended.header, regions) == boot_error::invalid_header);
    extended.cpus.count = 2;
    extended.cpus.interrupt_controller_address += 1;
    CHECK(validate_boot_info(extended.header, regions) == boot_error::invalid_header);
    extended.cpus = {1, sizeof(boot_cpu_topology), 2, 0, 0, {}, {}};
    CHECK(validate_boot_info(extended.header, regions) == boot_error::none);
    extended.dma.status = 2;
    CHECK(validate_boot_info(extended.header, regions) == boot_error::invalid_header);
    extended.dma = {0, 2, 0};
    CHECK(validate_boot_info(extended.header, regions) == boot_error::none);
    extended.dma = {0xfed90000, 1, 65};
    CHECK(validate_boot_info(extended.header, regions) == boot_error::invalid_header);
    CHECK(boot_cpus(info) == nullptr && boot_dma(info) == nullptr);
    info.version=boot_display_version;info.size=boot_info_display_size;
    CHECK(validate_boot_info(info,regions)==boot_error::none);
    info.size=64;
    CHECK(validate_boot_info(info,regions)==boot_error::invalid_header);
    info.version=boot_version;info.size=boot_info_display_size;
    CHECK(validate_boot_info(info,regions)==boot_error::invalid_header);
    info.size=64;
    info.firmware = firmware_kind::uefi; // same normalized contract, no UEFI loader implied
    CHECK(validate_boot_info(info, regions) == boot_error::none);
    info.magic = 0;
    CHECK(validate_boot_info(info, regions) == boot_error::invalid_header);
    info.magic = boot_magic;
    info.version = 99;
    CHECK(validate_boot_info(info, regions) == boot_error::invalid_header);
    info.version = boot_version;
    info.flags = 0;
    CHECK(validate_boot_info(info, regions) == boot_error::invalid_header);
    info.flags = 1;
    CHECK(validate_boot_info(info, nullptr) == boot_error::invalid_map);
    info.region_count = 65;
    CHECK(validate_boot_info(info, regions) == boot_error::invalid_map);
    info.region_count = 2;
    regions[1].base = ~u64{0} - 1;
    CHECK(validate_boot_info(info, regions) == boot_error::invalid_map);
    regions[1].base = 0x80000;
    CHECK(validate_boot_info(info, regions) == boot_error::invalid_map);
    regions[1].base = 0x100000;
    regions[1].kind = memory_kind::reserved;
    CHECK(validate_boot_info(info, regions) == boot_error::kernel_not_usable);
    regions[1].kind = memory_kind::usable;
    regions[1].length = 4096;
    CHECK(validate_boot_info(info, regions) == boot_error::kernel_not_usable);
    regions[1].length = 0;
    CHECK(validate_boot_info(info, regions) == boot_error::invalid_map);
    const u64 base = fixture_base();
    info.reserved_low_end += base;
    info.kernel_start += base;
    info.kernel_end += base;
    regions[0].base += base;
    regions[1].base += base;
    regions[1].length = 2ull << 30;
    info.reserved = reinterpret_cast<u64>(&payload);
    payload = {boot_payload_magic, info.kernel_end, 40ull << 20};
    CHECK(validate_boot_info(info, regions) == boot_error::none);
    payload.address = info.kernel_start;
    CHECK(validate_boot_info(info, regions) == boot_error::invalid_header);
    payload.address = ~u64{0} - 4096;
    CHECK(validate_boot_info(info, regions) == boot_error::invalid_header);
    payload = {boot_payload_magic, info.kernel_end, ~u64{0}};
    CHECK(validate_boot_info(info, regions) == boot_error::invalid_header);
    payload = {boot_payload_magic, base + (3ull << 30), 4096};
    CHECK(validate_boot_info(info, regions) == boot_error::invalid_header);
    payload = {boot_payload_magic, base + 0x80000, 4096};
    CHECK(validate_boot_info(info, regions) == boot_error::invalid_header);
    payload = {boot_payload_magic, info.kernel_end, 4096};
    info.reserved = info.reserved_low_end - sizeof(payload) + 1;
    CHECK(validate_boot_info(info, regions) == boot_error::invalid_header);
    info.reserved = 4095;
    CHECK(validate_boot_info(info, regions) == boot_error::invalid_header);
    return 0;
}
