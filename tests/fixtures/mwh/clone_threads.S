/* SPDX-License-Identifier: LicenseRef-MITNC-1.0 */
/* Raw Linux clone/futex consumer; linked as PIE with the locked interpreter. */
.global _start
.section .text
.macro stage value
    mov $\value,%r15d
.endm
_start:
    stage 0
    mov $186,%eax
    syscall
    cmp $1,%rax
    jne fail
    mov %eax,parent_tid(%rip)
    mov $39,%eax
    syscall
    cmp $1,%rax
    jne fail
    mov %rax,%rdi
    mov $302,%eax /* prlimit64(getpid(), RLIMIT_STACK, NULL, &limit). */
    mov $3,%esi
    xor %edx,%edx
    lea stack_limit(%rip),%r10
    syscall
    test %rax,%rax
    jne fail
    cmpq $0,stack_limit(%rip)
    je fail
    /* Existing parent TLS and clone-installed child TLS must stay distinct. */
    lea parent_tls(%rip),%rdi
    mov %rdi,(%rdi)
    lea child_tls(%rip),%rax
    mov %rax,(%rax)
    mov %rdi,%rsi
    mov $0x1002,%edi
    mov $158,%eax
    syscall
    test %rax,%rax
    jne fail
    lea parent_tls(%rip),%rax
    cmp %rax,%fs:0
    jne fail

    stage 1
    mov $435,%eax /* clone3 fallback remains honest ENOSYS. */
    xor %edi,%edi
    xor %esi,%esi
    syscall
    cmp $-38,%rax
    jne fail

    stage 2
    mov $202,%eax
    mov $1,%edi /* Alignment is checked before mapped-address validity. */
    mov $128,%esi
    xor %edx,%edx
    xor %r10d,%r10d
    xor %r8d,%r8d
    xor %r9d,%r9d
    syscall
    cmp $-22,%rax
    jne fail
    stage 3
    mov $202,%eax
    mov $0x1000,%edi /* Aligned, outside the target's user mappings. */
    mov $128,%esi
    xor %edx,%edx
    syscall
    cmp $-14,%rax
    jne fail
    stage 4
    mov $202,%eax
    lea mismatch_word(%rip),%rdi
    mov $128,%esi
    mov $8,%edx /* Stored value is seven: compare-and-park must refuse. */
    syscall
    cmp $-11,%rax
    jne fail
    stage 5
    mov $202,%eax
    lea mismatch_word(%rip),%rdi
    mov $128,%esi
    mov $7,%edx
    lea short_timeout(%rip),%r10
    syscall
    cmp $-110,%rax
    jne fail

    /* Rejections must neither publish a TID nor consume a virtual TID. */
    stage 6
    mov $56,%eax
    mov $0x103d0f00,%edi /* Unsupported namespace flag. */
    lea child_stack_end(%rip),%rsi
    lea child_tid(%rip),%rdx
    lea child_tid(%rip),%r10
    lea child_tls(%rip),%r8
    syscall
    cmp $-22,%rax
    jne fail
    stage 7
    mov $56,%eax
    mov $0x3d0f00,%edi
    mov $1,%esi
    lea child_tid(%rip),%rdx
    lea child_tid(%rip),%r10
    lea child_tls(%rip),%r8
    syscall
    cmp $-14,%rax
    jne fail
    stage 8
    mov $56,%eax
    mov $0x3d0f00,%edi
    lea child_stack_end(%rip),%rsi
    lea child_tid(%rip),%rdx
    lea child_tid(%rip),%r10
    mov $1,%r8d
    syscall
    cmp $-14,%rax
    jne fail
    stage 9
    mov $56,%eax
    mov $0x3d0f00,%edi
    lea child_stack_end(%rip),%rsi
    mov $1,%edx
    lea child_tid(%rip),%r10
    lea child_tls(%rip),%r8
    syscall
    cmp $-14,%rax
    jne fail
    cmpl $-1,child_tid(%rip)
    jne fail

    stage 10
    mov $56,%eax
    mov $0x3d0f00,%edi
    lea child_stack_end(%rip),%rsi
    lea child_tid(%rip),%rdx
    lea child_tid(%rip),%r10
    lea child_tls(%rip),%r8
    syscall
    test %rax,%rax
    js fail
    jz child
    /* First successful virtual TID is two despite the four failed clones. */
    cmp $2,%rax
    jne fail
    cmp %eax,child_tid(%rip)
    jne fail
    lea parent_tls(%rip),%rax
    cmp %rax,%fs:0
    jne fail
    mov $186,%eax
    syscall
    cmp $1,%rax
    jne fail
    movl $1,start_word(%rip)
    mov $202,%eax
    lea start_word(%rip),%rdi
    mov $129,%esi
    mov $1,%edx
    xor %r10d,%r10d
    xor %r8d,%r8d
    xor %r9d,%r9d
    syscall
    test %rax,%rax
    js fail

    stage 11
parent_ready:
    cmpl $1,ready_word(%rip)
    je parent_join
    mov $202,%eax
    lea ready_word(%rip),%rdi
    mov $128,%esi
    xor %edx,%edx
    xor %r10d,%r10d
    xor %r8d,%r8d
    xor %r9d,%r9d
    syscall
    test %rax,%rax
    je parent_ready
    cmp $-11,%rax
    je parent_ready
    jmp fail
parent_join:
    stage 12
    /* Until child has privately parked, mismatching shared WAIT is EAGAIN.
       Once it has parked, this bounded profile rejects mixed namespaces. */
namespace_wait_ready:
    mov $202,%eax
    lea namespace_word(%rip),%rdi
    xor %esi,%esi
    mov $1,%edx
    xor %r10d,%r10d
    xor %r8d,%r8d
    xor %r9d,%r9d
    syscall
    cmp $-11,%rax
    je namespace_wait_ready
    cmp $-95,%rax
    jne fail
    mov $202,%eax
    lea namespace_word(%rip),%rdi
    mov $1,%esi /* Shared wake cannot affect an active private waiter. */
    mov $1,%edx
    syscall
    test %rax,%rax
    jne fail
    mov $202,%eax
    lea namespace_word(%rip),%rdi
    mov $129,%esi
    mov $1,%edx
    syscall
    cmp $1,%rax
    jne fail
parent_join_retry:
    mov child_tid(%rip),%edx
    test %edx,%edx
    je parent_join_done
    js fail
    mov $202,%eax
    lea child_tid(%rip),%rdi
    mov $265,%esi /* FUTEX_WAIT_BITSET | FUTEX_CLOCK_REALTIME, shared. */
    xor %r10d,%r10d
    xor %r8d,%r8d
    mov $-1,%r9d /* FUTEX_BITSET_MATCH_ANY */
    syscall
    test %rax,%rax
    je parent_join_retry
    cmp $-11,%rax
    je parent_join_retry
    jmp fail
parent_join_done:
    cmpl $0,child_tid(%rip)
    jne fail
    cmpl $1,child_done(%rip)
    jne fail
    lea parent_tls(%rip),%rax
    cmp %rax,%fs:0
    jne fail
    /* The child's sys_exit(7) must not exit this process or select its result. */
    mov $186,%eax
    syscall
    cmp $1,%rax
    jne fail
    mov $1,%eax
    mov $1,%edi
    lea success(%rip),%rsi
    mov $success_end-success,%edx
    syscall
    cmp $success_end-success,%rax
    jne fail
    mov $231,%eax
    xor %edi,%edi
    syscall
    ud2

child:
    stage 13
    lea child_tls(%rip),%rax
    cmp %rax,%fs:0
    jne fail
    lea child_stack_end(%rip),%rax
    cmp %rax,%rsp
    jne fail
    mov $186,%eax
    syscall
    cmp $2,%rax
    jne fail
    cmp %eax,child_tid(%rip)
    jne fail
    cmp parent_tid(%rip),%eax
    je fail
    /* Register a real empty robust list with its Linux 24-byte head shape. */
    lea robust_head(%rip),%rdi
    mov %rdi,(%rdi)
    mov $24,%esi
    mov $273,%eax
    syscall
    test %rax,%rax
    jne fail
child_start:
    cmpl $1,start_word(%rip)
    je child_ready
    mov $202,%eax
    lea start_word(%rip),%rdi
    mov $128,%esi
    xor %edx,%edx
    xor %r10d,%r10d
    xor %r8d,%r8d
    xor %r9d,%r9d
    syscall
    test %rax,%rax
    je child_start
    cmp $-11,%rax
    je child_start
    jmp fail
child_ready:
    stage 14
    movl $1,ready_word(%rip)
    mov $202,%eax
    lea ready_word(%rip),%rdi
    mov $129,%esi
    mov $1,%edx
    xor %r10d,%r10d
    xor %r8d,%r8d
    xor %r9d,%r9d
    syscall
    test %rax,%rax
    js fail
    mov $202,%eax
    lea namespace_word(%rip),%rdi
    mov $128,%esi
    xor %edx,%edx
    xor %r10d,%r10d
    xor %r8d,%r8d
    xor %r9d,%r9d
    syscall
    test %rax,%rax
    jne fail
    /* Require an actual parent wait before exiting, independently of timing.
       A spurious wake is legal; parent retries until clear_child_tid is zero. */
child_observe_join:
    mov $202,%eax
    lea child_tid(%rip),%rdi
    mov $1,%esi /* Same shared namespace used by glibc clear_child_tid joins. */
    mov $1,%edx
    xor %r10d,%r10d
    xor %r8d,%r8d
    xor %r9d,%r9d
    syscall
    test %rax,%rax
    je child_observe_join
    cmp $1,%rax
    jne fail
    movl $1,child_done(%rip)
    mov $60,%eax
    mov $7,%edi
    syscall
    ud2

fail:
    lea failure_byte(%rip),%rsi
    add $65,%r15b
    mov %r15b,(%rsi)
    mov $1,%eax
    mov $2,%edi
    lea failure(%rip),%rsi
    mov $17,%edx
    syscall
    mov $231,%eax
    mov $92,%edi
    syscall
    ud2
.section .rodata
success: .ascii "MWH_CLONE_THREADS_PASS\n"
success_end:
short_timeout: .quad 0,1000000
.section .data
failure: .ascii "MWH_CLONE_FAIL "
failure_byte: .ascii "?\n"
.align 4
mismatch_word: .long 7
child_tid: .long -1
parent_tid: .long 0
start_word: .long 0
ready_word: .long 0
child_done: .long 0
namespace_word: .long 0
.align 8
stack_limit: .quad 0,0
.section .bss
.align 16
parent_tls: .zero 32
child_tls: .zero 32
robust_head: .zero 24
.align 4096
child_stack: .zero 4096
child_stack_end:
.section .note.GNU-stack,"",@progbits
