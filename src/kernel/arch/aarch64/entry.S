// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// x0 = normalized boot_info, x1 = memory_region array. No firmware stack use.
.section .text.entry, "ax"
.global kernel_entry
.type kernel_entry, %function
kernel_entry:
    msr tpidr_el1, xzr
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

// x0/x1 are physical boot arguments, x2 initial root, x3 empty user root,
// x4 SCTLR_EL1, x5 TCR_EL1. All references so far are PC-relative.
.global enter_virtual
.type enter_virtual, %function
enter_virtual:
    mov x8, xzr
.Lenable:
    mov x6, #0xff
    dsb sy
    msr mair_el1, x6
    msr tcr_el1, x5
    msr ttbr0_el1, x2
    msr ttbr1_el1, x2
    isb
    tlbi vmalle1
    ic iallu
    dsb sy
    isb
    msr sctlr_el1, x4
    isb
    mov x6, #0xffff000000000000
    adr x7, .Lhigh
    orr x7, x7, x6
    br x7
.Lhigh:
    adrp x7, kernel_stack_top
    mov x9, #20480
    msub x7, x8, x9, x7
    mov sp, x7
    mov x29, xzr
    mov x30, xzr
    adr x7, arm_vectors
    msr vbar_el1, x7
    orr x0, x0, x6
    orr x1, x1, x6
    msr ttbr0_el1, x3
    isb
    tlbi vmalle1is
    dsb ish
    isb
    cbnz x8, .Lsecondary
    b kernel_main
.Lsecondary:
    mov x0, #0x300000
    msr cpacr_el1, x0
    isb
    b arm_secondary_main
.size enter_virtual, . - enter_virtual

// PSCI passes the physical address of the per-CPU translation arguments.
.global arm_secondary_entry
.type arm_secondary_entry, %function
arm_secondary_entry:
    msr daifset, #15
    msr spsel, #1
    adr x1, .Lvectors
    msr vbar_el1, x1
    isb
    ldp x2, x3, [x0]
    ldp x4, x5, [x0, #16]
    ldr x8, [x0, #32]
    msr tpidr_el1, x8
    b .Lenable
.size arm_secondary_entry, . - arm_secondary_entry
