// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// x0 = normalized boot_info, x1 = memory_region array. No firmware stack use.
.section .text.entry, "ax"
.global kernel_entry
.type kernel_entry, %function
kernel_entry:
    msr daifset, #15
    mrs x2, CurrentEL
    cmp x2, #4
    b.ne .Lhalt
    msr spsel, #1
    adr x2, .Lvectors
    msr vbar_el1, x2
    isb
    adrp x2, kernel_stack_top
    mov sp, x2
    mov x29, xzr
    mov x30, xzr
    adrp x2, bss_start
    adrp x3, bss_end
.Lclear:
    cmp x2, x3
    b.hs .Lenter
    stp xzr, xzr, [x2], #16
    b .Lclear
.Lenter:
    b aarch64_bootstrap
.Lhalt:
    wfi
    b .Lhalt
.size kernel_entry, . - kernel_entry

// Fail closed on an early exception. The firmware's vectors are no longer ours.
.balign 2048
.Lvectors:
.rept 16
    b .Lhalt
    .space 124
.endr
