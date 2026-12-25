// SPDX-License-Identifier: MIT AND LicenseRef-MITNC-1.0
// Historical MIT base; XOS platform interrupt ownership changes are Apache-2.0.
#pragma once
#include <xos/types.hpp>

// Implemented by the selected platform; common kernel code knows no ports,
// firmware interrupt numbers, register names, or device addresses.
namespace xos { struct boot_info; struct memory_region; }
namespace xos::platform {
void debug_init(const boot_info* info);
// Reached only after the common boot map and C++ runtime checks succeed.
[[noreturn]] void continue_boot(const boot_info& info, const memory_region* regions);
// Initialize the platform interrupt controller and timer once, leaving IF=0.
void interrupts_init();
// IRQ0 time advancement and platform acknowledgement, no scheduling policy.
void timer_interrupt();
// Best-effort, idempotent safety stop for the PC Speaker output gate.
void pc_speaker_stop();
// Select PIT channel 2 with the fixed speaker mode; never exposes port 0x43.
void pc_speaker_prepare_tone();
// Interrupt-controller mechanisms; do not advance time or access devices.
void irq_mask(u8 irq);
void irq_unmask(u8 irq);
void irq_acknowledge(u8 irq);
bool debug_write(const char* text);
i64 debug_write_bytes(const u8* bytes, usize length);
// Returns one received byte, or -1 when the input is empty. Polling only.
int debug_read();
int debug_peek();
// Irreversibly detach COM1 from the legacy debug console for this boot.
// Fails while a received byte is pending; never consumes it.
bool debug_detach_serial();
bool debug_serial_attached();
// PC wall clock: snapshot UTC RTC at boot, then advance it from monotonic ticks.
bool realtime_clock_init(u64 monotonic_ns);
i64 realtime_clock_ns(u64 monotonic_ns);
}
namespace xos::arch {
// Select the boot-normalized CPU topology before installing exception state.
void cpu_topology_init(const boot_info& info);
const char* name();
[[noreturn]] void halt();
}
