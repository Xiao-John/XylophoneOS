/* SPDX-License-Identifier: LicenseRef-MITNC-1.0 */
.global _start
.text
_start:
    mov $0x52000000,%ebx
    mov $300,%eax
    syscall
    test %rax,%rax
    jne bad
    /* A, B and read-only C share one page. No trap between these stores
       and the loads through the other aliases, including the last word. */
    cmpl $111,(%rbx)
    jne bad
    movl $222,(%rbx)
    mov 4096(%rbx),%edi
    cmp $222,%edi
    jne bad
    movl $333,8188(%rbx)
    mov 4092(%rbx),%esi
    cmp $333,%esi
    jne bad
    cmp %edi,8192(%rbx)
    jne bad
    cmp %esi,12284(%rbx)
    jne bad
    mov $301,%eax
    syscall
    test %rax,%rax
    jne bad
    /* The broker released the source and recreated it at the same VA.
       D refers to the replacement. The original views are still live. */
    cmpl $444,8192(%rbx)
    jne bad
    cmpl $333,8188(%rbx)
    jne bad
    cmpl $555,12288(%rbx)
    jne bad
    cmpl $0,16380(%rbx)
    jne bad
    movl $666,12288(%rbx)
    movl $888,4096(%rbx)
    mov 8192(%rbx),%edi
    mov 12288(%rbx),%esi
    mov $302,%eax
    syscall
    cmp $1,%eax
    je write_fault
    cmp $2,%eax
    je none_fault
    cmp $3,%eax
    je exec_fault
    test %rax,%rax
    jne bad
    /* Only A was removed and rebound to D. */
    cmpl $666,(%rbx)
    jne bad
    movl $777,(%rbx)
    cmpl $777,12288(%rbx)
    jne bad
    cmpl $888,4096(%rbx)
    jne bad
    cmpl $888,8192(%rbx)
    jne bad
    xor %edi,%edi
    jmp finish
write_fault:
    movl $999,8192(%rbx)
    jmp bad
none_fault:
    mov (%rbx),%eax
    jmp bad
exec_fault:
    /* A successful return instead of an instruction fault is a failure. */
    movb $0xc3,(%rbx)
    call *%rbx
bad:
    mov $93,%edi
finish:
    mov $60,%eax
    syscall
    ud2
.section .note.GNU-stack,"",@progbits
