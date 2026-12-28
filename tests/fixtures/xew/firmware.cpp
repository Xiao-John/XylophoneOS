// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <cassert>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include "apple_vz.hpp"

using namespace xos;
using namespace xos::uefi;
using namespace xos::uefi::apple;

namespace {
struct tables {
    acpi_rsdp root;
    u8 xsdt[60], gic[160], timer[72], pci[60];
};
void put(u8* data, u64 value, u32 bytes = 8) {
    for (u32 i = 0; i < bytes; ++i) data[i] = static_cast<u8>(value >> (8 * i));
}
void checksum(u8* data, u32 size, u32 index) {
    data[index] = 0;
    u8 sum = 0;
    for (u32 i = 0; i < size; ++i) sum += data[i];
    data[index] = static_cast<u8>(-sum);
}
template<usize size>
void seal(u8 (&data)[size], const char* name) {
    std::memcpy(data, name, 4);
    put(data + 4, size, 4);
    checksum(data, size, 9);
}
void setup(tables& data) {
    auto& root = data.root;
    std::memcpy(&root, "RSD PTR ", 8);
    root.revision = 2;
    root.length = sizeof(root);
    root.xsdt_address = reinterpret_cast<u64>(data.xsdt);
    checksum(reinterpret_cast<u8*>(&root), 20, 8);
    checksum(reinterpret_cast<u8*>(&root), sizeof(root), 32);
    put(data.xsdt + 36, reinterpret_cast<u64>(data.gic));
    put(data.xsdt + 44, reinterpret_cast<u64>(data.timer));
    put(data.xsdt + 52, reinterpret_cast<u64>(data.pci));
    seal(data.xsdt, "XSDT");
    auto* cpu = data.gic + 44;
    cpu[0] = 11; cpu[1] = 76; cpu[12] = 1;
    auto* dist = cpu + 76;
    dist[0] = 12; dist[1] = 24; dist[20] = 3;
    put(dist + 8, apple_vz::distributor);
    auto* redist = dist + 24;
    redist[0] = 14; redist[1] = 16;
    put(redist + 4, apple_vz::redistributor);
    put(redist + 12, 0x20000, 4);
    seal(data.gic, "APIC");
    data.timer[64] = 27;
    seal(data.timer, "GTDT");
    put(data.pci + 44, apple_vz::ecam);
    seal(data.pci, "MCFG");
}
void multiprocessor_topology() {
    tables data{};
    setup(data);
    u8 madt[160 + 16 * 76]{};
    std::memcpy(madt, data.gic, 160);
    apple_vz::cpu_topology cpus{};
    for (u32 count = 1; count <= 17; ++count) {
        const u32 end = 160 + (count - 1) * 76;
        auto* cpu = count == 1 ? madt + 44 : madt + end - 76;
        std::memcpy(cpu, data.gic + 44, 76);
        put(cpu + 68, count - 1);
        put(madt + 156, count * 0x20000, 4);
        assert(madt_matches(madt, end, &cpus) == (count <= 16));
        if (count <= 16) assert(cpus.count == count && cpus.affinity[count - 1] == count - 1);
        put(cpu + 68, 0);
        if (count > 1) assert(!madt_matches(madt, end, &cpus));
        put(cpu + 68, count - 1);
        put(madt + 156, (count + 1) * 0x20000, 4);
        assert(!madt_matches(madt, end, &cpus));
    }
    put(madt + 156, 2 * 0x20000, 4);
    put(madt + 44 + 68, 1);
    put(madt + 160 + 68, 0);
    assert(madt_matches(madt, 236, &cpus) && cpus.affinity[0] == 0 && cpus.affinity[1] == 1);
    put(madt + 160 + 68, 2);
    assert(!madt_matches(madt, 236, &cpus));
}
void topology() {
    tables data{};
    setup(data);
    memory_region region{reinterpret_cast<u64>(&data), sizeof(data), memory_kind::acpi_reclaim, 1};
    const acpi_view view{&region, 1};
    assert(view.matches(&data.root) && !view.matches(nullptr) && !view.contains(~u64{0}, 2));
    region.kind = memory_kind::usable;
    assert(!view.matches(&data.root));
    region.kind = memory_kind::acpi_nvs;
    --region.length;
    assert(!view.matches(&data.root));
    ++region.length;
    assert(view.matches(&data.root));
    data.root.extended_checksum ^= 1;
    assert(!view.matches(&data.root));
    data.root.extended_checksum ^= 1;
    data.gic[9] ^= 1;
    assert(!view.matches(&data.root));
    for (const auto index : {45, 56, 112, 128, 140, 148, 158}) {
        setup(data = {});
        data.gic[index] ^= 1;
        seal(data.gic, "APIC");
        assert(!view.matches(&data.root));
    }
    setup(data = {});
    data.timer[64] = 30;
    seal(data.timer, "GTDT");
    assert(!view.matches(&data.root));
    setup(data = {});
    data.pci[54] = 1;
    seal(data.pci, "MCFG");
    assert(!view.matches(&data.root));
    setup(data = {});
    put(data.xsdt + 52, reinterpret_cast<u64>(data.timer));
    seal(data.xsdt, "XSDT");
    assert(!view.matches(&data.root));
    put(data.xsdt + 52, ~u64{0});
    seal(data.xsdt, "XSDT");
    assert(!view.matches(&data.root));
}
void paths() {
    u8 path[64]{2, 1, 12, 0, 0xd0, 0x41, 3, 10, 0, 0, 0, 0,
                1, 1, 6, 0, 0, 6, 0x7f, 0xff, 4};
    assert(boot_instance(path) == 49 && !boot_instance(nullptr));
    path[16] = 7; path[17] = 31;
    assert(boot_instance(path) == 256);
    path[16] = 8;
    assert(!boot_instance(path));
    path[16] = 2; path[17] = 32;
    assert(!boot_instance(path));
    path[17] = 4; path[18] = 1;
    assert(!boot_instance(path));
    path[18] = 4; path[19] = 1; path[20] = 42;
    path[60] = 0x7f; path[61] = 0xff; path[62] = 4;
    assert(boot_instance(path) == 35);
    path[8] = 1;
    assert(!boot_instance(path));
    apple_vz::boot_record record{apple_vz::boot_signature, 1, 32, 256, apple_vz::no_time};
    assert(apple_vz::valid(record));
    record.esp_instance = 257;
    assert(!apple_vz::valid(record));
    record.esp_instance = 49; record.version = 2;
    assert(!apple_vz::valid(record));
}
void clock_samples() {
    efi_time t{};
    t.year = 1970; t.day = t.month = 1;
    assert(utc_seconds(t) == 0);
    t.year = 2000; t.month = 2; t.day = 29; t.zone = 2047;
    assert(utc_seconds(t) == 951782400);
    t.year = 2100;
    assert(utc_seconds(t) == apple_vz::no_time);
    t.year = 2024; t.zone = -60;
    assert(utc_seconds(t) == apple_vz::no_time);
    t.zone = 0; t.second = 60;
    assert(utc_seconds(t) == apple_vz::no_time);
    t.second = 0; t.nanosecond = 1000000000;
    assert(utc_seconds(t) == apple_vz::no_time);
}
}

int main() {
    topology();
    multiprocessor_topology();
    paths();
    clock_samples();
    std::puts("[xew] ACPI, PCI boot identity, handoff and EFI UTC PASS");
}
