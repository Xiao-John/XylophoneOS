# SPDX-License-Identifier: LicenseRef-MITNC-1.0
.global _start
.text
_start:
    mov $10, %eax
    syscall
    test %rax, %rax
    jne bad
    movabs $0x50000000, %rbx
    mov %fs:0, %rax
    cmp %rbx, %rax
    jne bad
    movabs $0x4653544c53504153, %rax
    cmp %rax, 8(%rbx)
    jne bad
    mov $11, %eax
    syscall
    test %rax, %rax
    jne bad
    xor %edi, %edi
    jmp finish
bad:
    mov $75, %edi
finish:
    mov $60, %eax
    syscall
    ud2
.section .note.GNU-stack,"",@progbits
