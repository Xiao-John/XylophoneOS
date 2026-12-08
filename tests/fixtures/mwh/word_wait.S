/* SPDX-License-Identifier: Apache-2.0 */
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
