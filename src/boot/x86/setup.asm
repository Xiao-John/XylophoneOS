; SPDX-License-Identifier: LicenseRef-MITNC-1.0
; El Torito, no emulation. Only the first 512-byte EDD disk, only when
; it is the sole disk and the entire proposed installation extent is zero.
bits 16
org 0x7c00
%define source_segment 0x1000
%define verify_segment 0x2000
%define saved_mbr 0x600
%define total_blocks (prefix_blocks + data_blocks)

    jmp 0:enter
enter:
    cli
    xor ax, ax
    mov ss, ax
    mov sp, 0x7c00
    mov ds, ax
    mov es, ax
    cld
    sti
    jmp setup
times 510-($-$$) db 0
dw 0xaa55
times 1024-($-$$) db 0

setup:
    mov [optical], dl
    mov ax, 3
    int 0x10
    mov ax, 0x0600
    mov bh, 0x1f
    xor cx, cx
    mov dx, 0x184f
    int 0x10
    mov ax, 0x0600
    mov bh, 0x30
    xor cx, cx
    mov dx, 0x024f
    int 0x10
    mov si, welcome
    call print
    cmp byte [optical], 0x81
    jb unsupported
    cmp byte [0x475], 1
    jne unsupported
    mov dl, 0x80
    mov ah, 0x41
    mov bx, 0x55aa
    int 0x13
    jc unsupported
    cmp bx, 0xaa55
    jne unsupported
    test cx, 1
    jz unsupported
    mov si, parameters
    mov dl, 0x80
    mov ah, 0x48
    int 0x13
    jc unsupported
    cmp word [parameters], 26
    jb unsupported
    cmp word [parameters+24], 512
    jne unsupported
    cmp dword [parameters+20], 0
    jne .large
    cmp dword [parameters+16], disk_blocks*64
    jb too_small
.large:
    ; Select the matching sealed PC profile. Other Virtio slots are not
    ; interchangeable with the trusted 00:06.0 profile.
    mov dx, 0xcf8
    mov eax, 0x80003000
    out dx, eax
    mov dx, 0xcfc
    in eax, dx
    cmp eax, 0x10421af4
    je .virtio
    cmp eax, 0x10011af4
    je .virtio
    ; Firmware may have probed a nonexistent slave last.
    mov dx, 0x1f6
    mov al, 0xa0
    out dx, al
    mov dx, 0x3f6
    in al, dx
    in al, dx
    in al, dx
    in al, dx
    mov dx, 0x1f7
    in al, dx
    cmp al, 0xff
    je unsupported
    test al, al
    jz unsupported
    mov dword [prefix_lba], source_lba + prefix_blocks * 16
    mov dword [expected], ata_crc
    mov si, ata_text
    jmp .profile
.virtio:
    mov si, virtio_text
.profile:
    call print
    mov si, instructions
    call print
    call confirm
    mov si, checking
    call print
    mov dword [block], 0
.blank:
    call read_disk
    mov ax, verify_segment
    mov es, ax
    xor di, di
    xor eax, eax
    mov cx, 8192
    repe scasd
    jne occupied
    inc dword [block]
    test word [block], 1023
    jnz .scan_more
    mov si, dot
    call print
.scan_more:
    cmp dword [block], disk_blocks
    jb .blank
    mov si, found
    call print
    call confirm

    ; Generate the CRC32 table once. Bind the selected boot prefix and
    ; shared FAT image together before writing any part of the disk.
    xor bx, bx
.table:
    movzx eax, bx
    shr eax, 2
    mov cx, 8
.next_bit:
    shr eax, 1
    jnc .shifted
    xor eax, 0xedb88320
.shifted:
    loop .next_bit
    mov [crc_table+bx], eax
    add bx, 4
    cmp bx, 1024
    jb .table
    mov si, verifying
    call print
    call read_pass
    mov si, copying
    call print
    mov byte [installing], 1
    call read_pass
    ; Commit the boot sector only after every other byte has been read back.
    mov word [packet+2], 1
    mov word [packet+4], saved_mbr
    mov word [packet+6], 0
    mov dword [packet+8], 0
    mov dl, 0x80
    mov ax, 0x4300
    call transfer
    mov dword [block], 0
    call read_disk
    mov ax, verify_segment
    mov es, ax
    xor di, di
    mov si, saved_mbr
    mov cx, 256
    repe cmpsw
    jne io_error
    mov si, completed
    call print
    call wait_enter
    xor ax, ax
    mov es, ax
    mov si, saved_mbr
    mov di, 0x7c00
    mov cx, 256
    rep movsw
    mov dl, 0x80
    jmp 0:0x7c00

read_pass:
    mov dword [block], 0
    mov dword [checksum], -1
.next:
    mov eax, [block]
    shl eax, 4
    cmp dword [block], prefix_blocks
    jae .volume
    add eax, [prefix_lba]
    jmp .read
.volume:
    add eax, source_lba + prefix_blocks*16
.read:
    mov [packet+8], eax
    mov word [packet+2], 16
    mov word [packet+4], 0
    mov word [packet+6], source_segment
    mov dl, [optical]
    mov ah, 0x42
    call transfer
    mov ax, source_segment
    mov es, ax
    mov eax, [checksum]
    xor si, si
    mov cx, 32768
.crc:
    xor al, [es:si]
    movzx bx, al
    shl bx, 2
    shr eax, 8
    xor eax, [crc_table+bx]
    inc si
    loop .crc
    mov [checksum], eax
    cmp byte [installing], 0
    je .advance
    cmp dword [block], 0
    jne .write
    cmp word [es:510], 0xaa55
    jne damaged
    xor di, di
    mov si, saved_mbr
    mov cx, 256
.keep:
    xor ax, ax
    xchg ax, [es:di]
    mov [si], ax
    add si, 2
    add di, 2
    loop .keep
.write:
    call target
    mov word [packet+6], source_segment
    mov ax, 0x4300
    call transfer
    call read_disk
    mov ax, verify_segment
    mov es, ax
    push ds
    mov ax, source_segment
    mov ds, ax
    xor si, si
    xor di, di
    mov cx, 8192
    repe cmpsd
    pop ds
    jne io_error
.advance:
    inc dword [block]
    test word [block], 255
    jnz .no_dot
    mov si, dot
    call print
.no_dot:
    cmp dword [block], total_blocks
    jb .next
    mov eax, [checksum]
    not eax
    cmp eax, [expected]
    jne damaged
    ret

target:
    mov eax, [block]
    shl eax, 6
    mov [packet+8], eax
    mov word [packet+2], 64
    mov word [packet+4], 0
    mov dl, 0x80
    ret
read_disk:
    call target
    mov word [packet+6], verify_segment
    mov ah, 0x42
transfer:
    mov si, packet
    push ds
    int 0x13
    pop ds
    jc io_error
    cld
    ret
confirm:
    xor ah, ah
    int 0x16
    cmp al, 27
    je cancel
    cmp al, 13
    jne confirm
    ret
wait_enter:
    xor ah, ah
    int 0x16
    cmp al, 13
    jne wait_enter
    ret
print:
    lodsb
    test al, al
    jz .done
    out 0xe9, al
    mov ah, 0x0e
    mov bx, 7
    int 0x10
    jmp print
.done:
    ret

%macro failure 2
%1:
    mov si, %%text
    call print
    cli
%%stop:
    hlt
    jmp %%stop
%%text db 13,10,13,10,'    ',%2,13,10,0
%endmacro
failure unsupported, 'Connect one BIOS disk: Virtio at 00:06.0 or IDE primary master.'
failure too_small, 'Disk too small. Use an empty virtual disk of at least 1 GiB.'
failure occupied, 'Disk contains data. No changes made. Eject the ISO and restart.'
failure damaged, 'Installation media checksum failed. Check the ISO and retry.'
failure io_error, 'Disk or CD read/write verification failed. Installation stopped.'
failure cancel, 'Cancelled. No changes made. You can turn off the virtual machine.'

welcome db 13,10,'    XylophoneOS  ',release_version,'                                  Desktop Setup',13,10,13,10,13,10
        db '    Welcome to XOS',13,10,13,10
        db '    Install the Mobius Qt desktop, Notes, Demo, Dash and command-line tools.',13,10
        db '    The virtual disk will boot independently after installation.',13,10,13,10,0
virtio_text db '    Disk 0   /   Virtio block   /   PCI 00:06.0',13,10,0
ata_text db '    Disk 0   /   IDE primary master',13,10,0
instructions db '    Layout   /   BIOS boot and 512 MiB FAT32   /   remaining space unused',13,10,13,10
             db '    [Enter] Check blank disk       [Esc] Cancel',13,10,0
checking db 13,10,'    1 / 3   Checking the entire installation area ',0
found db ' empty',13,10,13,10,'    [Enter] Install XOS on Disk 0       [Esc] Cancel',13,10,0
verifying db 13,10,'    2 / 3   Verifying the installation media ',0
copying db 13,10,'    3 / 3   Installing and reading back ',0
completed db 13,10,13,10,'    Installation complete. Eject the ISO, then press Enter to start XOS.',13,10,0
dot db '.',0
align 4
parameters dw 30
           times 28 db 0
align 4
packet db 16,0
       dw 0,0,0
       dq 0
block dd 0
expected dd virtio_crc
prefix_lba dd source_lba
checksum dd 0
installing db 0
optical db 0
align 4
crc_table times 256 dd 0
times 8192-($-$$) db 0
