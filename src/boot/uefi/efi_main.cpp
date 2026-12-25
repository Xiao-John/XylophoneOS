// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/boot_info.hpp>
#if defined(__aarch64__)
#include "arch_aarch64.hpp"
namespace target = xos::uefi::arch_aarch64;
#elif defined(__x86_64__)
#include "acpi_tables.hpp"
#include "arch_x86_64.hpp"
namespace target = xos::uefi::arch_x86_64;
#else
#error Unsupported UEFI target
#endif
#include "elf_loader.hpp"
#include "memory_map.hpp"
#include "uefi_types.hpp"

namespace {

using namespace xos;
using namespace xos::uefi;

void print_ascii(efi_system_table* st, const char* text) {
    if (!st || !st->con_out || !text) return;
    u16 buf[128];
    u32 idx = 0;
    for (const char* p = text; *p; ++p) {
        if (*p == '\n') {
            if (idx + 2 >= 127) {
                buf[idx] = 0;
                st->con_out->output_string(st->con_out, buf);
                idx = 0;
            }
            buf[idx++] = u16{'\r'};
            buf[idx++] = u16{'\n'};
        } else {
            if (idx + 1 >= 127) {
                buf[idx] = 0;
                st->con_out->output_string(st->con_out, buf);
                idx = 0;
            }
            buf[idx++] = static_cast<u16>(static_cast<u8>(*p));
        }
    }
    if (idx > 0) {
        buf[idx] = 0;
        st->con_out->output_string(st->con_out, buf);
    }
}

bool read_volume_file(efi_boot_services* bs, efi_file_protocol* root, const u16* path,
                      u8** out_data, u64* out_size, bool* out_not_found) {
    *out_data = nullptr;
    *out_size = 0;
    if (out_not_found) *out_not_found = false;

    efi_file_protocol* file = nullptr;
    const efi_status open_status = root->open(root, &file, path, efi_file_mode_read, 0);
    if (efi_failed(open_status) || !file) {
        if (out_not_found && open_status == efi_not_found) *out_not_found = true;
        return false;
    }

    alignas(efi_file_info) u8 info_buf[256];
    u64 info_size = sizeof(info_buf);
    if (efi_failed(file->get_info(file, &file_info_guid, &info_size, info_buf))) {
        file->close(file);
        return false;
    }
    const auto* info = reinterpret_cast<const efi_file_info*>(info_buf);
    if (info->file_size == 0 || info->file_size > 64ull * 1024ull * 1024ull) {
        file->close(file);
        return false;
    }

    void* buffer = nullptr;
    if (efi_failed(bs->allocate_pool(efi_loader_data, info->file_size, &buffer)) || !buffer) {
        file->close(file);
        return false;
    }

    u64 remaining = info->file_size;
    u64 offset = 0;
    while (remaining > 0) {
        u64 chunk = remaining;
        if (efi_failed(file->read(file, &chunk, static_cast<u8*>(buffer) + offset)) ||
            chunk == 0 || chunk > remaining) {
            bs->free_pool(buffer);
            file->close(file);
            return false;
        }
        offset += chunk;
        remaining -= chunk;
    }
    file->close(file);
    *out_data = static_cast<u8*>(buffer);
    *out_size = info->file_size;
    return true;
}

#if defined(__x86_64__)
void configure_gop_display(efi_boot_services* bs, boot_display* out) {
    *out = {1, sizeof(boot_display), 0, 0, 0, 0, 0, 0, 0, 0};
    efi_graphics_output_protocol* gop = nullptr;
    if (efi_failed(bs->locate_protocol(&graphics_output_protocol_guid, nullptr,
                                       reinterpret_cast<void**>(&gop))) ||
        !gop || !gop->mode) {
        return;
    }

    u32 best_mode = ~u32{0};
    u64 best_pixels = 0;
    for (u32 m = 0; m < gop->mode->max_mode; ++m) {
        efi_graphics_output_mode_information* info = nullptr;
        u64 info_size = 0;
        if (efi_failed(gop->query_mode(gop, m, &info_size, &info)) || !info) continue;
        if (info->pixel_format != pixel_blue_green_red_reserved_8bit_per_color) continue;
        if (info->horizontal_resolution == 0 || info->horizontal_resolution > 800 ||
            info->vertical_resolution == 0 || info->vertical_resolution > 600) {
            continue;
        }
        const u64 stride = u64{info->pixels_per_scan_line} * 4ull;
        if (stride < u64{info->horizontal_resolution} * 4ull || stride > 4096ull) continue;
        const u64 pixels = u64{info->horizontal_resolution} * u64{info->vertical_resolution};
        if (pixels > best_pixels) {
            best_pixels = pixels;
            best_mode = m;
        }
    }

    if (best_mode != ~u32{0} && best_mode != gop->mode->mode) {
        (void)gop->set_mode(gop, best_mode);
    }

    const auto* info = gop->mode->info;
    if (!info || info->pixel_format != pixel_blue_green_red_reserved_8bit_per_color) return;
    if (info->horizontal_resolution == 0 || info->horizontal_resolution > 800 ||
        info->vertical_resolution == 0 || info->vertical_resolution > 600) {
        return;
    }
    const u32 stride = info->pixels_per_scan_line * 4u;
    const u64 bytes = u64{stride} * u64{info->vertical_resolution};
    const u64 phys = gop->mode->frame_buffer_base;
    if (stride < info->horizontal_resolution * 4u || stride > 4096u ||
        phys < 0x100000ull || phys >= 0x100000000ull || bytes > 0x100000000ull - phys) {
        return;
    }

    out->version = 1;
    out->size = sizeof(boot_display);
    out->width = info->horizontal_resolution;
    out->height = info->vertical_resolution;
    out->stride = stride;
    out->format = 1; // display_xrgb8888
    out->physical = phys;
    out->bytes = bytes;
    out->status = 1;
    out->reserved = 0;
}

struct low_boot_data_page {
    boot_info header;
    boot_display display;
    boot_cpu_topology cpus;
    boot_dma_remapping dma;
    boot_payload_descriptor payload;
    memory_region regions[max_memory_regions];
};
static_assert(sizeof(low_boot_data_page) <= 4096);
static_assert(__builtin_offsetof(low_boot_data_page, display) == sizeof(boot_info));
static_assert(__builtin_offsetof(low_boot_data_page, cpus) == boot_info_display_size);
static_assert(__builtin_offsetof(low_boot_data_page, dma) ==
              boot_info_display_size + sizeof(boot_cpu_topology));

#endif
} // namespace

extern "C" void* memset(void* dst, int value, xos::usize count) {
    auto* out = static_cast<xos::u8*>(dst);
    for (xos::usize i = 0; i < count; ++i) out[i] = static_cast<xos::u8>(value);
    return dst;
}

extern "C" void* memcpy(void* dst, const void* src, xos::usize count) {
    auto* out = static_cast<xos::u8*>(dst);
    const auto* in = static_cast<const xos::u8*>(src);
    for (xos::usize i = 0; i < count; ++i) out[i] = in[i];
    return dst;
}

extern "C" xos::uefi::efi_status XOS_EFI_API efi_main(xos::uefi::efi_handle image_handle,
                                                      xos::uefi::efi_system_table* st) {
    if (!st || !st->boot_services) return efi_invalid_parameter;
    auto* bs = st->boot_services;
    print_ascii(st, "[uefi] XOS UEFI loader starting\n");

#if defined(__aarch64__)
    if (!target::at_el1()) {
        print_ascii(st, "BOOT_ERROR: uefi_requires_el1\n");
        return efi_invalid_parameter;
    }
#endif
    efi_loaded_image_protocol* loaded = nullptr;
    if (efi_failed(bs->handle_protocol(image_handle, &loaded_image_protocol_guid,
                                       reinterpret_cast<void**>(&loaded))) ||
        !loaded) {
        print_ascii(st, "BOOT_ERROR: uefi_loaded_image\n");
        return efi_invalid_parameter;
    }

    efi_simple_file_system_protocol* sfs = nullptr;
    if (efi_failed(bs->handle_protocol(loaded->device_handle, &simple_file_system_protocol_guid,
                                       reinterpret_cast<void**>(&sfs))) ||
        !sfs) {
        print_ascii(st, "BOOT_ERROR: uefi_fs\n");
        return efi_invalid_parameter;
    }

    efi_file_protocol* root = nullptr;
    if (efi_failed(sfs->open_volume(sfs, &root)) || !root) {
        print_ascii(st, "BOOT_ERROR: uefi_volume\n");
        return efi_invalid_parameter;
    }

    const auto* kernel_path = reinterpret_cast<const u16*>(u"\\KERNEL.ELF");
    u8* kernel_file = nullptr;
    u64 kernel_file_size = 0;
    if (!read_volume_file(bs, root, kernel_path, &kernel_file, &kernel_file_size, nullptr)) {
        print_ascii(st, "BOOT_ERROR: uefi_kernel_read\n");
        root->close(root);
        return efi_not_found;
    }

    loaded_kernel kernel{};
    if (!load_kernel_elf(bs, kernel_file, kernel_file_size, target::elf_machine,
                         target::kernel_expected_entry, target::kernel_limit, &kernel)) {
        print_ascii(st, "BOOT_ERROR: uefi_kernel_elf\n");
        bs->free_pool(kernel_file);
        root->close(root);
        return efi_invalid_parameter;
    }
    bs->free_pool(kernel_file);

#if defined(__aarch64__)
    root->close(root);
    auto* boot_data = target::allocate_handoff(bs);
    if (!boot_data) {
        print_ascii(st, "BOOT_ERROR: uefi_handoff_page\n");
        return efi_invalid_parameter;
    }
    boot_data->header.version = boot_version;
    boot_data->header.size = sizeof(boot_info);
#else
    // Optional install payload (\DASH.ELF)
    const auto* dash_path = reinterpret_cast<const u16*>(u"\\DASH.ELF");
    u8* dash_file = nullptr;
    u64 dash_size = 0;
    bool dash_missing = false;
    u64 payload_phys = 0;
    if (read_volume_file(bs, root, dash_path, &dash_file, &dash_size, &dash_missing)) {
        const u64 dash_pages = align_up_4k(dash_size) / 4096ull;
        efi_physical_address addr = 0xffffffffull;
        if (efi_failed(bs->allocate_pages(allocate_max_address, efi_loader_data, dash_pages, &addr)) ||
            addr < kernel.kernel_end) {
            print_ascii(st, "BOOT_ERROR: uefi_payload_memory\n");
            bs->free_pool(dash_file);
            root->close(root);
            return efi_invalid_parameter;
        }
        copy_bytes(reinterpret_cast<void*>(addr), dash_file, dash_size);
        payload_phys = addr;
        bs->free_pool(dash_file);
    } else if (!dash_missing) {
        print_ascii(st, "BOOT_ERROR: uefi_payload_read\n");
        root->close(root);
        return efi_invalid_parameter;
    }
    root->close(root);

    arch_x86_64::low_boot_block low{};
    if (!arch_x86_64::allocate_low_boot_block(bs, kernel.kernel_end, &low)) {
        print_ascii(st, "BOOT_ERROR: uefi_low_memory\n");
        return efi_invalid_parameter;
    }

    auto* boot_data = reinterpret_cast<low_boot_data_page*>(low.boot_data_physical);
    boot_data->header = {};
    boot_data->header.version = boot_platform_version;
    boot_data->header.size = boot_info_platform_size;
    if (payload_phys != 0) {
        boot_data->payload = {boot_payload_magic, payload_phys, dash_size};
        boot_data->header.reserved = reinterpret_cast<u64>(&boot_data->payload);
    }

    configure_gop_display(bs, &boot_data->display);
    populate_acpi_platform(st, &boot_data->cpus, &boot_data->dma);
    arch_x86_64::build_initial_page_tables(low, kernel);

#endif
    boot_data->header.magic = boot_magic;
    boot_data->header.region_stride = sizeof(memory_region);
    boot_data->header.reserved_low_end = target::kernel_expected_entry;
    boot_data->header.kernel_start = kernel.kernel_start;
    boot_data->header.kernel_end = kernel.kernel_end;
    boot_data->header.firmware = firmware_kind::uefi;
    boot_data->header.flags = 1;

    // Pre-allocate fixed memory-map scratch buffer before ExitBootServices loop.
    constexpr u64 map_buf_bytes = 65536ull;
    void* map_buf = nullptr;
    if (efi_failed(bs->allocate_pool(efi_loader_data, map_buf_bytes, &map_buf)) || !map_buf) {
        print_ascii(st, "BOOT_ERROR: uefi_map_buffer\n");
        return efi_invalid_parameter;
    }

    print_ascii(st, "[uefi] exiting boot services\n");

    for (u32 attempt = 0; attempt < 4; ++attempt) {
        u64 map_size = map_buf_bytes;
        u64 map_key = 0;
        u64 desc_size = 0;
        u32 desc_ver = 0;
        if (efi_failed(bs->get_memory_map(&map_size, static_cast<efi_memory_descriptor*>(map_buf),
                                          &map_key, &desc_size, &desc_ver)) ||
            map_size > map_buf_bytes || desc_ver != 1) {
            return efi_invalid_parameter;
        }
        u32 region_count = 0;
        if (!normalize_memory_map(static_cast<const u8*>(map_buf), map_size, desc_size,
                                  boot_data->regions, &region_count)) {
            return efi_invalid_parameter;
        }
        boot_data->header.region_count = region_count;
        if (bs->exit_boot_services(image_handle, map_key) == efi_success) {
#if defined(__aarch64__)
            target::install_and_enter_kernel(kernel);
#else
            arch_x86_64::install_and_enter_kernel(low, reinterpret_cast<u64>(&boot_data->header),
                                                  reinterpret_cast<u64>(boot_data->regions),
                                                  kernel.entry);
#endif
        }
    }
    return efi_invalid_parameter;
}
