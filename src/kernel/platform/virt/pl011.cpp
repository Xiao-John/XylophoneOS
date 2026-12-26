// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/platform.hpp>
#include <xos/console_transport.hpp>
#include <xos/byte_queue.hpp>
#include <xos/process_abi.hpp>
#include "../../arch/aarch64/translation.hpp"
#include "../../arch/aarch64/bootstrap.hpp"

namespace xos::platform {
namespace {
enum class state { early, service, closed };
state ownership;
byte_queue<32768> outgoing;
byte_queue<8192> incoming;
// QEMU virt PL011, accessed directly only before the irrevocable handoff.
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

void start_console_transport() {
    if (ownership != state::early) arch::halt();
    ownership = state::service;
}
void stop_console_transport() {
    ownership = state::closed;
    u8 ignored;
    while (outgoing.pop(ignored)) {}
    while (incoming.pop(ignored)) {}
}
bool debug_serial_attached() { return ownership == state::service; }
int debug_read() { u8 value; return incoming.pop(value) ? value : -1; }
int debug_peek() { u8 value; return incoming.peek(value) ? value : -1; }
i64 debug_write_bytes(const u8* bytes, usize length) {
    if (!debug_serial_attached()) return process_error_denied;
    usize accepted = 0;
    while (accepted < length && outgoing.push(bytes[accepted])) ++accepted;
    return accepted ? static_cast<i64>(accepted) : process_error_would_block;
}
i64 take_console_output(u8* bytes, u64 length) {
    if (!debug_serial_attached()) return process_error_denied;
    u64 count = 0;
    while (count < length && outgoing.pop(bytes[count])) ++count;
    return static_cast<i64>(count);
}
i64 submit_console_input(const u8* bytes, u64 length) {
    if (!debug_serial_attached()) return process_error_denied;
    u64 count = 0;
    while (count < length && incoming.push(bytes[count])) ++count;
    return static_cast<i64>(count);
}
bool debug_write(const char* text) {
    if (ownership == state::closed) return false;
    if (ownership == state::service) {
        while (*text) if (!outgoing.push(static_cast<u8>(*text++))) return false;
        return true;
    }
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
