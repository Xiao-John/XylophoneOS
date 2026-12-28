; SPDX-License-Identifier: MIT AND LicenseRef-MITNC-1.0
; Historical MIT content and prior Apache-2.0 grants are retained.
; x86-64 exception/IRQ/syscall entry stubs, frame entry, and GDT reload helper.
bits 64
default rel

extern interrupt_dispatch
extern interrupt_dispatch_stack
extern scheduler_idle_entry

section .text

%macro isr_no_error 1
global isr_%1
isr_%1:
    push qword 0
    push qword %1
    jmp interrupt_common
%endmacro

%macro isr_error 1
global isr_%1
isr_%1:
    push qword %1
    jmp interrupt_common
%endmacro

isr_no_error 0
isr_no_error 1
isr_no_error 2
isr_no_error 3
isr_no_error 4
isr_no_error 5
isr_no_error 6
isr_no_error 7
isr_error 8
isr_no_error 9
isr_error 10
isr_error 11
isr_error 12
isr_error 13
isr_error 14
isr_no_error 15
isr_no_error 16
isr_error 17
isr_no_error 18
isr_no_error 19
isr_no_error 20
isr_error 21
isr_no_error 22
isr_no_error 23
isr_no_error 24
isr_no_error 25
isr_no_error 26
isr_no_error 27
isr_no_error 28
isr_error 29
isr_error 30
isr_no_error 31

global irq0_stub
irq0_stub:
    push qword 0
    push qword 32
    jmp interrupt_common

global irq1_stub
irq1_stub:
    push qword 0
    push qword 33
    jmp interrupt_common
global irq12_stub
irq12_stub:
    push qword 0
    push qword 44
    jmp interrupt_common

global irq4_stub
irq4_stub:
    push qword 0
    push qword 36
    jmp interrupt_common

%macro device_irq_stub 1
global device_irq_%1
device_irq_%1:
    push qword 0
    push qword (32 + %1)
    jmp interrupt_common
%endmacro
device_irq_stub 2
device_irq_stub 3
device_irq_stub 5
device_irq_stub 6
device_irq_stub 7
device_irq_stub 8
device_irq_stub 9
device_irq_stub 10
device_irq_stub 11
device_irq_stub 13
device_irq_stub 14
device_irq_stub 15

; Per-CPU LSTAR entry. Fixed RIP-relative slots provide trusted stack state
; without clobbering a user GPR or trusting user GS/FS. NMI/DF use per-CPU IST.
extern execution_kernel_rsp
extern execution_user_rsp
%macro execution_syscall_entry 1
execution_syscall_stub_%1:
    mov [rel execution_user_rsp + %1 * 8], rsp
    mov rsp, [rel execution_kernel_rsp + %1 * 8]
    push qword 0x33
    push qword [rel execution_user_rsp + %1 * 8]
    push r11
    push qword 0x2b
    push rcx
    push qword 0
    push qword 129
    jmp interrupt_common
%endmacro
execution_syscall_entry 0
execution_syscall_entry 1
execution_syscall_entry 2
execution_syscall_entry 3

section .rodata
align 8
global execution_syscall_stub_table
execution_syscall_stub_table:
    dq execution_syscall_stub_0, execution_syscall_stub_1
    dq execution_syscall_stub_2, execution_syscall_stub_3
section .text

global syscall_stub
syscall_stub:
    push qword 0
    push qword 128
    jmp interrupt_common

global reschedule_stub
reschedule_stub:
    push qword 0
    push qword 240
    jmp interrupt_common
global shootdown_stub
shootdown_stub:
    push qword 0
    push qword 241
    jmp interrupt_common
global spurious_stub
spurious_stub:
    push qword 0
    push qword 255
    jmp interrupt_common
global local_timer_stub
local_timer_stub:
    push qword 0
    push qword 242
    jmp interrupt_common

; Discard the completed scheduler invocation before permitting its previous
; thread's kernel stack to be reclaimed on another CPU.
global enter_scheduler_idle
enter_scheduler_idle:
    mov rsp, rdi
    and rsp, -16
    xor ebp, ebp
    call scheduler_idle_entry
    ud2

global interrupt_common
interrupt_common:
    push rax
    push rbx
    push rcx
    push rdx
    push rsi
    push rdi
    push rbp
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push r14
    push r15

    cld                         ; user DF must never affect kernel C++/copies
    ; Keep the saved GPR/IRET frame on the thread. The scheduler can hand
    ; that thread to another CPU before dispatch returns, including across
    ; a VM continuation's interrupt wait. Move the call chain first.
    mov rbx, rsp                ; callee-saved, original RBX is in the frame
    mov rdi, rbx
    and rsp, -16
    call interrupt_dispatch_stack
    mov rsp, rax
    mov rdi, rbx
    and rsp, -16
    call interrupt_dispatch
    mov rsp, rax

    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rbp
    pop rdi
    pop rsi
    pop rdx
    pop rcx
    pop rbx
    pop rax
    add rsp, 16
    iretq

; Enter a ring3 frame that is already laid out like interrupt_common's stack.
global enter_frame
enter_frame:
    mov ax, 0x33
    mov ds, ax
    mov es, ax
    mov rsp, rdi
    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rbp
    pop rdi
    pop rsi
    pop rdx
    pop rcx
    pop rbx
    pop rax
    add rsp, 16
    iretq

; rdi points at { u16 limit; u64 base; }.
global gdt_load
gdt_load:
    lgdt [rdi]
    lea rax, [rel .reload]
    push qword 0x08
    push rax
    retfq
.reload:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov fs, ax
    mov gs, ax
    ret

section .rodata align=8
global irq_stub_table
irq_stub_table:
    dq irq0_stub, irq1_stub, device_irq_2, device_irq_3, irq4_stub, device_irq_5, device_irq_6, device_irq_7
    dq device_irq_8, device_irq_9, device_irq_10, device_irq_11, irq12_stub, device_irq_13, device_irq_14, device_irq_15
global exception_stub_table
exception_stub_table:
    dq isr_0, isr_1, isr_2, isr_3, isr_4, isr_5, isr_6, isr_7
    dq isr_8, isr_9, isr_10, isr_11, isr_12, isr_13, isr_14, isr_15
    dq isr_16, isr_17, isr_18, isr_19, isr_20, isr_21, isr_22, isr_23
    dq isr_24, isr_25, isr_26, isr_27, isr_28, isr_29, isr_30, isr_31

section .note.GNU-stack noalloc noexec nowrite progbits
