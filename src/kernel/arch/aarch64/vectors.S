// SPDX-License-Identifier: LicenseRef-MITNC-1.0
.section .text.entry, "ax"
.macro vector index
    .balign 128
    sub sp, sp, #320
    stp x0, x1, [sp]
    mov x1, #\index
    stp x1, x0, [sp, #288]
    b .Lsave
.endm

.balign 2048
.global arm_vectors
arm_vectors:
.irp slot,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15
    vector \slot
.endr
.balign 128
.Lsave:
    stp x2, x3, [sp, #16]
    stp x4, x5, [sp, #32]
    stp x6, x7, [sp, #48]
    stp x8, x9, [sp, #64]
    stp x10, x11, [sp, #80]
    stp x12, x13, [sp, #96]
    stp x14, x15, [sp, #112]
    stp x16, x17, [sp, #128]
    stp x18, x19, [sp, #144]
    stp x20, x21, [sp, #160]
    stp x22, x23, [sp, #176]
    stp x24, x25, [sp, #192]
    stp x26, x27, [sp, #208]
    stp x28, x29, [sp, #224]
    mrs x0, sp_el0
    stp x30, x0, [sp, #240]
    mrs x0, elr_el1
    mrs x1, spsr_el1
    stp x0, x1, [sp, #256]
    mrs x0, esr_el1
    mrs x1, far_el1
    stp x0, x1, [sp, #272]
    stp xzr, xzr, [sp, #304]
    mov x0, sp
    bl arm_exception

.global enter_frame
.type enter_frame, %function
enter_frame:
    mov sp, x0
    ldp x0, x1, [sp, #256]
    msr elr_el1, x0
    msr spsr_el1, x1
    ldp x30, x0, [sp, #240]
    msr sp_el0, x0
    ldp x28, x29, [sp, #224]
    ldp x26, x27, [sp, #208]
    ldp x24, x25, [sp, #192]
    ldp x22, x23, [sp, #176]
    ldp x20, x21, [sp, #160]
    ldp x18, x19, [sp, #144]
    ldp x16, x17, [sp, #128]
    ldp x14, x15, [sp, #112]
    ldp x12, x13, [sp, #96]
    ldp x10, x11, [sp, #80]
    ldp x8, x9, [sp, #64]
    ldp x6, x7, [sp, #48]
    ldp x4, x5, [sp, #32]
    ldp x2, x3, [sp, #16]
    ldp x0, x1, [sp], #320
    eret
.size enter_frame, . - enter_frame

.global probe_store
.global probe_branch
.global probe_recover
probe_store:
    str xzr, [x0]
    ret
probe_branch:
    br x0
probe_recover:
    ret
