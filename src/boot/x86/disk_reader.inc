; SPDX-License-Identifier: LicenseRef-MITNC-1.0
; EDD is confined to the BIOS loader. One 2 KiB block is read through a low
; bounce buffer; the protected-mode caller's destination is never passed to
; firmware. No ATA port, PCI identity or optical drive is assumed.

; EDX:EAX = 2048-byte block number, EDI = output; advances EDI by 2048.
cd_read_one:
    pushad
    test edx, 0xc0000000
    jnz .bad
    shld edx, eax, 2
    shl eax, 2
    mov [edd_packet + 8], eax
    mov [edd_packet + 12], edx
    mov word [edd_packet + 2], 4
    mov byte [edd_failed], 1
    mov [edd_stack], esp
    jmp 0x20:edd_real_transition
.returned:
    cmp byte [edd_failed], 0
    jne .bad
    popad
    mov esi, 0x3000
    mov ecx, 512
    cld
    rep movsd
    clc
    ret
.bad:
    popad
    stc
    ret

bits 16
edd_real_transition:
    mov eax, cr0
    and eax, ~1
    mov cr0, eax
    jmp 0:edd_real_entry
edd_real_entry:
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7a00
    mov si, edd_packet
    mov dl, [boot_drive]
    mov ah, 0x42
    sti
    int 0x13
    cli
    pushf
    xor ax, ax
    mov ds, ax
    popf
    jc .read_done
    cmp word [edd_packet + 2], 4
    jne .read_done
    mov byte [edd_failed], 0
.read_done:
    lgdt [gdt_pointer]
    mov eax, cr0
    or eax, 1
    mov cr0, eax
    jmp 0x08:edd_protected_return

disk_query_parameters:
    pushad
    push ds
    push es
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov di, 0x5700
    mov cx, 16
    rep stosw
    mov word [0x5700], 30
    mov si, 0x5700
    mov dl, [boot_drive]
    mov ah, 0x48
    int 0x13
    pushf
    xor ax, ax
    mov ds, ax
    popf
    jc .bad
    cmp word [0x5700], 26
    jb .bad
    cmp word [0x5718], 512
    jne .bad
    mov eax, [0x5710]
    or eax, [0x5714]
    jz .bad
    pop es
    pop ds
    popad
    clc
    ret
.bad:
    pop es
    pop ds
    popad
    stc
    ret

bits 32
edd_protected_return:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov fs, ax
    mov gs, ax
    mov esp, [edd_stack]
    jmp cd_read_one.returned
align 4
edd_packet:
    db 0x10, 0
    dw 4
    dw 0x3000, 0
    dq 0
edd_stack dd 0
edd_failed db 0
