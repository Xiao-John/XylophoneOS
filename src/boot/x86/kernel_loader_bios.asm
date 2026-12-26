; SPDX-License-Identifier: LicenseRef-MITNC-1.0
; Shared BIOS kernel loader. Transport readers never define the kernel ABI.
bits 16
org 0x8000
%include "layout.inc"
%include "kernel_layout.inc"

%define memory_map_address 0x6000
%define boot_info_address 0x6800
%define payload_descriptor 0x6900
%define page_table_base kernel_bootstrap_tables
%define low_map_bytes ((kernel_memory_end + 0x1fffff) & ~0x1fffff)

    jmp short loader_start
    dd stage_two_magic

loader_start:
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7c00
    mov [boot_drive], dl
    cld
    sti
    call serial_init
    mov si, loader_message
    call put_string

    ; QEMU's selected baseline has CPUID; reject missing long mode, NX, or PAE.
    mov eax, 0x80000000
    cpuid
    cmp eax, 0x80000001
    jb cpu_failure
    mov eax, 0x80000001
    cpuid
    and edx, (1 << 29) | (1 << 20)
    cmp edx, (1 << 29) | (1 << 20)
    jne cpu_failure
    mov eax, 1
    cpuid
    test edx, 1 << 6
    jz cpu_failure

    ; Initialize fixed-size normalized header, all reserved fields zero.
    mov di, boot_info_address
    mov cx, 64 / 2
    xor ax, ax
    rep stosw
    mov dword [boot_info_address], 0x49534f58
    mov dword [boot_info_address + 4], 0x314f464e
    mov dword [boot_info_address + 8], 1
    mov dword [boot_info_address + 12], 64
    mov dword [boot_info_address + 20], 24
    mov dword [boot_info_address + 24], kernel_load_address
    mov dword [boot_info_address + 32], kernel_load_address
    mov dword [boot_info_address + 40], kernel_memory_end
    mov dword [boot_info_address + 48], 1 ; BIOS, metadata only

    ; E820 -> 24-byte normalized memory_region, at most 64 nonempty records.
    xor ebx, ebx
    mov di, memory_map_address
    mov word [map_calls], 0
.memory_next:
    inc word [map_calls]
    cmp word [map_calls], 256    ; terminate malformed endless firmware streams
    ja memory_failure
    mov eax, 0xe820
    mov edx, 0x534d4150
    mov ecx, 24
    mov dword [es:di + 20], 1
    push ds
    push di
    int 0x15
    pop di
    pop ds
    jc memory_failure          ; no silent use of an incomplete map
    cmp eax, 0x534d4150
    jne memory_failure
    cmp ecx, 20
    jb memory_failure
    cmp ecx, 24
    jb .attributes_ok
    test dword [di + 20], 1
    jz .memory_skip
.attributes_ok:
    mov eax, [di + 8]
    or eax, [di + 12]
    jz .memory_skip
    mov dword [di + 20], 1
    cmp dword [di + 16], 1
    jb .unknown_type
    cmp dword [di + 16], 5
    jbe .type_ok
.unknown_type:
    mov dword [di + 16], 2     ; unknown firmware memory is reserved
.type_ok:
    inc dword [boot_info_address + 16]
    add di, 24
.memory_skip:
    test ebx, ebx
    jz .memory_done
    cmp dword [boot_info_address + 16], 64
    jae memory_failure
    jmp .memory_next
.memory_done:
    cmp dword [boot_info_address + 16], 0
    je memory_failure
    call normalize_memory_map
    jc memory_failure
    mov dword [boot_info_address + 52], 1

    ; Prove the entire destination (including BSS/stack) lies in usable RAM.
    mov si, memory_map_address
    mov ecx, [boot_info_address + 16]
.find_kernel_ram:
    cmp dword [si + 16], 1
    jne .next_region
    cmp dword [si + 4], 0
    jne .next_region
    cmp dword [si], kernel_load_address
    ja .next_region
    mov eax, [si]
    mov edx, [si + 4]
    add eax, [si + 8]
    adc edx, [si + 12]
    jc memory_failure
    test edx, edx
    jnz .kernel_ram_ok
    cmp eax, kernel_memory_end
    jae .kernel_ram_ok
.next_region:
    add si, 24
    loop .find_kernel_ram
    jmp memory_failure
.kernel_ram_ok:
%ifdef bios_disk_transport
    call disk_query_parameters
    jc disk_parameter_failure
%endif

    ; Only boot stages occupy low RAM. ELF segments and the opaque install
    ; module are read from ISO extents after entering protected mode.
    ; Fast A20 gate, then verify with a restored alias probe at 0x500/0x100500.
    in al, 0x92
    and al, 0xfe
    or al, 2
    out 0x92, al
    cli
    mov ax, 0xffff
    mov es, ax
    mov bl, [0x500]
    mov bh, [es:0x510]
    mov byte [0x500], 0
    mov byte [es:0x510], 0xff
    cmp byte [0x500], 0xff
    mov [es:0x510], bh
    mov [0x500], bl
    je a20_failure
    xor ax, ax
    mov es, ax
    call display_probe
    cli
    lgdt [gdt_pointer]
    mov eax, cr0
    or eax, 1
    mov cr0, eax
    jmp 0x08:protected_entry

%ifdef bios_disk_transport
disk_parameter_failure:
    mov si, disk_error
    jmp loader_failure
%endif
cpu_failure:
    mov si, cpu_error
    jmp loader_failure
memory_failure:
    mov si, memory_error
    jmp loader_failure
a20_failure:
    xor ax, ax
    mov es, ax
    mov si, a20_error
loader_failure:
    call put_string
    cli
.halt:
    hlt
    jmp .halt

boot_drive db 0
map_calls dw 0
loader_message db "[loader] firmware=bios target=x86_64", 13, 10, 0
cpu_error db "BOOT_ERROR: cpu_requires_long_mode_nx_pae", 13, 10, 0
memory_error db "BOOT_ERROR: memory_map", 13, 10, 0
disk_error db "BOOT_ERROR: kernel_disk_read", 13, 10, 0
a20_error db "BOOT_ERROR: a20", 13, 10, 0

%include "console.inc"
%include "display.inc"
%include "memory_map.inc"

align 8
gdt:
    dq 0
    dq 0x00cf9b000000ffff      ; 0x08: 32-bit code, accessed bit already set
    dq 0x00cf93000000ffff      ; 0x10: data
    dq 0x00af9b000000ffff      ; 0x18: 64-bit code
%ifdef bios_disk_transport
    dq 0x00009b000000ffff      ; 0x20: 16-bit firmware thunk code
%endif
gdt_end:
gdt_pointer:
    dw gdt_end - gdt - 1
    dd gdt

bits 32
%include "acpi.inc"
%include "dmar.inc"
protected_entry:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov fs, ax
    mov gs, ax
    mov esp, 0x7c00
    cld
    call load_kernel32
    jnc load_done_32
    mov esi, [cd_error_message]
.error_next:
    lodsb
    test al, al
    jz .error_halt
    mov dx, 0x3f8
    out dx, al
    jmp .error_next
.error_halt:
    cli
    hlt
    jmp .error_halt
; --- 32-bit ATAPI + ISO9660 kernel load --------------------------------
%define cd_base 0x170
%define cd_ctrl 0x376
%define cd_data cd_base
%define cd_status (cd_base + 7)
%define cd_command (cd_base + 7)
%define cd_drive (cd_base + 6)
%define cd_pit_control 0x43
%define cd_pit_channel_2 0x42
%define cd_pit_gate 0x61
%define cd_wait_windows 18  ; 18 * 65536 PIT ticks at 1193182 Hz, just under 1 s

%ifdef bios_disk_transport
%include "disk_loader.inc"
%else
load_kernel32:
    mov dx, cd_ctrl
    mov al, 2                 ; mask device IRQ; bounded polling only
    out dx, al
    mov dx, cd_drive
    mov al, 0xa0
    out dx, al
    mov ecx, 4
.select_delay:
    in al, dx
    loop .select_delay
    mov dx, cd_status
    call cd_wait_not_busy
    jc .fail
    test al, 0x40
    jz .fail

    mov eax, 16
    xor edx, edx
    mov edi, 0x2000
    call cd_read_one
    jc .fail
    mov dword [cd_error_message], directory_error
    cmp byte [0x2000], 1
    jne .fail
    cmp dword [0x2001], 0x30304443
    jne .fail
    cmp byte [0x2005], '1'
    jne .fail
    cmp byte [0x2006], 1
    jne .fail
    cmp word [0x2080], 2048
    jne .fail
    mov eax, [0x2050]
    test eax, eax
    jz .fail
    mov [cd_volume_sectors], eax
    bswap eax
    cmp eax, [0x2054]
    jne .fail
    mov eax, [0x209e]
    mov [cd_root_lba], eax
    mov eax, [0x20a6]
    test eax, eax
    jz .fail
    cmp eax, 2048
    ja .fail
    mov [cd_root_size], eax
    mov dword [cd_file_sectors], 1
    mov eax, [cd_root_lba]
    mov [cd_file_lba], eax
    call check_extent
    jc .fail
    mov edi, 0x2800
    xor edx, edx
    mov dword [cd_error_message], read_error
    call cd_read_one
    jc .fail
    mov dword [cd_error_message], directory_error

    mov ebp, cd_kernel_name
    mov ecx, 12
    call find_record
    jc .fail
    mov eax, [ebx + 10]
    mov edx, eax
    bswap edx
    cmp edx, [ebx + 14]
    jne .fail
    mov dword [cd_error_message], kernel_size_error
    cmp eax, kernel_elf_bytes
    jne .fail
    cmp eax, iso_file_max_bytes
    ja .fail
    mov [cd_file_size], eax
    add eax, 2047
    jc .fail
    shr eax, 11
    mov [cd_file_sectors], eax
    mov eax, [ebx + 2]
    mov [cd_file_lba], eax
    call check_extent
    jc .fail
    mov eax, kernel_load_address
    mov edx, kernel_memory_end
    call check_ram
    jc .fail
    call load_elf
    jc .fail

    mov ebp, cd_dash_name
    mov ecx, 10
    call find_record
    jnc .payload_found
    cmp dword [cd_missing], 1
    je .no_payload
    jmp .fail
.payload_found:
    mov eax, [ebx + 10]
    mov edx, eax
    bswap edx
    cmp edx, [ebx + 14]
    jne .fail
    mov dword [cd_error_message], payload_size_error
    test eax, eax
    jz .fail
    cmp eax, iso_file_max_bytes
    ja .fail
    mov [cd_payload_size], eax
    add eax, 2047
    jc .fail
    and eax, ~2047
    mov [cd_payload_rounded], eax
    mov dword [cd_error_message], payload_memory_error
    call allocate_payload
    jc .fail
    mov eax, [ebx + 2]
    mov [cd_file_lba], eax
    mov eax, [cd_payload_size]
    add eax, 2047
    shr eax, 11
    mov [cd_file_sectors], eax
    call check_extent
    jc .fail
    mov edi, [cd_payload_address]
    call read_file
    jc .fail
    mov dword [payload_descriptor], 0x534f5858
    mov dword [payload_descriptor + 4], 0x31444c50
    mov eax, [cd_payload_address]
    mov [payload_descriptor + 8], eax
    mov dword [payload_descriptor + 12], 0
    mov eax, [cd_payload_size]
    mov [payload_descriptor + 16], eax
    mov dword [payload_descriptor + 20], 0
    mov dword [boot_info_address + 56], payload_descriptor
    mov dword [boot_info_address + 60], 0
.no_payload:
    clc
    ret
.fail:
    stc
    ret

%endif

; Allocate the module from complete, non-overlapping usable E820 RAM. Its
; address is a result, not a fixed 32 MiB window. BIOS transfers stay below 4G.
allocate_payload:
    push ebx
    mov esi, memory_map_address
    mov ecx, [boot_info_address + 16]
.next:
    cmp dword [esi + 16], 1
    jne .skip
    cmp dword [esi + 4], 0
    jne .skip
    mov eax, [esi]
    cmp eax, kernel_memory_end
    jae .above_kernel
    mov eax, kernel_memory_end
.above_kernel:
    add eax, 4095
    jc .skip
    and eax, ~4095
    mov edx, eax
    add edx, [cd_payload_rounded]
    jc .skip
    mov [cd_payload_address], eax
    push ecx
    push esi
    call check_ram
    pop esi
    pop ecx
    jnc .found
.skip:
    add esi, 24
    loop .next
    pop ebx
    stc
    ret
.found:
    pop ebx
    clc
    ret

; ELF64 ET_EXEC compatibility profile. The transport never stages the whole
; file: each PT_LOAD is copied through one 2 KiB sector buffer. Program headers
; are bounded independently of file size and validated before writing RAM.
load_elf:
    xor eax, eax
    xor edx, edx
    mov ecx, 64
    mov edi, 0x4000
    call read_range
    jc .bad
    mov dword [cd_error_message], kernel_elf_error
    cmp dword [0x4000], 0x464c457f
    jne .bad
    cmp dword [0x4004], 0x00010102
    jne .bad
    cmp dword [0x4010], 0x003e0002
    jne .bad
    cmp dword [0x4014], 1
    jne .bad
    cmp dword [0x4018], kernel_load_address
    jne .bad
    cmp dword [0x401c], 0
    jne .bad
    cmp word [0x4034], 64
    jne .bad
    cmp word [0x4036], 56
    jne .bad
    movzx ecx, word [0x4038]
    test ecx, ecx
    jz .bad
    cmp ecx, 16
    ja .bad
    mov [elf_count], ecx
    imul ecx, 56
    mov eax, [0x4020]
    mov edx, [0x4024]
    test edx, edx
    jnz .headers_offset_ok
    cmp eax, 64
    jb .bad
.headers_offset_ok:
    mov edi, 0x4000
    call read_range
    jc .bad
    mov dword [cd_error_message], kernel_elf_error
    mov ebp, 0x4000
    mov dword [elf_entry_found], 0
.validate:
    cmp dword [ebp], 1
    jne .next_header
    mov eax, [ebp + 20]
    or eax, [ebp + 28]
    or eax, [ebp + 36]
    or eax, [ebp + 44]
    or eax, [ebp + 52]
    jnz .bad
    mov eax, [ebp + 16]
    cmp eax, [ebp + 24]
    jne .bad
    cmp eax, kernel_load_address
    jb .bad
    mov edx, [ebp + 40]
    cmp edx, [ebp + 32]
    jb .bad
    add edx, eax
    jc .bad
    cmp edx, kernel_memory_end
    ja .bad
    mov ecx, [ebp + 8]
    mov esi, [cd_file_size]
    mov edi, [cd_file_size + 4]
    sub esi, ecx
    sbb edi, [ebp + 12]
    jc .bad
    test edi, edi
    jnz .file_bounds_ok
    cmp [ebp + 32], esi
    ja .bad
.file_bounds_ok:
    mov esi, [ebp + 48]
    test esi, esi
    jz .aligned
    lea edi, [esi - 1]
    test esi, edi
    jnz .bad
    sub ecx, eax
    test ecx, edi
    jnz .bad
.aligned:
    mov ecx, [ebp + 4]
    cmp ecx, 5
    je .text
    cmp ecx, 4
    je .rodata
    cmp ecx, 6
    jne .bad
    cmp eax, kernel_data_start
    jb .bad
    jmp .overlaps
.text:
    cmp edx, kernel_rodata_start
    ja .bad
    cmp eax, kernel_load_address
    jne .overlaps
    cmp edx, eax
    jbe .bad
    mov dword [elf_entry_found], 1
    jmp .overlaps
.rodata:
    cmp eax, kernel_rodata_start
    jb .bad
    cmp edx, kernel_data_start
    ja .bad
.overlaps:
    mov esi, 0x4000
.prior:
    cmp esi, ebp
    jae .next_header
    cmp dword [esi], 1
    jne .prior_next
    cmp dword [esi + 40], 0
    je .prior_next
    cmp dword [ebp + 40], 0
    je .prior_next
    mov ecx, [esi + 16]
    cmp ecx, edx
    jae .prior_next
    add ecx, [esi + 40]
    cmp eax, ecx
    jb .bad
.prior_next:
    add esi, 56
    jmp .prior
.next_header:
    add ebp, 56
    mov eax, ebp
    sub eax, 0x4000
    mov ecx, [elf_count]
    imul ecx, 56
    cmp eax, ecx
    jb .validate
    cmp dword [elf_entry_found], 1
    jne .bad
    mov ebp, 0x4000
.load:
    cmp dword [ebp], 1
    jne .next_load
    mov eax, [ebp + 8]
    mov edx, [ebp + 12]
    mov ecx, [ebp + 32]
    mov edi, [ebp + 24]
    call read_range
    jc .bad
    mov edi, [ebp + 24]
    add edi, [ebp + 32]
    mov ecx, [ebp + 40]
    sub ecx, [ebp + 32]
    xor eax, eax
    rep stosb
.next_load:
    add ebp, 56
    mov eax, ebp
    sub eax, 0x4000
    mov ecx, [elf_count]
    imul ecx, 56
    cmp eax, ecx
    jb .load
    clc
    ret
.bad:
    stc
    ret

; EDX:EAX=byte offset, ECX=length, EDI=destination. Preserve all registers.
; Source extents are u64 even though each bounded destination remains below 4G.
read_range:
    pushad
    mov esi, [cd_file_size]
    mov ebx, [cd_file_size + 4]
    sub esi, eax
    sbb ebx, edx
    jc .bad
    test ebx, ebx
    jnz .bounds_ok
    cmp ecx, esi
    ja .bad
.bounds_ok:
    mov [range_offset], eax
    mov [range_offset + 4], edx
    mov [range_remaining], ecx
    mov [range_destination], edi
.next:
    cmp dword [range_remaining], 0
    je .done
    mov eax, [range_offset]
    mov edx, [range_offset + 4]
    shrd eax, edx, 11
    shr edx, 11
    add eax, [cd_file_lba]
    adc edx, [cd_file_lba + 4]
    jc .bad
    mov edi, 0x2000
    mov dword [cd_error_message], read_error
    call cd_read_one
    jc .bad
    mov esi, [range_offset]
    and esi, 2047
    mov ecx, 2048
    sub ecx, esi
    cmp ecx, [range_remaining]
    jbe .amount
    mov ecx, [range_remaining]
.amount:
    add [range_offset], ecx
    adc dword [range_offset + 4], 0
    sub [range_remaining], ecx
    add esi, 0x2000
    mov edi, [range_destination]
    rep movsb
    mov [range_destination], edi
    jmp .next
.done:
    popad
    clc
    ret
.bad:
    popad
    stc
    ret

; Validate each root record before comparing its name. CF + missing=1 is optional absence.
find_record:
    mov [cd_name_length], ecx
    mov esi, 0x2800
    mov dword [cd_missing], 0
.next:
    mov edx, 0x2800
    add edx, [cd_root_size]
    cmp esi, edx
    jae .missing
    movzx eax, byte [esi]
    test eax, eax
    jz .missing
    cmp eax, 34
    jb .bad
    mov ebx, esi
    add eax, esi
    cmp eax, edx
    ja .bad
    movzx edx, byte [esi + 32]
    add edx, 33
    add edx, esi
    cmp edx, eax
    ja .bad
    test byte [esi + 25], 0x82 ; no directories or multi-extent files
    jnz .skip
    mov ecx, [cd_name_length]
    movzx edx, byte [esi + 32]
    cmp edx, ecx
    jne .skip
    lea esi, [esi + 33]
    mov edi, ebp
    repe cmpsb
    je .found
.skip:
    mov esi, eax
    jmp .next
.found:
    clc
    ret
.missing:
    mov dword [cd_missing], 1
.bad:
    mov dword [cd_error_message], directory_error
    stc
    ret

check_extent:
    mov eax, [cd_file_lba]
    cmp eax, [cd_volume_sectors]
    jae .bad
    mov edx, [cd_volume_sectors]
    sub edx, eax
    cmp [cd_file_sectors], edx
    ja .bad
    clc
    ret
.bad:
    mov dword [cd_error_message], extent_error
    stc
    ret

; EAX=first, EDX=rounded end. Keep EBX (the directory entry) intact.
check_ram:
    push ebx
    mov ebp, eax
    mov edi, edx
    mov esi, memory_map_address
    mov ecx, [boot_info_address + 16]
    xor ebx, ebx
.next:
    cmp dword [esi + 4], 0
    jne .skip
    cmp [esi], edi
    jae .skip
    mov eax, [esi]
    mov edx, [esi + 4]
    add eax, [esi + 8]
    adc edx, [esi + 12]
    jc .bad
    test edx, edx
    jnz .overlap
    cmp eax, ebp
    jbe .skip
.overlap:
    cmp dword [esi + 16], 1
    jne .bad
    cmp [esi], ebp
    ja .skip
    test edx, edx
    jnz .covered
    cmp eax, edi
    jb .skip
.covered:
    mov ebx, 1
.skip:
    add esi, 24
    loop .next
    test ebx, ebx
    jz .bad
    pop ebx
    clc
    ret
.bad:
    pop ebx
    stc
    ret

read_file:
    mov dword [cd_error_message], read_error
.next:
    mov eax, [cd_file_sectors]
    or eax, [cd_file_sectors + 4]
    jz .done
    mov eax, [cd_file_lba]
    mov edx, [cd_file_lba + 4]
    call cd_read_one
    jc .fail
    add dword [cd_file_lba], 1
    adc dword [cd_file_lba + 4], 0
    sub dword [cd_file_sectors], 1
    sbb dword [cd_file_sectors + 4], 0
    jmp .next
.done:
    clc
    ret
.fail:
    stc
    ret

%ifdef bios_disk_transport
%include "disk_reader.inc"
%else
; EAX=LBA, EDI=destination; EDI advances by 2048
cd_read_one:
    test edx, edx
    jnz .fail
    mov [cd_lba], eax
    bswap eax
    mov [cd_packet + 2], eax
    mov dx, cd_status
    call cd_wait_not_busy
    jc .fail
    mov dx, cd_base + 1
    xor al, al
    out dx, al
    mov dx, cd_base + 4
    xor al, al
    out dx, al
    inc dx
    mov al, 8
    out dx, al
    mov dx, cd_command
    mov al, 0xa0
    out dx, al
    mov dx, cd_status
    call cd_wait_drq
    jc .fail
    mov dx, cd_data
    mov esi, cd_packet
    mov ecx, 6
.send:
    lodsw
    out dx, ax
    loop .send
    mov dx, cd_status
    call cd_wait_drq
    jc .fail
    mov ecx, 1024
    mov dx, cd_data
    cld
    rep insw
    clc
    ret
.fail:
    stc
    ret

cd_wait_not_busy:
    xor ah, ah
    jmp cd_wait_status

cd_wait_drq:
    mov ah, 0x08

; PIT channel 2 provides elapsed boot time with interrupts masked. The
; status-read count is only a fallback if that timer cannot make progress.
; DX is the ATAPI status port. AH selects the condition and AL preserves
; the last ATAPI status on success.
cd_wait_status:
    push ebx
    in al, cd_pit_gate
    mov bl, al
    mov bh, cd_wait_windows
.start_window:
    mov al, bl
    and al, 0xfc            ; lower channel 2 gate and mute the speaker
    out cd_pit_gate, al
    mov al, 0xb0            ; channel 2, lo/hi reload, mode 0 one-shot
    out cd_pit_control, al
    xor al, al              ; reload zero represents 65536 ticks
    out cd_pit_channel_2, al
    out cd_pit_channel_2, al
    mov al, bl
    and al, 0xfd
    or al, 1
    out cd_pit_gate, al
    mov ecx, 0x100000
.poll:
    in al, dx
    test al, 0x80
    jnz .check_time
    test ah, ah
    jz .ok
    test al, 0x21
    jnz .fail
    test al, ah
    jnz .ok
.check_time:
    in al, cd_pit_gate
    test al, 0x20           ; channel 2 OUT goes high at terminal count
    jnz .window_elapsed
    loop .poll
    jmp .fail
.window_elapsed:
    dec bh
    jnz .start_window
.fail:
    stc
    jmp .restore_gate
.ok:
    clc
.restore_gate:
    push eax
    mov al, bl
    out cd_pit_gate, al
    pop eax
    pop ebx
    ret

%endif

cd_packet:
    db 0x28, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0
cd_error_message: dd read_error
cd_volume_sectors: dd 0
cd_name_length: dd 0
cd_missing: dd 0
cd_payload_size: dd 0
cd_payload_rounded: dd 0
cd_payload_address: dd 0
elf_count: dd 0
elf_entry_found: dd 0
range_offset: dq 0
range_remaining: dd 0
range_destination: dd 0
%ifdef bios_disk_transport
read_error: db "BOOT_ERROR: disk_read", 13, 10, 0
%else
read_error: db "BOOT_ERROR: iso_read", 13, 10, 0
%endif
directory_error: db "BOOT_ERROR: iso_directory", 13, 10, 0
kernel_size_error: db "BOOT_ERROR: iso_kernel_size", 13, 10, 0
kernel_elf_error: db "BOOT_ERROR: iso_kernel_elf", 13, 10, 0
payload_size_error: db "BOOT_ERROR: iso_payload_size", 13, 10, 0
payload_memory_error: db "BOOT_ERROR: iso_payload_memory", 13, 10, 0
extent_error: db "BOOT_ERROR: iso_extent", 13, 10, 0
cd_lba: dd 0
cd_root_lba: dd 0
cd_root_size: dd 0
cd_file_lba: dq 0
cd_file_size: dq 0
cd_file_sectors: dq 0
cd_dash_lba: dd 0
cd_dash_size: dd 0
cd_kernel_name:
    db 'KERNEL.ELF;1'
cd_dash_name:
    db 'DASH.ELF;1'
load_done_32:
    call acpi_normalize

    ; The linker reserves exactly enough leaf tables for the kernel span.
    mov edi, 0x1000
    xor eax, eax
    mov ecx, 0x5000 / 4
    rep stosd
    mov dword [0x1000], 0x2003
    mov dword [0x2000], 0x3003
    mov edi, page_table_base
    xor eax, eax
    mov ecx, (low_map_bytes / 0x200000) * 4096 / 4
    rep stosd
    mov edi, 0x3000
    mov eax, page_table_base | 3
    mov ecx, low_map_bytes / 0x200000
.link_leaf:
    stosd
    add edi, 4
    add eax, 4096
    loop .link_leaf
    mov edi, page_table_base
    xor ebx, ebx
.map_page:
    mov eax, ebx
    or eax, 3                  ; present + writable, supervisor only
    mov edx, 0x80000000        ; NX on data/default mappings
    test ebx, ebx
    jz .null_page
    cmp ebx, 0x8000
    jb .kernel_permissions
    cmp ebx, 0xc000
    jae .kernel_permissions
    and eax, ~2
    xor edx, edx              ; loader transition code is read-only executable
    jmp .store_page
.kernel_permissions:
    cmp ebx, kernel_load_address
    jb .store_page
    cmp ebx, kernel_rodata_start
    jae .rodata
    and eax, ~2
    xor edx, edx              ; kernel text RX
    jmp .store_page
.rodata:
    cmp ebx, kernel_data_start
    jae .store_page
    and eax, ~2               ; rodata R + NX
    jmp .store_page
.null_page:
    xor eax, eax
    xor edx, edx
.store_page:
    mov [edi], eax
    mov [edi + 4], edx
    add edi, 8
    add ebx, 4096
    cmp ebx, low_map_bytes
    jb .map_page
    mov eax, cr4
    or eax, 1 << 5            ; PAE
    mov cr4, eax
    mov eax, 0x1000
    mov cr3, eax
    mov ecx, 0xc0000080
    rdmsr
    or eax, (1 << 8) | (1 << 11) ; LME + NXE
    wrmsr
    mov eax, cr0
    or eax, (1 << 31) | (1 << 16) ; paging + supervisor write-protect
    mov cr0, eax
    jmp 0x18:long_mode_entry

bits 64
long_mode_entry:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov ss, ax
    xor eax, eax
    mov fs, ax
    mov gs, ax
    mov edi, boot_info_address
    mov esi, memory_map_address
    mov eax, kernel_load_address
    jmp rax                   ; kernel_entry in independently linked ELF
