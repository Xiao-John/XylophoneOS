# SPDX-License-Identifier: Apache-2.0
.global _start
.text
_start:
 xor %esp,%esp
 mov $60,%eax
 syscall
 ud2
.section .note.GNU-stack,"",@progbits
