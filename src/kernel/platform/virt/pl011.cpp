// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/platform.hpp>
#include "../../arch/aarch64/translation.hpp"
#include "../../arch/aarch64/bootstrap.hpp"

namespace xos::platform {
namespace {
// QEMU virt PL011. The A0 console owns only polled boot diagnostics.
constexpr u64 uart = 0x09000000;
constexpr u32 data = 0x00, flags = 0x18, control = 0x30, interrupt_mask = 0x38;
constexpr u32 tx_full = 1u << 5;

volatile u32& reg(u32 offset) {
    return *reinterpret_cast<volatile u32*>(arch::translation::direct + uart + offset);
}
}

u64 debug_uart_address() { return uart; }

void debug_init(const boot_info*) {
    // Retain the firmware's line settings and disable interrupt-driven I/O.
    reg(interrupt_mask) = 0;
    reg(control) = (1u << 8) | 1u; // TXE | UARTEN
}

bool debug_write(const char* text) {
    while (*text) {
        u32 budget = 65536;
        while (reg(flags) & tx_full) {
            if (--budget == 0) return false;
        }
        reg(data) = static_cast<u8>(*text++);
    }
    return true;
}
}
