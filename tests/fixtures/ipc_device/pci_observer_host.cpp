// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Production PCI observer with hardware PIO and page-table boundaries replaced.
#include <xos/device_backend.hpp>
#include <xos/memory.hpp>
#include <xos/pci.hpp>
#include "../../../src/kernel/core/device_grants.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <sys/wait.h>
#include <unistd.h>

using namespace xos;
extern "C" { alignas(page_size) u8 host_aperture[device_max_grants * page_size]; }
namespace {
u32 config[64]{};
u32 peer_config[64]{};
u32 host_config[64]{0x12378086};
u32 selected = 0;
u64 mapped_address = 0, mapped_physical = 0;
u32 maps = 0, unmaps = 0;
bool fail_map = false, fail_unmap = false;
bool peer_present = false;
bool keep_bme = false, refuse_bme = false, refuse_intx = false, keep_memory = false;
u8 initial_status = 0;
u32 command_writes = 0, bootstrap_inspections = 0;
constexpr u64 instance = 41;
constexpr u64 polling_rights = device_right_query | device_right_mmio | device_right_dma;
void device(u32 base) {
    std::memset(config, 0, sizeof(config));
    std::memset(peer_config, 0, sizeof(peer_config)); peer_present = false;
    config[0] = 0x10411af4;
    config[1] = 1u << 20;
    config[2] = 0x02000000;
    config[4] = base;
    config[0x34 / 4] = 0x40;
    config[0x3c / 4] = 0x010a;
    config[0x40 / 4] = 9 | (16u << 16) | (1u << 24);
    config[0x4c / 4] = 56;
    keep_bme = refuse_bme = refuse_intx = keep_memory = false;
    initial_status = 0;
}
void peer_device(u32 base) {
    std::memset(peer_config, 0, sizeof(peer_config)); peer_present = true;
    peer_config[0] = 0x100e8086; peer_config[2] = 0x02000000; peer_config[4] = base;
}
void firmware_block() {
    device(0xe0000000);
    config[0] = 0x10421af4; config[2] = 0x01000000;
    config[1] |= 7; initial_status = 15;
}
void sound_device() {
    device(0xe0000000);
    config[0] = 0x10591af4; config[2] = 0x04010000;
}
volatile u8& device_status() { assert(mapped_address); return *reinterpret_cast<volatile u8*>(mapped_address + 20); }
u32* selected_config() {
    if ((selected & 0xffffff00u) == 0x80000000u) return host_config;
    if ((selected & 0xffffff00u) == 0x80002800u) return config;
    if (peer_present && (selected & 0xffffff00u) == 0x80003000u) return peer_config;
    return nullptr;
}
void freeze_resources(u64 base = 0x100000, u64 length = 0x3f00000,
                      memory_kind kind = memory_kind::usable) {
    boot_info info{}; info.magic = boot_magic; info.version = boot_version; info.size = sizeof(info);
    info.region_count = 1; info.region_stride = sizeof(memory_region); info.flags = 1;
    memory_region region{base, length, kind, 1};
    assert(pci::initialize_resources(info, &region));
}
void scenario(const char* name, void (*body)()) {
    // Failed handoffs deliberately retain tombstones until reboot. Separate
    // processes exercise every failure without adding a production reset API.
    std::fflush(nullptr);
    const auto child = fork(); assert(child >= 0);
    if (!child) { body(); _exit(0); }
    int status = 0; assert(waitpid(child, &status, 0) == child);
    assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    std::puts(name);
}
device_grants::backend bootstrap_backend() {
    device_grants::backend io{};
    io.authorized = [](void*, u64 issuer, u64 owner) { return issuer == 8 && owner == 8; };
    io.inspect = [](void*, u64 id, u64 rights, device_grants::description& resources) {
        ++bootstrap_inspections;
        return platform::device_bootstrap_inspect(id, rights, resources);
    };
    io.disable = [](void*, u64 id) { platform::device_disable(id); };
    return io;
}
}

namespace xos::arch {
void out_dword(u16 port, u32 value) {
    if (port == 0xcf8) { selected = value; return; }
    assert(port == 0xcfc);
    if (auto* current = selected_config()) current[(selected & 255) / 4] = value;
}
u32 in_dword(u16 port) {
    assert(port == 0xcfc);
    auto* current = selected_config(); if (!current) return ~u32{0};
    const u32 offset = selected & 255, value = current[offset / 4];
    if (offset >= 16 && offset <= 36 && value == ~u32{0})
        return offset == 16 ? 0xfffff000u : 0;
    return value;
}
void out_word(u16 port, u16 value) {
    assert(port == 0xcfc || port == 0xcfe);
    auto* current_config = selected_config(); if (!current_config) return;
    if (current_config == config && (selected & 255) == 4 && port == 0xcfc) {
        ++command_writes;
        if (keep_bme) value |= 4;
        if (refuse_bme) value &= ~4u;
        if (refuse_intx) value &= ~0x400u;
        if (keep_memory) value |= 2;
    }
    auto& current = current_config[(selected & 255) / 4];
    const u32 shift = (port - 0xcfc) * 8;
    current = (current & ~(0xffffu << shift)) | (u32{value} << shift);
}
}
namespace xos {
memory_result map_pci_device_page(u64 address, u64 physical) {
    if (fail_map) return memory_result::out_of_memory;
    const auto begin = reinterpret_cast<u64>(host_aperture);
    assert(!mapped_address && address >= begin && address - begin < sizeof(host_aperture));
    assert(address % page_size == 0);
    std::memset(reinterpret_cast<void*>(address), 0, page_size);
    mapped_address = address; mapped_physical = physical; ++maps;
    *reinterpret_cast<volatile u8*>(address + 20) = initial_status;
    return memory_result::none;
}
memory_result unmap_page(u64 address) {
    assert(address == mapped_address);
    if (fail_unmap) return memory_result::invalid;
    std::memset(reinterpret_cast<void*>(address), 0xff, page_size);
    mapped_address = mapped_physical = 0; ++unmaps;
    return memory_result::none;
}
memory_result unmap_pci_device_page(u64 address) { return unmap_page(address); }
}
namespace xos::platform {
bool isolation_required;
bool isolation_active;
bool trusted_dma_compatibility = true;
void irq_unmask(u8) {}
bool dma_isolation_required() { return isolation_required; }
bool dma_isolation_active() { return isolation_active; }
bool dma_unisolated_compatibility_enabled() { return trusted_dma_compatibility; }
}

int main() {
    scenario("PCI_BOOT_INVENTORY_READ_ONLY_PASS", [] {
        device_pci_entry entry{};
        assert(platform::device_pci_boot_entry(0, entry) == device_io);
        device(0xe0000000); peer_device(0xe0010000); config[2] = 0x02000107;
        freeze_resources();
        const auto writes = command_writes;
        config[2] = 0x04010000;
        assert(!pci::resources_unchanged({0, 5, 0}));
        config[2] = 0x02000107;
        config[0] = 0x10591af4;
        selected = 123;
        assert(platform::device_pci_boot_entry(0, entry) == 0 && entry.instance == 1);
        assert(platform::device_pci_boot_entry(1, entry) == 0 && entry.instance == 41);
        assert(entry.version == 1 && entry.size == 32 && entry.count == 3 && entry.index == 1);
        assert(entry.vendor == 0x1af4 && entry.device == 0x1041 && entry.class_code == 2 &&
               entry.subclass == 0 && entry.interface == 1 && entry.revision == 7);
        assert(platform::device_pci_boot_entry(2, entry) == 0 && entry.instance == 49);
        assert(platform::device_pci_boot_entry(3, entry) == device_no_device);
        assert(platform::device_pci_boot_entry(~u64{0}, entry) == device_no_device);
        assert(selected == 123 && command_writes == writes && !maps);
        assert(!pci::resources_unchanged({0, 5, 0}));
    });
    scenario("PCI_DMA_SECURE_DEFAULT_DENY_PASS", [] {
        platform::trusted_dma_compatibility = false;
        device(0xe0000000); freeze_resources(); device_grants::description resources{};
        const auto before = command_writes;
        assert(platform::device_inspect(instance, polling_rights, resources) == device_denied);
        assert(platform::device_inspect(instance, device_right_query | device_right_mmio, resources) == 0);
        assert(command_writes > before && !(config[1] & 4) && !mapped_address);
        platform::trusted_dma_compatibility = true;
        assert(platform::device_inspect(instance, polling_rights, resources) == 0);
        device_status() = 0;
        platform::trusted_dma_compatibility = false;
        const auto guarded = command_writes;
        assert(!platform::device_dma_start(instance) && command_writes == guarded && !(config[1] & 4));
        platform::device_disable(instance);
    });
    scenario("PCI_OBSERVER_IMMUTABLE_MAPPING_PASS", [] {
        device_grants::description result{}; device(0xe0000000); freeze_resources();
        assert(platform::device_inspect(instance, device_right_all, result) == 0);
        assert(maps == 1 && mapped_physical == 0xe0000000 && platform::device_dma_stop(instance));
        assert(platform::device_inspect(instance, device_right_all, result) == device_no_device);
        platform::device_disable(instance);
        assert(unmaps == 1 && !mapped_address && !platform::device_dma_stop(instance));

        // A new lifetime may reuse the immutable boot-owned aperture.
        device(0xe0000000);
        assert(platform::device_inspect(instance, device_right_all, result) == 0);
        assert(maps == 2 && mapped_physical == 0xe0000000);
        auto* status = reinterpret_cast<volatile u8*>(mapped_address + 20);
        *status = 1; assert(!platform::device_dma_stop(instance));
        *status = 0; assert(platform::device_dma_stop(instance));
        fail_unmap = true; platform::device_disable(instance);
        device(0xe0000000);
        assert(platform::device_inspect(instance, device_right_all, result) == device_no_device && maps == 2);
        fail_unmap = false; platform::device_disable(instance);
        assert(unmaps == 2 && !mapped_address);

        // Changed resources and failed observer mappings cannot establish a grant.
        device(0);
        assert(platform::device_inspect(instance, device_right_all, result) == device_no_device && maps == 2);
        device(0xe0000000); fail_map = true;
        assert(platform::device_inspect(instance, device_right_all, result) == device_no_device && maps == 2);
        fail_map = false;
        assert(platform::device_inspect(instance, device_right_all, result) == 0 && maps == 3);
        platform::device_disable(instance);
        assert(unmaps == 3 && !mapped_address);
    });

    scenario("PCI_BAR_MUTATION_REJECT_PASS", [] {
        device(0xe0000000); freeze_resources(); device_grants::description resources{};
        assert(platform::device_inspect(instance, device_right_query | device_right_mmio, resources) == 0);
        config[4] = 0xe1000000;
        assert(!platform::device_memory_enable(instance));
        config[4] = 0xe0000000;
        assert(platform::device_memory_enable(instance));
    });
    scenario("PCI_RESERVED_BAR_REJECT_PASS", [] {
        device(0xe0000000); freeze_resources(0xdffff000, 0x2000, memory_kind::reserved);
        device_grants::description resources{};
        assert(platform::device_inspect(instance, device_right_query | device_right_mmio, resources) == device_no_device);
    });
    scenario("PCI_PLATFORM_BAR_REJECT_PASS", [] {
        device(0xfee00000); freeze_resources(); device_grants::description resources{};
        assert(platform::device_inspect(instance, device_right_query | device_right_mmio, resources) == device_no_device);
    });
    scenario("PCI_PEER_BAR_CONFLICT_REJECT_PASS", [] {
        device(0xe0000000); peer_device(0xe0000000); freeze_resources();
        device_grants::description resources{};
        assert(platform::device_inspect(instance, device_right_query | device_right_mmio, resources) == device_no_device);
    });

    scenario("PCI_MODERN_BLOCK_PROFILE_PASS", [] {
        device(0xe0000000); config[0] = 0x10421af4; config[2] = 0x01000000; freeze_resources();
        device_grants::description result{};
        assert(platform::device_inspect(instance, polling_rights, result) == 0);
        assert(config[1] & 0x400); assert(platform::device_dma_start(instance));
        device_status() = 15; assert(!platform::device_dma_stop(instance));
        device_status() = 0; assert(platform::device_dma_stop(instance)); platform::device_disable(instance);
    });
    scenario("PCI_TRANSITIONAL_BLOCK_PROFILE_PASS", [] {
        device(0xe0000000); config[0] = 0x10011af4; config[2] = 0x01000000; freeze_resources();
        device_grants::description result{};
        assert(platform::device_inspect(instance, polling_rights, result) == 0);
        assert(platform::device_dma_start(instance)); device_status() = 0;
        assert(platform::device_dma_stop(instance)); platform::device_disable(instance);
    });
    scenario("PCI_AHCI_PROFILE_REJECT_PASS", [] {
        device(0xe0000000); config[0] = 0x29228086; config[2] = 0x01060000; freeze_resources();
        device_grants::description result{};
        assert(platform::device_inspect(instance, device_right_all, result) == device_denied);
    });

    scenario("PCI_NVME_RESET_EVIDENCE_PASS", [] {
        platform::isolation_required = platform::isolation_active = true;
        platform::trusted_dma_compatibility = false;
        device(0xe4000000); config[0] = 0x00101b36; config[2] = 0x01080200;
        config[1] |= 7; initial_status = 1; freeze_resources();
        device_grants::description resources{};
        assert(platform::device_bootstrap_inspect(instance, polling_rights, resources) == 0);
        auto* cc = reinterpret_cast<volatile u32*>(mapped_address + 0x14);
        auto* csts = reinterpret_cast<volatile u32*>(mapped_address + 0x1c);
        *csts = 1;
        assert(!platform::device_dma_start(instance));
        *cc = 0; assert(!platform::device_dma_start(instance)); // EN alone is not a stop proof
        *csts = ~u32{0}; assert(!platform::device_dma_start(instance));
        *csts = 0; assert(platform::device_dma_start(instance));
        *cc = 1; *csts = 1; assert(!platform::device_dma_stop(instance));
        *cc = 0; assert(!platform::device_dma_stop(instance));
        *csts = 0; assert(platform::device_dma_stop(instance));
        platform::device_disable(instance); assert(!mapped_address);
    });

    scenario("PCI_SOUND_GRANT_RESET_CLOSE_PASS", [] {
        sound_device(); freeze_resources(); device_grants::store grants;
        auto io = bootstrap_backend();
        io.inspect = [](void*, u64 id, u64 rights, device_grants::description& resources) {
            return platform::device_inspect(id, rights, resources);
        };
        device_output out{};
        const device_grant_input input{8, instance, polling_rights, 0};
        const auto before = command_writes;
        assert(grants.grant(io, 9, input, out) == device_denied);
        assert(command_writes == before && !mapped_address);
        assert(grants.grant(io, 8, input, out) == 0);
        const u64 token = out.token;
        assert(mapped_physical == 0xe0000000 && (config[1] & 0x400));
        assert(grants.query(8, token, device_configuration_index, out) == 0 &&
               (out.attributes >> 32) == 0x10591af4);
        assert(grants.close(io, 9, token, false) == device_denied);
        assert(platform::device_dma_start(instance));
        device_status() = 15;
        assert(!platform::device_dma_stop(instance));
        device_status() = 0;
        assert(platform::device_dma_stop(instance));
        assert(grants.close(io, 8, token, false) == 0 && !mapped_address);
        assert(grants.query(8, token, 0, out) == device_stale);
        sound_device();
        assert(grants.grant(io, 8, input, out) == 0 && out.token != token);
        assert(grants.close(io, 8, out.token, false) == 0 && !mapped_address);
    });
    scenario("PCI_SOUND_EXACT_PROFILE_PASS", [] {
        sound_device(); freeze_resources(); device_grants::description resources{};
        for (u32 identity : {0x24158086u, 0x10581af4u, 0x10591234u}) {
            sound_device(); config[0] = identity;
            assert(platform::device_inspect(instance, polling_rights, resources) == device_denied);
        }
        sound_device(); config[2] = 0x04030000;
        assert(platform::device_inspect(instance, polling_rights, resources) == device_denied);
        sound_device(); config[2] = 0x02000000;
        assert(platform::device_inspect(instance, polling_rights, resources) == device_no_device);
        sound_device(); config[3] = 1u << 16;
        assert(platform::device_inspect(instance, polling_rights, resources) == device_denied);
        sound_device(); config[0x34 / 4] = 0;
        assert(platform::device_inspect(instance, polling_rights, resources) == device_no_device);
        assert(!mapped_address);
        sound_device();
        const auto before = command_writes;
        assert(platform::device_bootstrap_inspect(instance, polling_rights, resources) == device_denied);
        assert(command_writes == before && !mapped_address); // Files bootstrap remains block-only.
    });
    scenario("PCI_SOUND_ACTIVE_DEVICE_REFUSAL_PASS", [] {
        device_grants::description resources{};
        sound_device(); freeze_resources(); config[1] |= 4;
        const auto before = command_writes;
        assert(platform::device_inspect(instance, polling_rights, resources) == device_busy);
        assert(command_writes == before && !mapped_address);
        sound_device(); config[0x40 / 4] |= 0x60u << 8; config[0x60 / 4] = 5u | (1u << 16);
        assert(platform::device_inspect(instance, polling_rights, resources) == device_busy);
        assert(command_writes == before && !mapped_address);
        sound_device();
        assert(platform::device_inspect(instance, polling_rights, resources) == 0);
        assert(platform::device_dma_start(instance));
        keep_bme = true;
        assert(!platform::device_dma_stop(instance));
        platform::device_disable(instance);
        assert(mapped_address); // Failed bus-master readback cannot erase the observer.
        assert(platform::device_inspect(instance, polling_rights, resources) == device_no_device);
        keep_bme = false;
        assert(platform::device_dma_stop(instance));
        platform::device_disable(instance);
        assert(!mapped_address);
    });

    scenario("PCI_BOOTSTRAP_PENDING_RESET_PASS", [] {
        firmware_block(); freeze_resources(); device_grants::description resources{};
        const auto before = command_writes;
        assert(platform::device_inspect(instance, polling_rights, resources) == device_busy);
        assert(command_writes == before && (config[1] & 7) == 7 && !mapped_address);
        assert(platform::device_bootstrap_inspect(instance, polling_rights, resources) == 0);
        assert((config[1] & 0x404) == 0x400 && device_status() == 15);
        const auto paused = command_writes;
        for (u8 status : {15, 11}) {
            device_status() = status;
            assert(!platform::device_dma_start(instance));
            assert(command_writes == paused && !(config[1] & 4) && device_status() == status);
        }
        device_status() = 0;
        assert(platform::device_dma_start(instance) && (config[1] & 0x406) == 0x406);
        device_status() = 15;
        assert(platform::device_dma_start(instance)); // The pending gate applies only to first activation.
        assert(!platform::device_dma_stop(instance));
        device_status() = 0; assert(platform::device_dma_stop(instance));
        platform::device_disable(instance); assert(!mapped_address);
    });
    scenario("PCI_BOOTSTRAP_SEALED_OWNER_PASS", [] {
        firmware_block(); freeze_resources(); device_grants::store grants;
        auto io = bootstrap_backend(); device_output out{};
        const device_grant_input input{8, instance, polling_rights, 0};
        const auto before = command_writes, inspections = bootstrap_inspections;
        assert(grants.grant(io, 9, input, out) == device_denied);
        assert(command_writes == before && bootstrap_inspections == inspections);
        assert(grants.grant(io, 8, input, out) == 0);
        const u64 token = out.token;
        device_status() = 0; assert(platform::device_dma_start(instance)); device_status() = 15;
        const auto active = command_writes;
        assert(grants.grant(io, 8, input, out) == device_busy);
        assert(command_writes == active && bootstrap_inspections == inspections + 1 &&
               (config[1] & 4) && device_status() == 15);
        device_status() = 0;
        assert(grants.close(io, 8, token, false) == 0 && !mapped_address);
    });
    scenario("PCI_BOOTSTRAP_MSI_REFUSAL_PASS", [] {
        firmware_block(); freeze_resources();
        for (u32 kind : {5u, 0x11u}) {
            firmware_block(); device_grants::description resources{};
            config[0x40 / 4] |= 0x60u << 8;
            config[0x60 / 4] = kind | ((kind == 5 ? 1u : 0x8000u) << 16);
            const auto before = command_writes;
            assert(platform::device_bootstrap_inspect(instance, polling_rights, resources) == device_busy);
            assert(command_writes == before && (config[1] & 7) == 7 && !mapped_address);
        }
        device(0xe3000000); device_grants::description resources{};
        assert(platform::device_bootstrap_inspect(instance, polling_rights, resources) == device_denied);
        firmware_block();
        assert(platform::device_bootstrap_inspect(instance, device_right_all, resources) == device_denied);
    });
    scenario("PCI_BOOTSTRAP_START_READBACK_PASS", [] {
        firmware_block(); freeze_resources(); device_grants::description resources{};
        assert(platform::device_bootstrap_inspect(instance, polling_rights, resources) == 0);
        device_status() = 0; refuse_bme = true;
        assert(!platform::device_dma_start(instance));
        refuse_bme = false; device_status() = 15;
        const auto before = command_writes;
        assert(!platform::device_dma_start(instance) && command_writes == before);
        device_status() = 0; assert(platform::device_dma_start(instance));
        platform::device_disable(instance); assert(!mapped_address);
    });
    scenario("PCI_BOOTSTRAP_CLOSE_PENDING_PASS", [] {
        firmware_block(); freeze_resources(); device_grants::store grants;
        auto io = bootstrap_backend(); device_output out{};
        const device_grant_input input{8, instance, polling_rights, 0};
        assert(grants.grant(io, 8, input, out) == 0);
        assert(device_status() == 15 && grants.close(io, 8, out.token, false) == 0);
        assert(mapped_address && device_status() == 15 && !(config[1] & 6));
        io.inspect = [](void*, u64 id, u64 rights, device_grants::description& resources) {
            return platform::device_inspect(id, rights, resources);
        };
        const auto before = command_writes;
        for (u64 rights : {polling_rights, u64{device_right_query | device_right_mmio}}) {
            const device_grant_input retry{8, instance, rights, 0};
            assert(grants.grant(io, 8, retry, out) == device_no_device);
        }
        assert(command_writes == before && device_status() == 15);
    });
    scenario("PCI_BOOTSTRAP_MAP_FAILURE_QUARANTINE_PASS", [] {
        firmware_block(); freeze_resources(); device_grants::description resources{}; fail_map = true;
        assert(platform::device_bootstrap_inspect(instance, polling_rights, resources) == device_no_device);
        fail_map = false;
        assert(!mapped_address && !(config[1] & 4) && !platform::device_dma_start(instance));
        assert(!platform::device_dma_stop(instance));
        platform::device_disable(instance);
        const auto before = command_writes;
        assert(platform::device_inspect(instance, polling_rights, resources) == device_no_device);
        assert(platform::device_inspect(instance, device_right_query | device_right_mmio, resources) == device_no_device);
        assert(platform::device_bootstrap_inspect(instance, polling_rights, resources) == device_no_device);
        assert(command_writes == before && !mapped_address);
    });
    scenario("PCI_BOOTSTRAP_PAUSE_READBACK_QUARANTINE_PASS", [] {
        firmware_block(); freeze_resources(); device_grants::description resources{}; keep_bme = true;
        assert(platform::device_bootstrap_inspect(instance, polling_rights, resources) == device_io);
        keep_bme = false;
        assert(!mapped_address && !platform::device_dma_start(instance));
        platform::device_disable(instance);
        const auto before = command_writes;
        assert(platform::device_inspect(instance, polling_rights, resources) == device_no_device);
        assert(command_writes == before);
    });
    scenario("PCI_BOOTSTRAP_INTX_READBACK_QUARANTINE_PASS", [] {
        firmware_block(); freeze_resources(); device_grants::description resources{}; refuse_intx = true;
        assert(platform::device_bootstrap_inspect(instance, polling_rights, resources) == device_io);
        refuse_intx = false; platform::device_disable(instance);
        assert(!mapped_address && !platform::device_dma_start(instance));
        assert(platform::device_inspect(instance, polling_rights, resources) == device_no_device);
    });
    scenario("PCI_BOOTSTRAP_DISABLE_READBACK_PASS", [] {
        firmware_block(); freeze_resources(); device_grants::description resources{};
        assert(platform::device_bootstrap_inspect(instance, polling_rights, resources) == 0);
        device_status() = 0; assert(platform::device_dma_start(instance)); keep_memory = true;
        const auto before = unmaps;
        platform::device_disable(instance);
        assert(unmaps == before && mapped_address);
        assert(platform::device_inspect(instance, device_right_query | device_right_mmio, resources) == device_no_device);
        keep_memory = false; platform::device_disable(instance); assert(!mapped_address);
    });
}
