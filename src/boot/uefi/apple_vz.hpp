// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include "acpi_tables.hpp"
#include <platform/apple_vz/layout.hpp>

namespace xos::uefi::apple {
inline u64 little(const u8* bytes, u32 count) {
    u64 value = 0;
    for (u32 i = 0; i < count; ++i) value |= u64{bytes[i]} << (8 * i);
    return value;
}

// This profile boots a direct root-bus PCI endpoint, optionally via its ESP
// partition. Reject multi-hop paths instead of mistaking a bridge for the disk.
inline u64 boot_instance(const u8* path) {
    if (!path || path[0] != 2 || path[1] != 1 || little(path + 2, 2) != 12 ||
        (little(path + 4, 4) != 0x0a0341d0 && little(path + 4, 4) != 0x0a0841d0) ||
        little(path + 8, 4)) return 0;
    path += 12;
    if (path[0] != 1 || path[1] != 1 || little(path + 2, 2) != 6 || path[4] > 7 || path[5] > 31)
        return 0;
    const u64 instance = 1 + u64{path[5]} * 8 + path[4];
    path += 6;
    if (path[0] == 4 && path[1] == 1 && little(path + 2, 2) == 42) path += 42;
    return path[0] == 0x7f && path[1] == 0xff && little(path + 2, 2) == 4 ? instance : 0;
}
struct efi_time {
    u16 year;
    u8 month, day, hour, minute, second, pad;
    u32 nanosecond;
    short zone;
    u8 daylight, padding;
};
static_assert(sizeof(efi_time) == 16);
struct time_services {
    efi_table_header header;
    efi_status(XOS_EFI_API* get_time)(efi_time*, void*);
};
inline bool leap(u32 year) { return !(year % 4) && ((year % 100) || !(year % 400)); }
inline u64 utc_seconds(const efi_time& t) {
    // VZ supplies an unzoned UTC clock. Never treat a local-zone sample as UTC.
    if (t.year < 1970 || t.year > 2261 || !t.month || t.month > 12 || !t.day ||
        t.hour > 23 || t.minute > 59 || t.second > 59 || t.nanosecond >= 1000000000 ||
        (t.zone != 0 && t.zone != 2047) || t.daylight) return apple_vz::no_time;
    const u32 lengths[] = {31, 28u + leap(t.year), 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (t.day > lengths[t.month - 1]) return apple_vz::no_time;
    u64 days = t.day - 1u;
    for (u32 y = 1970; y < t.year; ++y) days += 365u + leap(y);
    for (u32 m = 1; m < t.month; ++m) days += lengths[m - 1];
    return days * 86400 + t.hour * 3600u + t.minute * 60u + t.second;
}
inline bool prepare(efi_system_table* st, efi_handle device, apple_vz::boot_record& record) {
    constexpr efi_guid device_path_guid = {0x09576e91, 0x6d3f, 0x11d2,
        {0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b}};
    void* path = nullptr;
    if (efi_failed(st->boot_services->handle_protocol(device, &device_path_guid, &path))) return false;
    record = {apple_vz::boot_signature, 1, sizeof(record), boot_instance(static_cast<const u8*>(path)),
              apple_vz::no_time};
    auto* rt = static_cast<time_services*>(st->runtime_services);
    efi_time sample{};
    if (rt && rt->get_time && rt->get_time(&sample, nullptr) == efi_success)
        record.utc_seconds = utc_seconds(sample);
    return apple_vz::valid(record);
}

inline bool madt_matches(const u8* table, u32 size, apple_vz::cpu_topology* result) {
    apple_vz::cpu_topology topology{};
    u32 span = 0;
    bool distributor = false, redistributor = false;
    u32 cpus = 0;
    for (u32 pos = 44; pos < size;) {
        if (size - pos < 2) return false;
        const auto* entry = table + pos;
        const u32 length = entry[1];
        if (length < 2 || length > size - pos) return false;
        if (entry[0] == 11) {
            if (length < 76) return false;
            if (entry[12] & 1) {
                const u64 id = little(entry + 68, 8);
                if (cpus >= apple_vz::topology_capacity || (id & ~0xff00ffffffull)) return false;
                for (u32 i = 0; i < cpus; ++i) if (topology.affinity[i] == id) return false;
                if (!id && cpus) {
                    topology.affinity[cpus++] = topology.affinity[0];
                    topology.affinity[0] = 0;
                } else topology.affinity[cpus++] = id;
            }
        } else if (entry[0] == 12) {
            if (distributor || length < 24 || entry[20] != 3 ||
                little(entry + 8, 8) != apple_vz::distributor) return false;
            distributor = true;
        } else if (entry[0] == 14) {
            if (redistributor || length < 16 || little(entry + 4, 8) != apple_vz::redistributor) return false;
            span = static_cast<u32>(little(entry + 12, 4));
            redistributor = true;
        }
        pos += length;
    }
    if (!distributor || !redistributor || !cpus || topology.affinity[0] || span != cpus * 0x20000) return false;
    topology.count = cpus;
    if (result) *result = topology;
    return true;
}

struct acpi_view {
    const memory_region* regions;
    u32 count;
    bool contains(u64 address, u64 length) const {
        if (!address || !length || length > 65536) return false;
        for (u32 i = 0; i < count; ++i) {
            const auto& region = regions[i];
            if ((region.kind == memory_kind::acpi_reclaim || region.kind == memory_kind::acpi_nvs) &&
                address >= region.base && length <= region.length &&
                address - region.base <= region.length - length) return true;
        }
        return false;
    }
    const u8* table(u64 address, u32& size) const {
        if (!contains(address, sizeof(acpi_sdt_header))) return nullptr;
        const auto* data = reinterpret_cast<const u8*>(address);
        size = static_cast<u32>(little(data + 4, 4));
        return size >= 36 && contains(address, size) && acpi_checksum_ok(data, size) ? data : nullptr;
    }
    bool matches(const acpi_rsdp* root, apple_vz::cpu_topology* cpus = nullptr) const {
        const auto* bytes = reinterpret_cast<const u8*>(root);
        if (!contains(reinterpret_cast<u64>(root), sizeof(*root)) ||
            !sig4_equal(bytes, "RSD ") || !sig4_equal(bytes + 4, "PTR ") ||
            root->revision < 2 || root->length != sizeof(*root) || !acpi_checksum_ok(bytes, 20) ||
            !acpi_checksum_ok(bytes, sizeof(*root))) return false;
        u32 size = 0;
        const auto* xsdt = table(root->xsdt_address, size);
        if (!xsdt || !sig4_equal(xsdt, "XSDT") || (size - 36) % 8 || size > 36 + 256 * 8) return false;
        bool timer = false, gic = false, pci = false, fadt = false, psci_hvc = false;
        apple_vz::cpu_topology topology{};
        for (u32 pos = 36; pos < size; pos += 8) {
            u32 length = 0;
            const auto* entry = table(little(xsdt + pos, 8), length);
            if (!entry) return false;
            if (sig4_equal(entry, "APIC")) {
                if (gic || !madt_matches(entry, length, &topology)) return false;
                gic = true;
            } else if (sig4_equal(entry, "FACP")) {
                if (fadt) return false;
                fadt = true;
                psci_hvc = length >= 131 && (little(entry + 129, 2) & 3) == 3;
            } else if (sig4_equal(entry, "GTDT")) {
                if (timer || length < 72 || little(entry + 64, 4) != 27 || (entry[68] & 3)) return false;
                timer = true;
            } else if (sig4_equal(entry, "MCFG")) {
                if (pci || length != 60 || little(entry + 44, 8) != apple_vz::ecam ||
                    little(entry + 52, 2) || entry[54]) return false;
                pci = true;
            }
        }
        if (!timer || !gic || !pci || (topology.count > 1 && !psci_hvc)) return false;
        if (cpus) *cpus = topology;
        return true;
    }
};
}
