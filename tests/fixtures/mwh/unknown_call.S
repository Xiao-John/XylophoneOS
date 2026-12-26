/* SPDX-License-Identifier: LicenseRef-MITNC-1.0 */
.global _start
.section .text
_start:
    mov $0x7fffffff, %eax
    syscall
    cmp $-38, %rax
    jne failed
    mov $1, %eax
    mov $1, %edi
    lea message(%rip), %rsi
    mov $message_end-message, %edx
    syscall
    cmp $message_end-message, %rax
    jne failed
    xor %edi, %edi
    jmp exit
failed:
    mov $72, %edi
exit:
    mov $60, %eax
    syscall
    ud2
.section .rodata
message: .ascii "MWH_ENOSYS_OK\n"
message_end:
.section .note.GNU-stack,"",@progbits
