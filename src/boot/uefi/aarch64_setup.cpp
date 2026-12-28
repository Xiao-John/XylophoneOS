// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Standalone optical installer. Firmware owns all disk access until reset.
#include "uefi_types.hpp"
#include "setup_layout.hpp"

using namespace xos;
using namespace xos::uefi;

namespace {
constexpr efi_guid block_guid = {0x964e5b21, 0x6459, 0x11d2, {0x8e,0x39,0,0xa0,0xc9,0x69,0x72,0x3b}};
constexpr efi_guid pci_guid = {0x4cf5b200, 0x68b8, 0x4ca5, {0x9e,0xec,0xb2,0x3e,0x3f,0x50,0x02,0x9a}};
struct media_info {
    u32 id;
    u8 removable, present, partition, read_only, cached;
    u32 block_size, alignment;
    u64 last_block;
};
struct block_device {
    u64 revision;
    media_info* media;
    void* reset;
    efi_status (*read)(block_device*, u32, u64, u64, void*);
    efi_status (*write)(block_device*, u32, u64, u64, const void*);
    efi_status (*flush)(block_device*);
};
struct pci_io {
    void* access[6];
    efi_status (*read)(pci_io*, u32, u32, u64, void*);
    void* operations[7];
    efi_status (*location)(pci_io*, u64*, u64*, u64*, u64*);
};
static_assert(__builtin_offsetof(media_info, last_block) == 24);
static_assert(__builtin_offsetof(pci_io, location) == 112);
using locate_fn = efi_status (*)(u32, const efi_guid*, void*, u64*, efi_handle**);
using watchdog_fn = efi_status (*)(u64, u64, u64, const u16*);
struct runtime {
    efi_table_header hdr;
    void* preceding[10];
    void (*reset_system)(u32, efi_status, u64, void*);
};

efi_system_table* system_table;
extern "C" const u8 setup_data[];
constexpr u64 chunk = 128 * 1024;
static_assert(install_bytes % chunk == 0);

void print(const char* s) {
    u16 line[96];
    while (*s) {
        unsigned n = 0;
        while (*s && n < 95) line[n++] = static_cast<u8>(*s++);
        line[n] = 0;
        system_table->con_out->output_string(system_table->con_out, line);
    }
}

bool confirm() {
    auto* input = system_table->con_in;
    for (;;) {
        efi_input_key key{};
        if (!input->read_key_stroke(input, &key)) {
            if (key.unicode_char == 13) return true;
            if (key.unicode_char == 27 || key.scan_code == 23) return false;
        }
        system_table->boot_services->stall(20000);
    }
}

bool expected_device(efi_handle handle) {
    void* protocol = nullptr;
    if (system_table->boot_services->handle_protocol(handle, &pci_guid, &protocol)) return false;
    auto* pci = static_cast<pci_io*>(protocol);
    u64 segment, bus, device, function;
    u32 id;
    return !pci->location(pci, &segment, &bus, &device, &function) &&
           !segment && !bus && device == 2 && !function &&
           !pci->read(pci, 2, 0, 1, &id) && id == 0x10421af4;
}

block_device* find_disk() {
    auto* bs = system_table->boot_services;
    u64 count = 0;
    efi_handle* handles = nullptr;
    if (reinterpret_cast<locate_fn>(bs->locate_handle_buffer)(2, &block_guid, nullptr, &count, &handles))
        return nullptr;
    block_device* result = nullptr;
    u64 disks = 0;
    for (u64 i = 0; i < count; ++i) {
        void* interface = nullptr;
        if (bs->handle_protocol(handles[i], &block_guid, &interface)) {
            result = nullptr;
            break;
        }
        auto* disk = static_cast<block_device*>(interface);
        auto* media = disk->media;
        if (media->partition || !media->present || (media->read_only && media->block_size == 2048)) continue;
        ++disks;
        if (!media->read_only && !media->removable && media->block_size == 512 &&
            media->alignment <= 4096 && expected_device(handles[i])) result = disk;
    }
    bs->free_pool(handles);
    return disks == 1 ? result : nullptr;
}

bool store(block_device* disk, u32 id, u64 sector, const u8* source, u64 size, u8* scratch) {
    while (size) {
        const u64 n = size < chunk ? size : chunk;
        for (u64 j = 0; j < n; ++j) scratch[j] = source[j];
        if (disk->write(disk, id, sector, n, scratch) || disk->flush(disk)) return false;
        for (u64 j = 0; j < n; ++j) scratch[j] = 0;
        if (disk->read(disk, id, sector, n, scratch)) return false;
        for (u64 j = 0; j < n; ++j) if (scratch[j] != source[j]) return false;
        size -= n;
        source += n;
        sector += n / 512;
    }
    return true;
}

const char* install(u8* scratch) {
    auto* disk = find_disk();
    if (!disk) return "Connect one modern Virtio disk at PCI 00:02.0.";
    const u32 id = disk->media->id;
    if (disk->media->last_block < install_bytes / 512 - 1) return "Disk too small. Use a new 1 GiB disk.";
    print("Disk 0   Virtio PCI 00:02.0   512 MiB FAT32 + 35 MiB EFI\r\n"
          "Install native XOS, Xsh and a persistent work volume.\r\n"
          "[Enter] Check blank disk     [Esc] Cancel\r\n");
    if (!confirm()) return "Cancelled. Disk unchanged.";
    print("1/3  Checking installation area ");
    for (u64 pos = 0; pos < install_bytes; pos += chunk) {
        if (disk->read(disk, id, pos / 512, chunk, scratch)) return "Disk read failed.";
        const auto* words = reinterpret_cast<const u64*>(scratch);
        for (u64 j = 0; j < chunk / 8; ++j) if (words[j]) return "Disk contains data. Disk unchanged.";
        if (pos % (32 * 1024 * 1024) == 0) print(".");
    }
    print(" empty\r\n[Enter] Install XOS on Disk 0     [Esc] Cancel\r\n");
    if (!confirm()) return "Cancelled. Disk unchanged.";
    print("2/3  Verifying installation media\r\n");
    u32 crc = 0;
    if (system_table->boot_services->calculate_crc32(const_cast<u8*>(setup_data), payload_bytes, &crc)
        || crc != payload_crc) return "Media checksum failed. Disk unchanged.";
    if (find_disk() != disk || id != disk->media->id) return "Disk changed. Restart setup.";
    print("3/3  Installing and reading back\r\n");
    const u8* work = setup_data + 512;
    if (!store(disk, id, work_lba, work, work_bytes, scratch) ||
        !store(disk, id, esp_lba, work + work_bytes, esp_bytes, scratch) ||
        !store(disk, id, 0, setup_data, 512, scratch)) return "Write verification failed. Use a fresh disk.";
    return nullptr;
}
} // namespace

extern "C" efi_status efi_main(efi_handle, efi_system_table* table) {
    system_table = table;
    auto* bs = table->boot_services;
    reinterpret_cast<watchdog_fn>(bs->set_watchdog_timer)(0, 0, 0, nullptr);
    print("\r\nXylophoneOS " XOS_SETUP_VERSION "    AArch64 UEFI Setup\r\n\r\n");
    efi_physical_address address = 0;
    if (auto status = bs->allocate_pages(allocate_any_pages, efi_loader_data, chunk / 4096, &address))
        return status;
    auto* error = install(reinterpret_cast<u8*>(address));
    bs->free_pages(address, chunk / 4096);
    if (error) {
        print("\r\n");
        print(error);
        print("\r\nPress Enter to return to firmware.\r\n");
        confirm();
        return efi_invalid_parameter;
    }
    print("Installation complete. Eject the ISO and press Enter to restart.\r\n");
    if (confirm()) static_cast<runtime*>(table->runtime_services)->reset_system(0, 0, 0, nullptr);
    return efi_success;
}
