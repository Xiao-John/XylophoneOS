// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Each code section becomes one independent, position-independent EL0 image.
.macro call number
    mov x8, #\number
    svc #0
.endm
.macro print label, end
    adr x0, \label
    mov x1, #(\end - \label)
    call 1
.endm
.macro finish
    mov x0, #0
    call 2
    brk #1
.endm
.section .text.heartbeat,"ax"
    mov x19, #0x7731
    mov x20, #0x2345
    msr tpidr_el0, x20
    fmov d31, x19
    ins v31.d[1], x20
    mov x22, #0x400000
    msr fpcr, x22
    mov x23, #1
    msr fpsr, x23
    mov x21, #0
1:  call 7
    cbnz x21, 2f
    add x21, x0, #4
2:  cmp x0, x21
    b.lo 1b
    mrs x0, tpidr_el0
    cmp x0, x20
    b.ne 3f
    fmov x0, d31
    cmp x0, x19
    b.ne 3f
    umov x0, v31.d[1]
    cmp x0, x20
    b.ne 3f
    mrs x0, fpcr
    cmp x0, x22
    b.ne 3f
    mrs x0, fpsr
    cmp x0, x23
    b.ne 3f
    print context_ok, context_end
    finish
3:  brk #2
context_ok: .ascii "[arm] el0 context=tls+simd+gpr pass fpcr+fpsr=preserved\n"
context_end:
.section .text.spinner,"ax"
    // No system calls or voluntary yields. Only a timer IRQ can switch away.
    mov x19, #0xface
    fmov d31, x19
    msr tpidr_el0, x19
1:  b 1b
.section .text.receiver,"ax"
1:  mov x0, #1
    mov x1, #0x40010000
    mov x2, #64
    call 5
    cmn x0, #3                // empty: let the sender run
    b.ne 2f
    call 3
    b 1b
2:  tbnz x0, #63, 3f
    mov x1, x0
    mov x0, #0x40010000
    call 1
    finish
3:  brk #5
.section .text.sender,"ax"
    mov x0, #1
    adr x1, ping
    mov x2, #65
    call 4
    cmn x0, #2
    b.ne 3f
    mov x0, #1
    mov x1, #0xffff000000000000
    mov x2, #4
    call 4
    cmn x0, #2
    b.ne 3f
    print denied, denied_end
    mov x0, #1
    adr x1, ping
    mov x2, #(ping_end - ping)
    call 4
    cbnz x0, 3f
    // The legacy channel ends with either peer. Keep the sender alive
    // until the receiver has taken the one pending message and exited.
1:  call 3
    mov x0, #1
    adr x1, ping
    mov x2, #65
    call 4
    cmn x0, #2
    b.eq 1b
    cmn x0, #1
    b.ne 3f
    finish
3:  brk #3
denied: .ascii "[arm] el0 ipc=length+pointer rejected\n"
denied_end:
ping: .ascii "[arm] el0 ipc=ping\n"
ping_end:
.section .text.probe,"ax"
    mov x0, #0xffff000000000000
    mov x1, #0x42000000
    ldr xzr, [x0, x1]
    brk #4
.section .text.quitter,"ax"
    print bye, bye_end
    finish
bye: .ascii "[arm] el0 exit=clean\n"
bye_end:
