// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/types.hpp>

#if defined(__x86_64__)
#define XOS_EFI_API __attribute__((ms_abi))
#else
#define XOS_EFI_API
#endif

namespace xos::uefi {

using efi_status = u64;
using efi_handle = void*;
using efi_physical_address = u64;
using efi_virtual_address = u64;
using efi_tpl = u64;

inline constexpr efi_status efi_success = 0;
inline constexpr efi_status efi_error_bit = u64{1} << 63;
inline constexpr efi_status efi_invalid_parameter = efi_error_bit | 2;
inline constexpr efi_status efi_buffer_too_small = efi_error_bit | 5;
inline constexpr efi_status efi_not_found = efi_error_bit | 14;

inline bool efi_failed(efi_status status) { return (status & efi_error_bit) != 0; }

struct efi_guid {
    u32 data1;
    u16 data2;
    u16 data3;
    u8 data4[8];
};

inline bool guid_equal(const efi_guid& a, const efi_guid& b) {
    if (a.data1 != b.data1 || a.data2 != b.data2 || a.data3 != b.data3) return false;
    for (u32 i = 0; i < 8; ++i) {
        if (a.data4[i] != b.data4[i]) return false;
    }
    return true;
}

inline constexpr efi_guid loaded_image_protocol_guid = {
    0x5b1b31a1u, 0x9562u, 0x11d2u, {0x8eu, 0x3fu, 0x00u, 0xa0u, 0xc9u, 0x69u, 0x72u, 0x3bu}
};
inline constexpr efi_guid simple_file_system_protocol_guid = {
    0x0964e5b22u, 0x6459u, 0x11d2u, {0x8eu, 0x39u, 0x00u, 0xa0u, 0xc9u, 0x69u, 0x72u, 0x3bu}
};
inline constexpr efi_guid file_info_guid = {
    0x09576e92u, 0x6d3fu, 0x11d2u, {0x8eu, 0x39u, 0x00u, 0xa0u, 0xc9u, 0x69u, 0x72u, 0x3bu}
};
inline constexpr efi_guid graphics_output_protocol_guid = {
    0x9042a9deu, 0x23dcu, 0x4a38u, {0x96u, 0xfbu, 0x7au, 0xdeu, 0xd0u, 0x80u, 0x51u, 0x6au}
};
inline constexpr efi_guid acpi_20_table_guid = {
    0x8868e871u, 0xe4f1u, 0x11d3u, {0xbcu, 0x22u, 0x00u, 0x80u, 0xc7u, 0x3cu, 0x88u, 0x81u}
};
inline constexpr efi_guid acpi_10_table_guid = {
    0xeb9d2d30u, 0x2d88u, 0x11d3u, {0x9au, 0x16u, 0x00u, 0x90u, 0x27u, 0x3fu, 0xc1u, 0x4du}
};

struct efi_table_header {
    u64 signature;
    u32 revision;
    u32 header_size;
    u32 crc32;
    u32 reserved;
};

struct efi_input_key { u16 scan_code, unicode_char; };
struct efi_simple_text_input_protocol {
    void* reset;
    efi_status(XOS_EFI_API* read_key_stroke)(efi_simple_text_input_protocol*, efi_input_key*);
};

struct efi_simple_text_output_protocol {
    efi_status(XOS_EFI_API* reset)(efi_simple_text_output_protocol*, u8);
    efi_status(XOS_EFI_API* output_string)(efi_simple_text_output_protocol*, const u16*);
};

enum efi_allocate_type : u32 {
    allocate_any_pages = 0,
    allocate_max_address = 1,
    allocate_address = 2,
};

enum efi_memory_type : u32 {
    efi_reserved_memory_type = 0,
    efi_loader_code = 1,
    efi_loader_data = 2,
    efi_boot_services_code = 3,
    efi_boot_services_data = 4,
    efi_runtime_services_code = 5,
    efi_runtime_services_data = 6,
    efi_conventional_memory = 7,
    efi_unusable_memory = 8,
    efi_acpi_reclaim_memory = 9,
    efi_acpi_memory_nvs = 10,
    efi_memory_mapped_io = 11,
    efi_memory_mapped_io_port_space = 12,
    efi_pal_code = 13,
    efi_persistent_memory = 14,
};

struct efi_memory_descriptor {
    u32 type;
    u32 pad;
    efi_physical_address physical_start;
    efi_virtual_address virtual_start;
    u64 number_of_pages;
    u64 attribute;
};

struct efi_configuration_table {
    efi_guid vendor_guid;
    void* vendor_table;
};

struct efi_boot_services {
    efi_table_header hdr;
    // Task Priority Services (2)
    void* raise_tpl;
    void* restore_tpl;
    // Memory Services (5)
    efi_status(XOS_EFI_API* allocate_pages)(u32 type, u32 memory_type, u64 pages, efi_physical_address* memory);
    efi_status(XOS_EFI_API* free_pages)(efi_physical_address memory, u64 pages);
    efi_status(XOS_EFI_API* get_memory_map)(u64* memory_map_size, efi_memory_descriptor* memory_map,
                                            u64* map_key, u64* descriptor_size, u32* descriptor_version);
    efi_status(XOS_EFI_API* allocate_pool)(u32 pool_type, u64 size, void** buffer);
    efi_status(XOS_EFI_API* free_pool)(void* buffer);
    // Event & Timer Services (6)
    void* create_event;
    void* set_timer;
    void* wait_for_event;
    void* signal_event;
    void* close_event;
    void* check_event;
    // Protocol Handler Services (9)
    void* install_protocol_interface;
    void* reinstall_protocol_interface;
    void* uninstall_protocol_interface;
    efi_status(XOS_EFI_API* handle_protocol)(efi_handle handle, const efi_guid* protocol, void** interface);
    void* reserved;
    void* register_protocol_notify;
    void* locate_handle;
    void* locate_device_path;
    void* install_configuration_table;
    // Image Services (5)
    void* load_image;
    void* start_image;
    void* exit;
    void* unload_image;
    efi_status(XOS_EFI_API* exit_boot_services)(efi_handle image_handle, u64 map_key);
    // Miscellaneous Services (4)
    void* get_next_monotonic_count;
    efi_status(XOS_EFI_API* stall)(u64 microseconds);
    void* set_watchdog_timer;
    // DriverSupport Services (2)
    void* connect_controller;
    void* disconnect_controller;
    // Open and Close Protocol Services (3)
    void* open_protocol;
    void* close_protocol;
    void* open_protocol_information;
    // Library Services (5)
    void* protocols_per_handle;
    void* locate_handle_buffer;
    efi_status(XOS_EFI_API* locate_protocol)(const efi_guid* protocol, void* registration, void** interface);
    void* install_multiple_protocol_interfaces;
    void* uninstall_multiple_protocol_interfaces;
    efi_status(XOS_EFI_API* calculate_crc32)(void* data, u64 size, u32* crc32);
};

struct efi_system_table {
    efi_table_header hdr;
    u16* firmware_vendor;
    u32 firmware_revision;
    u32 pad0;
    efi_handle console_in_handle;
    efi_simple_text_input_protocol* con_in;
    efi_handle console_out_handle;
    efi_simple_text_output_protocol* con_out;
    efi_handle standard_error_handle;
    efi_simple_text_output_protocol* std_err;
    void* runtime_services;
    efi_boot_services* boot_services;
    u64 number_of_table_entries;
    efi_configuration_table* configuration_table;
};

struct efi_loaded_image_protocol {
    u32 revision;
    u32 pad0;
    efi_handle parent_handle;
    efi_system_table* system_table;
    efi_handle device_handle;
    void* file_path;
    void* reserved;
    u32 load_options_size;
    u32 pad1;
    void* load_options;
    void* image_base;
    u64 image_size;
    u32 image_code_type;
    u32 image_data_type;
    void* unload;
};

inline constexpr u64 efi_file_mode_read = 1;

struct efi_file_info {
    u64 size;
    u64 file_size;
    u64 physical_size;
    u8 create_time[16];
    u8 last_access_time[16];
    u8 modification_time[16];
    u64 attribute;
    u16 file_name[1];
};

struct efi_file_protocol {
    u64 revision;
    efi_status(XOS_EFI_API* open)(efi_file_protocol* self, efi_file_protocol** new_handle,
                                  const u16* file_name, u64 open_mode, u64 attributes);
    efi_status(XOS_EFI_API* close)(efi_file_protocol* self);
    void* delete_file;
    efi_status(XOS_EFI_API* read)(efi_file_protocol* self, u64* buffer_size, void* buffer);
    void* write;
    void* get_position;
    efi_status(XOS_EFI_API* set_position)(efi_file_protocol* self, u64 position);
    efi_status(XOS_EFI_API* get_info)(efi_file_protocol* self, const efi_guid* info_type,
                                      u64* buffer_size, void* buffer);
};

struct efi_simple_file_system_protocol {
    u64 revision;
    efi_status(XOS_EFI_API* open_volume)(efi_simple_file_system_protocol* self,
                                         efi_file_protocol** root);
};

enum efi_graphics_pixel_format : u32 {
    pixel_red_green_blue_reserved_8bit_per_color = 0,
    pixel_blue_green_red_reserved_8bit_per_color = 1,
    pixel_bit_mask = 2,
    pixel_blt_only = 3,
};

struct efi_pixel_bitmask {
    u32 red_mask;
    u32 green_mask;
    u32 blue_mask;
    u32 reserved_mask;
};

struct efi_graphics_output_mode_information {
    u32 version;
    u32 horizontal_resolution;
    u32 vertical_resolution;
    u32 pixel_format;
    efi_pixel_bitmask pixel_information;
    u32 pixels_per_scan_line;
};

struct efi_graphics_output_protocol_mode {
    u32 max_mode;
    u32 mode;
    efi_graphics_output_mode_information* info;
    u64 size_of_info;
    efi_physical_address frame_buffer_base;
    u64 frame_buffer_size;
};

struct efi_graphics_output_protocol {
    efi_status(XOS_EFI_API* query_mode)(efi_graphics_output_protocol* self, u32 mode_number,
                                        u64* size_of_info,
                                        efi_graphics_output_mode_information** info);
    efi_status(XOS_EFI_API* set_mode)(efi_graphics_output_protocol* self, u32 mode_number);
    void* blt;
    efi_graphics_output_protocol_mode* mode;
};

} // namespace xos::uefi
