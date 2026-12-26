; SPDX-License-Identifier: LicenseRef-MITNC-1.0
bits 16
org 0x7c00
%include "layout.inc"

    jmp 0x0000:boot_start
boot_start:
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7c00
    cld
    mov [boot_drive], dl
    sti
    mov bx, 0x55aa
    mov ah, 0x41
    int 0x13
    jc boot_failure
    cmp bx, 0xaa55
    jne boot_failure
    test cx, 1
    jz boot_failure
    mov si, disk_packet
    mov dl, [boot_drive]
    mov ah, 0x42
    int 0x13
    jc boot_failure
    xor ax, ax
    mov ds, ax
    cmp dword [stage_two_address + 2], stage_two_magic
    jne boot_failure
    mov dl, [boot_drive]
    jmp 0:stage_two_address
boot_failure:
    xor ax, ax
    mov ds, ax
    mov si, disk_error
    call serial_init
    call put_string
    cli
.halt:
    hlt
    jmp .halt
boot_drive db 0
align 4
disk_packet:
    db 0x10, 0
    dw 32                     ; the complete bounded 16 KiB stage slot
    dw stage_two_address, 0
    dq 4                      ; LBA 1 is the independent boot-source header
disk_error: db "BOOT_ERROR: disk_stage", 13, 10, 0
%include "console.inc"
times 446 - ($ - $$) db 0       ; leave the ordinary MBR partition table intact
times 64 db 0
dw 0xaa55
