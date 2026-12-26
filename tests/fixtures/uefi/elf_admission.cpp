// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "elf_loader.hpp"
#include "boot_policy.hpp"

namespace {
using namespace xos;
using namespace xos::uefi;

constexpr u64 page = 4096;
struct image {
    elf64_header header;
    elf64_program_header segments[2];
    u8 padding[3 * page - sizeof(header) - sizeof(segments)];
};

void check_boot_policy() {
    boot_policy valid{{'X', 'O', 'S', 'B', 'O', 'O', 'T', '1'}, 0, 3, 3, 0, {1, 2}};
    auto require = [](bool ok) {
        if (!ok) { std::fprintf(stderr, "UEFI boot policy check failed\n"); std::exit(1); }
    };
    for (u32 mask = 0; mask < 256; ++mask) {
        for (u32 choice = 0; choice < 3; ++choice) {
            auto p = valid;
            p.installed = static_cast<u8>(mask);
            p.preferred = static_cast<u8>(choice);
            p.crc[0] = mask & 1;
            p.crc[1] = mask & 2;
            require(p.valid() == (mask < 4 && choice < 2 && (mask & (1u << choice))));
        }
    }
    for (u32 seconds = 0; seconds < 256; ++seconds) {
        auto p = valid;
        p.seconds = static_cast<u8>(seconds);
        require(p.valid() == (seconds <= 30));
    }
    auto p = valid;
    p.installed = 1; // stale CRC for the uninstalled slot
    require(!p.valid());
    p = valid;
    p.reserved = 1;
    require(!p.valid());
    for (auto& byte : valid.magic) {
        byte ^= 1;
        require(!valid.valid());
        byte ^= 1;
    }
    efi_loaded_image_protocol loaded{};
    require(selected_slot(loaded) == -1);
    auto check = [&]<usize n>(const char16_t (&options)[n], int slot) {
        u16 words[n]{};
        for (usize i = 0; i < n; ++i) words[i] = options[i];
        loaded.load_options = words;
        loaded.load_options_size = sizeof(words);
        require(selected_slot(loaded) == slot);
        loaded.load_options_size -= 2;
        require(selected_slot(loaded) == slot);
        ++loaded.load_options_size;
        require(selected_slot(loaded) == -1);
        loaded.load_options_size = 514;
        require(selected_slot(loaded) == -1);
        loaded.load_options = reinterpret_cast<u8*>(words) + 1;
        loaded.load_options_size = sizeof(words);
        require(selected_slot(loaded) == -1);
    };
    check(u"xos-slot=A", 0);
    check(u"\\EFI\\BOOT\\XOSAA64.EFI xos-slot=B  ", 1);
    check(u"noxos-slot=B", -1);
    check(u"xos-slot=B extra", -1);
    check(u"xos-slot=C", -1);
    check(u"xos-slot=", -1);
    check(u"", -1);
    std::puts("[uefi-policy] slot masks, deadlines, CRC ownership and load options passed");
}

struct {
    u32 calls, type, memory_type;
    u64 pages, address;
} allocation;

// Crossing this boundary means the entire image was admitted. Refuse the
// allocation so the production loader never writes to a host physical address.
efi_status XOS_EFI_API record_allocation(u32 type, u32 memory_type, u64 pages,
                                         efi_physical_address* address) {
    allocation = {allocation.calls + 1, type, memory_type, pages, *address};
    return efi_invalid_parameter;
}

void check_profile(const char* name, u16 machine, u16 other_machine, u64 entry, u64 limit) {
    efi_boot_services services{};
    services.allocate_pages = record_allocation;
    image valid{};
    valid.header = {{0x7f, 'E', 'L', 'F', 2, 1, 1}, 2, machine, 1, entry, sizeof(elf64_header),
                    0, 0, sizeof(elf64_header), sizeof(elf64_program_header), 2, 0, 0, 0};
    valid.segments[0] = {pt_load, pf_r | pf_x, page, entry, entry, 64, 64, page};
    valid.segments[1] = {pt_load, pf_r | pf_w, 2 * page, entry + page, entry + page, 8, page + 1, page};

    unsigned checks = 0;
    auto check = [&](const char* test, auto mutate, u64 pages = 0, u64 size = sizeof(image)) {
        image file = valid;
        mutate(file);
        loaded_kernel kernel{};
        allocation = {};
        const bool loaded = load_kernel_elf(&services, reinterpret_cast<const u8*>(&file), size,
                                            machine, entry, limit, &kernel);
        if (loaded || allocation.calls != (pages ? 1u : 0u) ||
            (pages && (allocation.type != allocate_address || allocation.memory_type != efi_loader_data ||
                       allocation.pages != pages || allocation.address != entry))) {
            std::fprintf(stderr, "%s: unexpected allocation or load in %s\n", name, test);
            std::exit(1);
        }
        ++checks;
    };

    auto unchanged = [](image&) {};
    check("rounded BSS span", unchanged, 3);
    check("ends exactly at limit", [&](image& f) {
        f.segments[1].memsz = limit - f.segments[1].paddr;
    }, (limit - entry) / page);
    check("one byte beyond limit", [&](image& f) {
        f.segments[1].memsz = limit - f.segments[1].paddr + 1;
    });
    check("segment begins at limit", [&](image& f) { f.segments[1].paddr = f.segments[1].vaddr = limit; });
    check("wrong ISA", [&](image& f) { f.header.machine = other_machine; });
    check("wrong entry", [](image& f) { f.header.entry += 4; });
    check("truncated ELF header", unchanged, 0, sizeof(elf64_header) - 1);
    check("wrong ELF header size", [](image& f) { --f.header.ehsize; });
    check("truncated program headers", unchanged, 0, sizeof(elf64_header) + sizeof(valid.segments) - 1);
    check("overflowing program header extent", [](image& f) { f.header.phoff = ~u64{7}; });
    check("misaligned program headers", [](image& f) {
        auto* bytes = reinterpret_cast<u8*>(&f) + f.header.phoff;
        std::memmove(bytes + 1, bytes, sizeof(f.segments));
        ++f.header.phoff;
    });
    check("empty memory with file bytes", [](image& f) { f.segments[1].memsz = 0; });
    check("entry in BSS", [](image& f) { f.segments[0].filesz = 0; });
    check("entry not executable", [](image& f) { f.segments[0].flags = pf_r; });
    check("writable executable", [](image& f) { f.segments[0].flags |= pf_w; });
    check("overlapping pages", [](image& f) { f.segments[0].memsz = page + 1; });
    check("invalid alignment", [](image& f) { f.segments[1].align = 3; });
    check("incongruent file offset", [](image& f) { f.segments[1].offset += 8; });
    check("nonidentity address", [](image& f) { f.segments[1].vaddr += page; });
    check("overflowing file extent", [](image& f) {
        f.segments[1].offset = ~u64{page - 1};
        f.segments[1].filesz = page;
    });
    check("overflowing memory extent", [](image& f) { f.segments[1].memsz = ~u64{0}; });
    std::printf("[uefi-elf] %s: %u admission checks passed\n", name, checks);
}
} // namespace

int main() {
    check_boot_policy();
    check_profile("x86_64", 62, 183, 0x100000, 0x40000000);
    check_profile("aarch64", 183, 62, 0x42000000, 0x42200000);
}
