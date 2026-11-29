#include <xos/boot_info.hpp>
#include <sys/mman.h>
using namespace xos;

namespace xos {
u64 supported_physical_address_limit() { return 64ull << 30; }
}

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (false)

int main() {
    boot_info info{boot_magic, boot_version, 64, 2, 24, 0x100000, 0x100000,
                   0x108000, firmware_kind::bios, 1, 0};
    memory_region regions[] = {{0, 0xa0000, memory_kind::usable, 1},
                               {0x100000, 0x3e00000, memory_kind::usable, 1}};
    CHECK(validate_boot_info(info, regions) == boot_error::none);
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
    regions[1].length = 2ull << 30;
    // Place only the descriptor in normalized reserved low memory. Payload
    // physical addresses are validated numerically, never dereferenced here.
    void* descriptor = mmap(reinterpret_cast<void*>(0x70000), 4096,
                            PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    CHECK(descriptor != MAP_FAILED);
    auto& payload = *static_cast<boot_payload_descriptor*>(descriptor);
    info.reserved = reinterpret_cast<u64>(descriptor);
    payload = {boot_payload_magic, info.kernel_end, 40ull << 20};
    CHECK(validate_boot_info(info, regions) == boot_error::none);
    payload.address = info.kernel_start;
    CHECK(validate_boot_info(info, regions) == boot_error::invalid_header);
    payload.address = ~u64{0} - 4096;
    CHECK(validate_boot_info(info, regions) == boot_error::invalid_header);
    payload = {boot_payload_magic, info.kernel_end, ~u64{0}};
    CHECK(validate_boot_info(info, regions) == boot_error::invalid_header);
    payload = {boot_payload_magic, 3ull << 30, 4096};
    CHECK(validate_boot_info(info, regions) == boot_error::invalid_header);
    payload = {boot_payload_magic, 0x80000, 4096};
    CHECK(validate_boot_info(info, regions) == boot_error::invalid_header);
    CHECK(munmap(descriptor, 4096) == 0);
    return 0;
}
