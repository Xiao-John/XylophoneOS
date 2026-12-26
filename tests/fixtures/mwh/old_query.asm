; SPDX-License-Identifier: LicenseRef-MITNC-1.0
bits 64
global _start
section .text
_start:
 mov eax, 128
 xor edi, edi
 xor esi, esi
 xor edx, edx
 int 0x80
 cmp rax, -2
 jne bad
 mov eax, 1
 lea rdi, [rel message]
 mov esi, end_message-message
 int 0x80
 xor edi, edi
 jmp exit
bad:
 mov edi, 73
exit:
 mov eax, 2
 int 0x80
 ud2
section .rodata
message: db 'F11_OLD_UNKNOWN_NEG2',10
end_message:
section .note.GNU-stack noalloc noexec nowrite progbits
