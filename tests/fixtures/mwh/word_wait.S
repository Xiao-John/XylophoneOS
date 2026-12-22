/* SPDX-License-Identifier: LicenseRef-MITNC-1.0 */
.global _start
.text
_start:
    mov $56,%eax
    syscall
    test %rax,%rax
    js bad
    jz child
    mov $200,%eax
    syscall
    mov %rax,%rdi
    /* Keep a woken peer executing while the broker issues more wake calls. */
    mov $1000000,%ecx
1:  dec %ecx
    jnz 1b
    mov $203,%eax
    syscall
    test %rax,%rax
    jne bad
    jmp done
child:
    mov $201,%eax
    syscall
    test %rax,%rax
    jne bad
    mov $202,%eax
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
    mov $96,%edi
    syscall
    ud2
.section .note.GNU-stack,"",@progbits
