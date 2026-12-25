// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/memory.hpp>
#include <xos/platform.hpp>
#include "bootstrap.hpp"

extern "C" {
extern const xos::u8 kernel_start[], rodata_start[], data_start[], bss_end[];
extern const xos::u8 kernel_stack_bottom[], kernel_stack_top[], kernel_end[];
[[noreturn]] void kernel_main(const xos::boot_info*, const xos::memory_region*);
}

namespace xos {
namespace {
// TTBR0 covers 32-bit virtual addresses via L1/L2/L3, with no TTBR1 walks.
// A0 needs two RAM leaves (boot page and image) and one separate device leaf.
struct alignas(page_size) table {
    u64 slot[512];
};
table root, ram, devices, handoff, image, console;
constexpr u64 descriptor = 3; // table at L1/L2, page at L3
constexpr u64 accessed = 1ull << 10;
constexpr u64 inner_shareable = 3ull << 8;
constexpr u64 read_only = 1ull << 7;
constexpr u64 pxn = 1ull << 53;
constexpr u64 uxn = 1ull << 54;
constexpr u64 normal = descriptor | accessed | inner_shareable | uxn;
constexpr u64 rx = normal | read_only;
constexpr u64 ro = normal | read_only | pxn;
constexpr u64 rw = normal | pxn;
constexpr u64 device = descriptor | accessed | (1ull << 2) | pxn | uxn;

constexpr u64 mmu = 1, dcache = 1ull << 2, icache = 1ull << 12, wxn = 1ull << 19;
constexpr u64 enabled = mmu | dcache | icache | wxn;
constexpr u64 tcr = 32ull | (1ull << 8) | (1ull << 10) | inner_shareable << 4 |
                    (32ull << 16) | (1ull << 23) | (2ull << 30);
constexpr u64 mair = 0xff; // Attr0: Normal WB/WA, Attr1: Device-nGnRnE

u64 address(const void* pointer) { return reinterpret_cast<u64>(pointer); }
u64 table_entry(const table& t) { return address(&t) | descriptor; }
usize l1(u64 va) { return va >> 30; }
usize l2(u64 va) { return (va >> 21) & 511; }
usize l3(u64 va) { return (va >> 12) & 511; }

void activate_tables(u64 control) {
    asm volatile(
        "dsb sy\n"
        "msr mair_el1, %0\n"
        "msr tcr_el1, %1\n"
        "msr ttbr0_el1, %2\n"
        "msr ttbr1_el1, xzr\n"
        "isb\n"
        "tlbi vmalle1\n"
        "ic iallu\n"
        "dsb sy\n"
        "isb\n"
        "msr sctlr_el1, %3\n"
        "isb\n"
        : : "r"(mair), "r"(tcr), "r"(address(&root)), "r"(control | enabled) : "memory");
}

// AT verifies effective translations and permissions. Execute restrictions
// are checked against the active leaf descriptors and SCTLR_EL1.WXN.
bool page_verified(u64 va, u64 entry, u64 attributes) {
    u64 read, write, user;
    asm volatile(
        "at s1e1r, %3\n isb\n mrs %0, par_el1\n"
        "at s1e1w, %3\n isb\n mrs %1, par_el1\n"
        "at s1e0r, %3\n isb\n mrs %2, par_el1\n"
        : "=&r"(read), "=&r"(write), "=&r"(user) : "r"(va) : "memory");
    if (!(user & 1)) return false;
    if (!attributes) return !entry && (read & 1) && (write & 1);
    return entry == (va | attributes) && !(read & 1) &&
        (read & 0x0000fffffffff000ull) == va &&
        ((write & 1) != 0) == ((attributes & read_only) != 0);
}
}

u64 supported_physical_address_limit() {
    // This stage uses TCR_EL1.IPS=0 (32 bits), even on a wider CPU.
    return 1ull << 32;
}

namespace arch {
const char* name() { return "aarch64"; }

[[noreturn]] void halt() {
    asm volatile("msr daifset, #15" : : : "memory");
    for (;;) asm volatile("wfi" : : : "memory");
}

bool bootstrap_verified(const boot_info& info) {
    const u64 start = address(kernel_start), boot = start - page_size;
    const u64 uart = platform::debug_uart_address();
    u64 el, control, ttbr, sp;
    asm volatile("mrs %0, CurrentEL\n mrs %1, sctlr_el1\n mrs %2, ttbr0_el1\n mov %3, sp"
                 : "=r"(el), "=r"(control), "=r"(ttbr), "=r"(sp));
    if (el != 4 || (control & enabled) != enabled || ttbr != address(&root) ||
        sp < address(kernel_stack_bottom) || sp >= address(kernel_stack_top) || (sp & 15) ||
        info.kernel_start != start || info.kernel_end != address(kernel_end) ||
        root.slot[l1(start)] != table_entry(ram) || root.slot[l1(uart)] != table_entry(devices) ||
        ram.slot[l2(start)] != table_entry(image) || ram.slot[l2(boot)] != table_entry(handoff) ||
        devices.slot[l2(uart)] != table_entry(console) ||
        !page_verified(boot, handoff.slot[l3(boot)], ro) ||
        !page_verified(uart, console.slot[l3(uart)], device) ||
        !page_verified(0, 0, 0)) return false;
    for (u64 va = start; va < address(kernel_end); va += page_size) {
        const u64 flags = va < address(rodata_start) ? rx : va < address(data_start) ? ro :
                          va == address(bss_end) ? 0 : rw;
        if (!page_verified(va, image.slot[l3(va)], flags)) return false;
    }
    return true;
}
}

extern "C" [[noreturn]] void aarch64_bootstrap(const boot_info* info, const memory_region* regions) {
    u64 control;
    asm volatile("mrs %0, sctlr_el1" : "=r"(control));
    const u64 start = address(kernel_start), boot = start - page_size;
    const u64 uart = platform::debug_uart_address();
    if ((control & (mmu | dcache | icache)) || (uart % page_size) ||
        uart >= supported_physical_address_limit() || l1(uart) == l1(start)) arch::halt();

    root.slot[l1(start)] = table_entry(ram);
    root.slot[l1(uart)] = table_entry(devices);
    ram.slot[l2(start)] = table_entry(image);
    ram.slot[l2(boot)] = table_entry(handoff);
    devices.slot[l2(uart)] = table_entry(console);
    handoff.slot[l3(boot)] = boot | ro;
    console.slot[l3(uart)] = uart | device;
    for (u64 va = start; va < address(kernel_end); va += page_size) {
        if (va == address(bss_end)) continue; // unmapped stack guard
        image.slot[l3(va)] = va | (va < address(rodata_start) ? rx : va < address(data_start) ? ro : rw);
    }
    activate_tables(control);

    // Enforce the v1-only handoff before the shared validator can follow any
    // optional descriptor or a firmware-supplied pointer outside this page.
    if (address(info) != boot || address(regions) != boot + sizeof(boot_info) ||
        info->version != boot_version || info->firmware != firmware_kind::uefi ||
        info->reserved || info->reserved_low_end != start) {
        platform::debug_init(nullptr);
        platform::debug_write("[boot] result=failed reason=arm_handoff\r\n");
        arch::halt();
    }
    static_assert(sizeof(boot_info) + max_memory_regions * sizeof(memory_region) <= page_size);
    kernel_main(info, regions);
}
}
