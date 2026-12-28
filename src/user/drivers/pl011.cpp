// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/device.hpp>
#include <xos/thread_abi.hpp>

namespace {
using namespace xos;
volatile u32* registers;
volatile u32& reg(u32 offset) { return registers[offset / 4]; }
constexpr u32 data = 0, flags = 0x18, control = 0x30;
constexpr u32 rx_empty = 1u << 4, tx_full = 1u << 5;
bool send(u8 byte) {
    for (u32 attempt = 0; attempt < 65536; ++attempt) {
        if (!(reg(flags) & tx_full)) { reg(data) = byte; return true; }
    }
    return false;
}
}

extern "C" int xos_user_main(const xos::startup_info*) {
    using namespace xos;
    device_output grant{}, page{};
    if (device::bootstrap_claim(grant) || grant.rights != (device_right_query | device_right_mmio) ||
        device::map(grant.token, 0, 0, 4096, device_memory_read | device_memory_write, page) ||
        !page.address || page.length != 4096) return 1;
    registers = reinterpret_cast<volatile u32*>(page.address);
    reg(0x38) = 0; // poll, no IRQ grant
    reg(0x44) = 0x7ff;
    reg(control) = 0x301; // RX, TX and UART enabled, keep the firmware baud rate
    const char ready[] = "[virt] pl011 owner=el0\r\n";
    for (char c : ready) if (c && !send(static_cast<u8>(c))) return 2;
    u8 output[256], input[128];
    u32 pending = 0, sent = 0;
    for (;;) {
        const i64 amount = sdk::read(0, output, sizeof(output));
        if (amount < 0 || static_cast<u64>(amount) > sizeof(output)) return 3;
        for (i64 i = 0; i < amount; ++i) if (!send(output[i])) return 4;
        if (sent == pending) {
            sent = pending = 0;
            while (pending < sizeof(input) && !(reg(flags) & rx_empty)) {
                const u32 value = reg(data);
                if (value & 0xf00) { reg(4) = 0; continue; }
                input[pending++] = static_cast<u8>(value);
            }
        }
        if (sent < pending) {
            const i64 accepted = sdk::write(1, input + sent, pending - sent);
            if (accepted < 0 || static_cast<u64>(accepted) > pending - sent) return 5;
            sent += static_cast<u32>(accepted);
        }
        if (!amount && !pending) {
            const i64 now = sdk::syscall(sys_clock_monotonic);
            if (now < 0 || sdk::syscall(sys_sleep_until, static_cast<u64>(now) + thread_tick_ns) < 0)
                return 6;
        } else if (sent < pending) {
            sdk::yield();
        }
    }
}
