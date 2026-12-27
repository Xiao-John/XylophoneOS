/* SPDX-License-Identifier: LicenseRef-MITNC-1.0 */
.global _start
.text
_start:
    lea state(%rip),%rdi
    mov $340,%eax
    syscall
    test %rax,%rax
    jne bad
    fninit
    fld1
    mov $0x76543210,%r12d
    movq %r12,%xmm9
    pushq $0x13572468
    mov $341,%eax
    syscall
    mov %rax,%r13
    cmp $0x76543210,%r12
    jne bad
    movq %xmm9,%rcx
    cmp %r12,%rcx
    jne bad
    fistpl saved(%rip)
    cmpl $1,saved(%rip)
    jne bad
    popq %rcx
    cmp $0x13572468,%rcx
    jne bad
    cmpl $111,%fs:0
    jne bad
    test %r13,%r13
    jnz parent
    movl $222,%fs:0
    mov state(%rip),%edi
    mov $342,%eax
    syscall
    test %rax,%rax
    jnz fault
    mov $37,%edi
    mov $60,%eax
    syscall
    ud2
fault:
    mov 0x52000000,%rax
    ud2
parent:
    mov %r13,%rdi
    mov state(%rip),%esi
    mov $343,%eax
    syscall
    cmp $37,%rax
    jne bad
    xor %edi,%edi
    mov $60,%eax
    syscall
bad:
    mov $399,%eax
    syscall
    ud2
.data
.balign 16
state: .long 111,0,0,0
saved: .long 0
/* Require more than one batch even for a densely mapped image. */
.space 81920, 0x70
