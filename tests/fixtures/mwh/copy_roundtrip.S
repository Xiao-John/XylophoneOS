# SPDX-License-Identifier: LicenseRef-MITNC-1.0
.global _start
.text
_start:
 xor %eax,%eax
 xor %edi,%edi
 lea buffer(%rip),%rsi
 mov $8,%edx
 syscall
 cmp $8,%rax
 jne bad
 movabs $0x2159504f4348574d,%rax
 cmp %rax,buffer(%rip)
 jne bad
 xor %edi,%edi
 jmp finish
bad:
 mov $74,%edi
finish:
 mov $60,%eax
 syscall
 ud2
.data
.skip 4092,0
buffer: .quad 0
.section .note.GNU-stack,"",@progbits
