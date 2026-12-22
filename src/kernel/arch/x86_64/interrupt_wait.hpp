// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include "smp.hpp"
namespace xos::arch {
// Entered/resumed with IF=0. Publication is protected by the kernel gate, but
// the gate must be released while the CPU waits for an interrupt or another
// CPU's wake. STI/HLT retains the original lost-wakeup boundary.
inline void wait_for_interrupt() {
    const bool held = kernel_gate_held();
    if (held) kernel_gate_leave();
    __asm__ volatile("sti; hlt; cli" ::: "memory");
    if (held) kernel_gate_enter();
}
}
