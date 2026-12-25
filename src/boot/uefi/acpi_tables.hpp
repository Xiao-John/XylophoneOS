// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/boot_info.hpp>
#include "uefi_types.hpp"

namespace xos::uefi {

struct [[gnu::packed]] acpi_rsdp {
    u8 signature[8];
    u8 checksum;
    u8 oem_id[6];
    u8 revision;
    u32 rsdt_address;
    u32 length;
    u64 xsdt_address;
    u8 extended_checksum;
    u8 reserved[3];
};

struct [[gnu::packed]] acpi_sdt_header {
    u8 signature[4];
    u32 length;
    u8 revision;
    u8 checksum;
    u8 oem_id[6];
    u8 oem_table_id[8];
    u32 oem_revision;
    u32 creator_id;
    u32 creator_revision;
};

struct [[gnu::packed]] acpi_madt {
    acpi_sdt_header header;
    u32 local_apic_address;
    u32 flags;
};

inline bool acpi_checksum_ok(const u8* bytes, u32 length) {
    u8 sum = 0;
    for (u32 i = 0; i < length; ++i) sum = static_cast<u8>(sum + bytes[i]);
    return sum == 0;
}

inline bool sig4_equal(const u8* a, const char* b) {
    return a[0] == static_cast<u8>(b[0]) && a[1] == static_cast<u8>(b[1]) &&
           a[2] == static_cast<u8>(b[2]) && a[3] == static_cast<u8>(b[3]);
}

inline const acpi_rsdp* find_rsdp(const efi_system_table* st) {
    if (!st || !st->configuration_table) return nullptr;
    const acpi_rsdp* v1 = nullptr;
    for (u64 i = 0; i < st->number_of_table_entries; ++i) {
        const auto& entry = st->configuration_table[i];
        if (!entry.vendor_table) continue;
        if (guid_equal(entry.vendor_guid, acpi_20_table_guid)) {
            return static_cast<const acpi_rsdp*>(entry.vendor_table);
        }
        if (guid_equal(entry.vendor_guid, acpi_10_table_guid) && !v1) {
            v1 = static_cast<const acpi_rsdp*>(entry.vendor_table);
        }
    }
    return v1;
}

inline void parse_madt(const acpi_sdt_header* hdr, boot_cpu_topology* out) {
    if (!hdr || hdr->length < sizeof(acpi_madt) || hdr->length > 65536 ||
        !acpi_checksum_ok(reinterpret_cast<const u8*>(hdr), hdr->length)) {
        out->status = 2;
        return;
    }
    const auto* madt = reinterpret_cast<const acpi_madt*>(hdr);
    if ((madt->flags & 1u) == 0 || madt->local_apic_address == 0 ||
        (madt->local_apic_address % 4096u) != 0) {
        out->status = 2;
        return;
    }

    u64 lapic_addr = madt->local_apic_address;
    u32 ids[boot_cpu_capacity]{};
    u32 count = 0;

    const auto* bytes = reinterpret_cast<const u8*>(hdr);
    u32 offset = sizeof(acpi_madt);
    while (offset < hdr->length) {
        if (hdr->length - offset < 2) { out->status = 2; return; }
        const u8 type = bytes[offset];
        const u8 len = bytes[offset + 1];
        if (len < 2 || len > hdr->length - offset) { out->status = 2; return; }
        if (type == 0) {
            // Processor Local APIC
            if (len < 8) { out->status = 2; return; }
            const u8 apic_id = bytes[offset + 3];
            const u32 flags = static_cast<u32>(bytes[offset + 4]) |
                              (static_cast<u32>(bytes[offset + 5]) << 8) |
                              (static_cast<u32>(bytes[offset + 6]) << 16) |
                              (static_cast<u32>(bytes[offset + 7]) << 24);
            if ((flags & 1u) != 0) {
                for (u32 i = 0; i < count; ++i) {
                    if (ids[i] == apic_id) { out->status = 2; return; }
                }
                if (count == boot_cpu_capacity) { out->status = 2; return; }
                ids[count++] = apic_id;
            }
        } else if (type == 5) {
            // Local APIC Address Override
            if (len < 12) { out->status = 2; return; }
            u64 override_addr = 0;
            for (u32 b = 0; b < 8; ++b) {
                override_addr |= u64{bytes[offset + 4 + b]} << (b * 8);
            }
            if (override_addr == 0 || override_addr >= (1ull << 32) || (override_addr % 4096ull) != 0) {
                out->status = 2;
                return;
            }
            lapic_addr = override_addr;
        } else if (type == 9) {
            // Processor Local x2APIC (enabled x2APIC unsupported in v3 profile)
            if (len < 16) { out->status = 2; return; }
            const u32 flags = static_cast<u32>(bytes[offset + 8]) |
                              (static_cast<u32>(bytes[offset + 9]) << 8) |
                              (static_cast<u32>(bytes[offset + 10]) << 16) |
                              (static_cast<u32>(bytes[offset + 11]) << 24);
            if ((flags & 1u) != 0) { out->status = 2; return; }
        }
        offset += len;
    }

    if (count == 0) { out->status = 2; return; }
    out->status = 1;
    out->count = count;
    out->interrupt_controller_address = lapic_addr;
    for (u32 i = 0; i < count; ++i) out->hardware_ids[i] = ids[i];
}

inline void populate_acpi_platform(const efi_system_table* st, boot_cpu_topology* cpus,
                                   boot_dma_remapping* dma) {
    *cpus = {1, sizeof(boot_cpu_topology), 0, 0, 0, {0, 0, 0, 0}, {0, 0}};
    *dma = {0, 0, 0};

    const acpi_rsdp* rsdp = find_rsdp(st);
    if (!rsdp) return;
    static constexpr u8 expected_sig[8] = {'R', 'S', 'D', ' ', 'P', 'T', 'R', ' '};
    for (u32 i = 0; i < 8; ++i) {
        if (rsdp->signature[i] != expected_sig[i]) return;
    }
    if (!acpi_checksum_ok(reinterpret_cast<const u8*>(rsdp), 20)) return;

    const acpi_sdt_header* root = nullptr;
    bool is_xsdt = false;
    if (rsdp->revision >= 2 && rsdp->length >= sizeof(acpi_rsdp) &&
        acpi_checksum_ok(reinterpret_cast<const u8*>(rsdp), rsdp->length) &&
        rsdp->xsdt_address != 0) {
        root = reinterpret_cast<const acpi_sdt_header*>(rsdp->xsdt_address);
        is_xsdt = true;
    } else if (rsdp->rsdt_address != 0) {
        root = reinterpret_cast<const acpi_sdt_header*>(static_cast<u64>(rsdp->rsdt_address));
    }
    if (!root || root->length < sizeof(acpi_sdt_header) || root->length > 65536 ||
        !acpi_checksum_ok(reinterpret_cast<const u8*>(root), root->length)) {
        return;
    }
    const u32 stride = is_xsdt ? 8u : 4u;
    const u32 entry_bytes = root->length - sizeof(acpi_sdt_header);
    const u32 entry_count = entry_bytes / stride;
    const auto* entries = reinterpret_cast<const u8*>(root) + sizeof(acpi_sdt_header);

    for (u32 i = 0; i < entry_count && i < 256; ++i) {
        u64 addr = 0;
        for (u32 b = 0; b < stride; ++b) {
            addr |= u64{entries[i * stride + b]} << (b * 8);
        }
        if (addr == 0) continue;
        const auto* tbl = reinterpret_cast<const acpi_sdt_header*>(addr);
        if (sig4_equal(tbl->signature, "APIC")) {
            parse_madt(tbl, cpus);
        } else if (sig4_equal(tbl->signature, "DMAR")) {
            // Mark DMAR present-but-unsupported until UEFI DMAR/PCI verification is added.
            dma->status = 2;
        }
    }
}

} // namespace xos::uefi
