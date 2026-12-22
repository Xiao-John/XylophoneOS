/* SPDX-License-Identifier: LicenseRef-MITNC-1.0 */
.global _start
.text
_start:
    movabs $0x1122334455667788,%r12
    movq %r12,%xmm0
    mov $56,%eax
    syscall
    test %rax,%rax
    js bad
    jz child
    /* The child changes its FPU state and FS. Parent retains both. */
    movq %xmm0,%rbx
    cmp %r12,%rbx
    jne bad
    movabs $0x50000000,%rbx
    cmp %rbx,%fs:0
    jne bad
    movq $0x55,-8(%rsp)
    mov $100,%eax
    syscall
    test %rax,%rax
    jne bad
    cmpq $0x55,-8(%rsp)
    jne bad
    movq %xmm0,%rbx
    cmp %r12,%rbx
    jne bad
    mov $60,%eax
    xor %edi,%edi
    syscall
    ud2
child:
    movq %xmm0,%rbx
    cmp %r12,%rbx
    jne bad
    movabs $0x50010000,%rbx
    cmp %rbx,%fs:0
    jne bad
    movabs $0x8877665544332211,%r13
    movq %r13,%xmm0
    movq $0x66,-8(%rsp)
    mov $101,%eax
    syscall
    test %rax,%rax
    jne bad
    movq %xmm0,%rbx
    cmp %r13,%rbx
    jne bad
    cmpq $0x66,-8(%rsp)
    jne bad
    movabs $0x50010000,%rbx
    cmp %rbx,%fs:0
    jne bad
    mov $60,%eax
    xor %edi,%edi
    syscall
    ud2
bad:
    mov $60,%eax
    mov $95,%edi
    syscall
    ud2
.section .note.GNU-stack,"",@progbits
