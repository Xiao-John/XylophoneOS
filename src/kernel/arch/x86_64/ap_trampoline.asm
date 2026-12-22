; SPDX-License-Identifier: LicenseRef-MITNC-1.0
; Immutable SIPI image copied to reserved physical 0x7000. Every AP selects
; its own immutable startup record at 0x6c00 using its actual hardware ID.
; It never clears shared BSS and never uses the BSP's stack.
section .rodata.ap_trampoline align=16
global ap_trampoline_begin, ap_trampoline_end
%define trampoline_base 0x7000
%define startup_records 0x6c00
bits 16
ap_trampoline_begin:
    cli
    cld
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    lgdt [trampoline_base + .gdt_pointer - ap_trampoline_begin]
    mov eax, cr0
    or eax, 1
    mov cr0, eax
    jmp dword 0x08:(trampoline_base + .protected - ap_trampoline_begin)
bits 32
.protected:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov eax, 1
    cpuid
    shr ebx, 24
    mov ecx, [startup_records]
    cmp ecx, 4
    ja .halt
    mov esi, startup_records + 8
.find:
    test ecx, ecx
    jz .halt
    cmp [esi], ebx
    je .selected
    add esi, 32
    dec ecx
    jmp .find
.selected:
    mov esp, [esi + 8]
    mov eax, cr4
    or eax, (1 << 5) | (1 << 9) | (1 << 10)
    mov cr4, eax
    mov eax, [esi + 24]
    mov cr3, eax
    mov ecx, 0xc0000080
    rdmsr
    or eax, (1 << 8) | (1 << 11)
    wrmsr
    mov eax, cr0
    and eax, ~((1 << 2) | (1 << 3))
    or eax, (1 << 31) | (1 << 16) | (1 << 1)
    mov cr0, eax
    jmp 0x18:(trampoline_base + .long_mode - ap_trampoline_begin)
.halt:
    cli
    hlt
    jmp .halt
bits 64
.long_mode:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov ss, ax
    xor eax, eax
    mov fs, ax
    mov gs, ax
    mov rsp, [rsi + 8]
    xor ebp, ebp
    fninit
    mov edi, [rsi + 4]
    mov rax, [rsi + 16]
    call rax
    ud2
align 8
.gdt:
    dq 0
    dq 0x00cf9b000000ffff
    dq 0x00cf93000000ffff
    dq 0x00af9b000000ffff
.gdt_end:
.gdt_pointer:
    dw .gdt_end - .gdt - 1
    dd trampoline_base + .gdt - ap_trampoline_begin
ap_trampoline_end:
section .note.GNU-stack noalloc noexec nowrite progbits
