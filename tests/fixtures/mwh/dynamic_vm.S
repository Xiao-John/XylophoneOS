/* SPDX-License-Identifier: LicenseRef-MITNC-1.0 */
.global _start
.section .text
_start:
    /* Anonymous map and full-range mprotect preflight across a hole. */
    mov $9,%eax
    xor %edi,%edi
    mov $4096,%esi
    mov $3,%edx
    mov $0x22,%r10d
    mov $-1,%r8
    xor %r9d,%r9d
    syscall
    test %rax,%rax
    js fail
    mov %rax,%r12
    movq $123,(%r12)
    mov $10,%eax
    mov %r12,%rdi
    mov $8192,%esi
    mov $1,%edx
    syscall
    cmp $-12,%rax
    jne fail
    movq $456,(%r12) /* first page must remain writable */
    mov $10,%eax
    mov %r12,%rdi
    mov $4096,%esi
    xor %edx,%edx
    syscall
    test %rax,%rax
    jne fail
    mov $10,%eax
    mov %r12,%rdi
    mov $4096,%esi
    mov $3,%edx
    syscall
    test %rax,%rax
    jne fail
    cmpq $456,(%r12)
    jne fail
    /* Unsupported W+X and read-only rootfs writes fail explicitly. */
    mov $10,%eax
    mov %r12,%rdi
    mov $4096,%esi
    mov $7,%edx
    syscall
    cmp $-22,%rax
    jne fail
    mov $257,%eax
    mov $-100,%rdi
    lea libc_name(%rip),%rsi
    mov $1,%edx
    syscall
    cmp $-30,%rax
    jne fail
    /* MAP_FIXED of the same file reloads private modifications. */
    mov $257,%eax
    mov $-100,%rdi
    lea libc_name(%rip),%rsi
    xor %edx,%edx
    syscall
    test %rax,%rax
    js fail
    mov %rax,%r13
    mov $9,%eax
    mov %r12,%rdi
    mov $4096,%esi
    mov $3,%edx
    mov $0x12,%r10d
    mov %r13,%r8
    xor %r9d,%r9d
    syscall
    cmp %r12,%rax
    jne fail
    cmpl $0x464c457f,(%r12)
    jne fail
    movl $0,(%r12)
    mov $9,%eax
    mov %r12,%rdi
    mov $4096,%esi
    mov $1,%edx
    mov $0x12,%r10d
    mov %r13,%r8
    xor %r9d,%r9d
    syscall
    cmp %r12,%rax
    jne fail
    mov $3,%eax
    mov %r13,%rdi
    syscall
    test %rax,%rax
    jne fail
    cmpl $0x464c457f,(%r12) /* mapping survives descriptor close */
    jne fail
    mov $11,%eax
    mov %r12,%rdi
    mov $4096,%esi
    syscall
    test %rax,%rax
    jne fail
    /* Heap growth, initialization, shrink and regrowth. */
    mov $12,%eax
    xor %edi,%edi
    syscall
    mov %rax,%r12
    mov $12,%eax
    lea 4096(%r12),%rdi
    syscall
    lea 4096(%r12),%rdi
    cmp %rdi,%rax
    jne fail
    cmpq $0,(%r12)
    jne fail
    movq $987,(%r12)
    mov $12,%eax
    mov %r12,%rdi
    syscall
    cmp %r12,%rax
    jne fail
    mov $12,%eax
    lea 4096(%r12),%rdi
    syscall
    lea 4096(%r12),%rdi
    cmp %rdi,%rax
    jne fail
    cmpq $0,(%r12)
    jne fail
    mov $1,%eax
    mov $1,%edi
    lea success(%rip),%rsi
    mov $20,%edx
    syscall
    cmp $20,%rax
    jne fail
    mov $60,%eax
    xor %edi,%edi
    syscall
fail:
    mov $60,%eax
    mov $91,%edi
    syscall
.section .rodata
libc_name: .asciz "/lib/x86_64-linux-gnu/libc.so.6"
success: .ascii "MWH_DYNAMIC_VM_PASS\n"
.section .note.GNU-stack,"",@progbits
