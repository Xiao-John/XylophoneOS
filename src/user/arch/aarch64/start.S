// SPDX-License-Identifier: LicenseRef-MITNC-1.0
.section .text.entry,"ax"
.global _start
.type _start,%function
_start:
    mov x29, xzr
    mov x30, xzr
    bl xos_native_entry
    bl _ZN3xos3sdk4exitEi
    brk #0
.size _start, . - _start
