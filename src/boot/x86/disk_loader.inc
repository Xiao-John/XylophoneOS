; SPDX-License-Identifier: LicenseRef-MITNC-1.0
; Versioned XOSBOOT1 source header at disk byte 512. All source offsets and
; container byte counts are u64; this compatibility kernel still loads below
; 1 GiB and its optional RAM module below 4 GiB.
load_kernel32:
    xor eax, eax
    xor edx, edx
    mov edi, 0x2000
    call cd_read_one
    jc .fail
    mov dword [cd_error_message], disk_header_error
    cmp dword [0x2200], 0x42534f58
    jne .fail
    cmp dword [0x2204], 0x31544f4f
    jne .fail
    mov eax, [0x2208]
    cmp eax, 1
    je .version_ok
    cmp eax, 2
    jne .fail
.version_ok:
    mov [disk_source_version], eax
    cmp dword [0x220c], 512
    jne .fail
    mov esi, 0x2200
    mov ecx, 128
    xor eax, eax
.checksum:
    add eax, [esi]
    add esi, 4
    loop .checksum
    test eax, eax
    jnz .fail
    cmp dword [0x227c], 0
    jne .fail
    mov esi, 0x2280
    mov ecx, (512 - 128) / 4
    cmp dword [0x2238], 0
    je .reserved
    cmp dword [0x2238], 1
    jne .fail
    cmp dword [disk_source_version], 2
    jne .fail
    cmp dword [0x2228], 0
    jne .fail
    cmp dword [0x222c], 0
    jne .fail
    cmp dword [0x2230], 128
    jne .fail
    cmp dword [0x2234], 0
    jne .fail
    mov edi, disk_boot_reference
    mov ecx, 128 / 4
    rep movsd
    mov ecx, (512 - 256) / 4
    mov dword [disk_file_reference], 1
.reserved:
    cmp dword [esi], 0
    jne .fail
    add esi, 4
    loop .reserved
    ; The header names the exact independently linked kernel layout. It cannot
    ; widen the loader's compiled compatibility profile or overlap its stages.
%assign disk_field 64
%rep 5
%if disk_field = 64
%define disk_expected kernel_load_address
%elif disk_field = 72
%define disk_expected kernel_memory_end
%elif disk_field = 80
%define disk_expected kernel_rodata_start
%elif disk_field = 88
%define disk_expected kernel_data_start
%else
%define disk_expected kernel_bootstrap_tables
%endif
    cmp dword [0x2200 + disk_field], disk_expected
    jne .fail
    cmp dword [0x2204 + disk_field], 0
    jne .fail
%assign disk_field disk_field + 8
%endrep
    cmp dword [0x2268], 0
    jne .fail
    cmp dword [0x226c], 0
    jne .fail
    cmp dword [0x2270], 0
    jne .fail
    cmp dword [0x2274], 0
    jne .fail
    cmp dword [0x223c], 0
    jne .fail
    mov eax, [0x2210]
    mov edx, [0x2214]
    test eax, 2047
    jnz .fail
    mov ecx, eax
    or ecx, edx
    jz .fail
    shrd eax, edx, 9
    shr edx, 9
    cmp edx, [0x5714]
    ja .fail
    jb .capacity_ok
    cmp eax, [0x5710]
    ja .fail
.capacity_ok:
    mov eax, [0x2210]
    mov edx, [0x2214]
    shrd eax, edx, 11
    shr edx, 11
    mov [disk_blocks], eax
    mov [disk_blocks + 4], edx
    mov esi, 0x2218
    call disk_select_extent
    jc .fail
    mov eax, [cd_file_size]
    cmp eax, (kernel_elf_bytes & 0xffffffff)
    jne .fail
    cmp dword [cd_file_size + 4], (kernel_elf_bytes >> 32)
    jne .fail
    ; Save the source extents before read_range reuses the low header buffer.
    mov eax, [0x2228]
    mov edx, [0x222c]
    mov [disk_payload_offset], eax
    mov [disk_payload_offset + 4], edx
    mov eax, [0x2230]
    mov edx, [0x2234]
    mov [disk_payload_bytes], eax
    mov [disk_payload_bytes + 4], edx
    ; Validate the optional extent and source non-overlap before writing RAM.
    mov eax, [cd_file_lba]
    mov edx, [cd_file_lba + 4]
    add eax, [cd_file_sectors]
    adc edx, [cd_file_sectors + 4]
    mov [disk_kernel_end], eax
    mov [disk_kernel_end + 4], edx
    cmp dword [disk_file_reference], 0
    jne .extents_ok
    cmp dword [disk_payload_bytes + 4], 0
    jne .fail
    cmp dword [disk_payload_bytes], 0
    je .no_payload_extent
    push dword [cd_file_lba]
    push dword [cd_file_lba + 4]
    push dword [cd_file_size]
    push dword [cd_file_size + 4]
    push dword [cd_file_sectors]
    push dword [cd_file_sectors + 4]
    mov esi, disk_payload_offset
    call disk_select_extent
    jc .restore_failed
    mov eax, [cd_file_lba + 4]
    cmp eax, [disk_kernel_end + 4]
    jb .restore_failed
    ja .payload_after
    mov eax, [cd_file_lba]
    cmp eax, [disk_kernel_end]
    jb .restore_failed
.payload_after:
    pop dword [cd_file_sectors + 4]
    pop dword [cd_file_sectors]
    pop dword [cd_file_size + 4]
    pop dword [cd_file_size]
    pop dword [cd_file_lba + 4]
    pop dword [cd_file_lba]
    jmp .extents_ok
.restore_failed:
    add esp, 24
    jmp .fail
.no_payload_extent:
    mov eax, [disk_payload_offset]
    or eax, [disk_payload_offset + 4]
    jnz .fail
.extents_ok:
    mov eax, kernel_load_address
    mov edx, kernel_memory_end
    call check_ram
    jc .fail
    call load_elf
    jc .fail
    cmp dword [disk_payload_bytes], 0
    je .done
    cmp dword [disk_file_reference], 0
    jne .copy_reference
    mov esi, disk_payload_offset
    call disk_select_extent
    jc .fail
    mov eax, [cd_file_size]
    mov [cd_payload_size], eax
    add eax, 2047
    jc .fail
    and eax, ~2047
    mov [cd_payload_rounded], eax
    mov dword [cd_error_message], payload_memory_error
    call allocate_payload
    jc .fail
    mov edi, [cd_payload_address]
    call read_file
    jc .fail
    jmp .publish_payload
.copy_reference:
    mov dword [cd_payload_rounded], 2048
    mov dword [cd_payload_size], 128
    mov dword [cd_error_message], payload_memory_error
    call allocate_payload
    jc .fail
    mov edi, [cd_payload_address]
    mov esi, disk_boot_reference
    mov ecx, 128 / 4
    rep movsd
.publish_payload:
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
.done:
    clc
    ret
.fail:
    stc
    ret

; ESI -> offset:u64, length:u64. Select only after checking complete bounds.
disk_select_extent:
    mov ecx, [esi + 8]
    mov ebx, [esi + 12]
    mov eax, ecx
    or eax, ebx
    jz .bad
    mov eax, [esi]
    mov edx, [esi + 4]
    test eax, 2047
    jnz .bad
    test edx, edx
    jnz .above_stages
    cmp eax, 0x4800
    jb .bad
.above_stages:
    mov [cd_file_size], ecx
    mov [cd_file_size + 4], ebx
    add ecx, 2047
    adc ebx, 0
    jc .bad
    shrd ecx, ebx, 11
    shr ebx, 11
    mov [cd_file_sectors], ecx
    mov [cd_file_sectors + 4], ebx
    shrd eax, edx, 11
    shr edx, 11
    mov [cd_file_lba], eax
    mov [cd_file_lba + 4], edx
    add eax, ecx
    adc edx, ebx
    jc .bad
    cmp edx, [disk_blocks + 4]
    ja .bad
    jb .done
    cmp eax, [disk_blocks]
    ja .bad
.done:
    clc
    ret
.bad:
    stc
    ret
align 4
disk_source_version dd 0
disk_file_reference dd 0
disk_boot_reference times 128 db 0
disk_blocks dq 0
disk_payload_offset dq 0
disk_payload_bytes dq 0
disk_kernel_end dq 0
disk_header_error: db "BOOT_ERROR: disk_header", 13, 10, 0
