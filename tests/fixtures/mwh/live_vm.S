/* SPDX-License-Identifier: LicenseRef-MITNC-1.0 */
.global _start
.text
_start:
    mov $56,%eax
    syscall
    test %rax,%rax
    js bad
    jz worker
    mov $0x50030000,%ebx
    mov $0x52000000,%r13d
    xor %r12d,%r12d
compute:
    lock incl (%rbx)
    mov 4(%rbx),%eax
    cmp %r12d,%eax
    je compute
    mov %eax,%r12d
    cmp $5,%eax
    je done
    cmp $6,%eax
    je forbidden_read
    cmp $7,%eax
    je forbidden_write
    cmp $2,%eax
    je write_page
    cmp $4,%eax
    je write_page
    cmp $9,%eax
    jne read_page
write_page:
    mov 12(%rbx),%eax
    mov %eax,(%r13)
read_page:
    mov (%r13),%eax
    cmp 12(%rbx),%eax
    jne bad_data
    mov %eax,16(%rbx)
    mov %r12d,8(%rbx)
    jmp compute
forbidden_read:
    mov (%r13),%eax
    jmp bad_data
forbidden_write:
    movl $0xdeadbeef,(%r13)
    jmp bad_data
bad_data:
    movl $1,20(%rbx)
    jmp bad
worker:
    mov $301,%eax
    syscall
    test %rax,%rax
    jne bad
done:
    mov $60,%eax
    xor %edi,%edi
    syscall
    ud2
bad:
    mov $60,%eax
    mov $97,%edi
    syscall
    ud2
.section .note.GNU-stack,"",@progbits
