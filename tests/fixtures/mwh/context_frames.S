/* SPDX-License-Identifier: LicenseRef-MITNC-1.0 */
.global _start
.text
.macro observe read_fs=0
    mov %rax,observation+0(%rip)
    mov %rbx,observation+8(%rip)
    mov %rcx,observation+16(%rip)
    mov %rdx,observation+24(%rip)
    mov %rsi,observation+32(%rip)
    mov %rdi,observation+40(%rip)
    mov %rbp,observation+48(%rip)
    mov %r8,observation+56(%rip)
    mov %r9,observation+64(%rip)
    mov %r10,observation+72(%rip)
    mov %r11,observation+80(%rip)
    mov %r12,observation+88(%rip)
    mov %r13,observation+96(%rip)
    mov %r14,observation+104(%rip)
    mov %r15,observation+112(%rip)
    mov %rsp,observation+120(%rip)
    pushfq
    popq observation+128(%rip)
    fxsave64 observation+144(%rip)
.if \read_fs
    mov %fs:0,%rax
    mov %rax,observation+136(%rip)
.else
    movq $0,observation+136(%rip)
.endif
.endm
_start:
    fninit
    fld1
    movdqa patterns+0(%rip),%xmm0
    movdqa patterns+16(%rip),%xmm1
    movdqa patterns+32(%rip),%xmm2
    movdqa patterns+48(%rip),%xmm3
    movdqa patterns+64(%rip),%xmm4
    movdqa patterns+80(%rip),%xmm5
    movdqa patterns+96(%rip),%xmm6
    movdqa patterns+112(%rip),%xmm7
    movdqa patterns+128(%rip),%xmm8
    movdqa patterns+144(%rip),%xmm9
    movdqa patterns+160(%rip),%xmm10
    movdqa patterns+176(%rip),%xmm11
    movdqa patterns+192(%rip),%xmm12
    movdqa patterns+208(%rip),%xmm13
    movdqa patterns+224(%rip),%xmm14
    movdqa patterns+240(%rip),%xmm15
    mov $0x102,%ebx
    mov $0x104,%edx
    mov $0x105,%esi
    lea metadata(%rip),%rdi
    mov $0x107,%ebp
    mov $0x108,%r8d
    mov $0x109,%r9d
    mov $0x10a,%r10d
    mov $0x10c,%r12d
    mov $0x10d,%r13d
    mov $0x10e,%r14d
    mov $0x10f,%r15d
    pushq $0x203
    popfq
    mov $210,%eax
    syscall
initial_return:
    observe 0
    mov $212,%eax
    lea metadata(%rip),%rdi
    syscall
    test %rax,%rax
    jz worker
    cmp $1,%rax
    jne bad
    mov $0x50030000,%ebx
compute:
    lock incl (%rbx)
    cmpl $0,4(%rbx)
    je compute
    mov $60,%eax
    xor %edi,%edi
    syscall
    ud2
handler:
    observe 1
    mov $211,%eax
    lea metadata(%rip),%rdi
    syscall
    ud2
worker:
    xor %r13d,%r13d
worker_round:
    mov %r13,%rdi
    mov $213,%eax
    syscall
    observe 1
    movabs $0x800000000000005a,%rax
    add %r13,%rax
    cmp %rax,observation(%rip)
    jne bad
    lea 0x77(%r13),%rax
    cmp %rax,%r12
    jne bad
    movq %xmm15,%rbx
    lea 0x66(%r13),%rax
    cmp %rax,%rbx
    jne bad
    mov %r13,%rax
    shl $4,%rax
    add $0x50010010,%rax
    cmp %rax,%fs:0
    jne bad
    mov %r13,%rdi
    mov $214,%eax
    syscall
    test %rax,%rax
    jne bad
    inc %r13
    cmp $8,%r13
    jb worker_round
    mov $60,%eax
    xor %edi,%edi
    syscall
    ud2
bad:
    mov $60,%eax
    mov $96,%edi
    syscall
    ud2
.balign 16
patterns:
.set pattern_index,0
.rept 16
    .quad 0x11000000+pattern_index,0x22000000+pattern_index
    .set pattern_index,pattern_index+1
.endr
.data
.balign 16
metadata:
    .quad initial_return,handler,observation
.balign 16
observation:
    .zero 656
.section .note.GNU-stack,"",@progbits
