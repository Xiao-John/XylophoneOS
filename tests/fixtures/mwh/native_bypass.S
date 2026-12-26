# SPDX-License-Identifier: LicenseRef-MITNC-1.0
.global _start
.text
_start:
 mov $1,%eax
 lea message(%rip),%rdi
 mov $18,%esi
 int $0x80
 ud2
message: .ascii "F11_BYPASS_FAILED\n"
.section .note.GNU-stack,"",@progbits
