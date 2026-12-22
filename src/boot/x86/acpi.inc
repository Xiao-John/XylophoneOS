; SPDX-License-Identifier: LicenseRef-MITNC-1.0
; BIOS-only ACPI discovery, called with flat 32-bit segments before paging.
; No firmware pointer or raw record crosses the normalized boot_info boundary.
; RSDT/XSDT tables above 4 GiB and x2APIC-only/more-than-four-CPU profiles are
; reported unsupported. Every table read has a bounded E820 extent/checksum.
bits 32
%define boot_cpus_address (boot_info_address + 112)
%define boot_dma_address (boot_info_address + 160)

acpi_normalize:
    mov edi, boot_cpus_address
    xor eax, eax
    mov ecx, 64 / 4
    rep stosd
    mov dword [boot_info_address + 8], 3
    mov dword [boot_info_address + 12], 176
    mov dword [boot_cpus_address], 1
    mov dword [boot_cpus_address + 4], 48
    mov byte [acpi_seen_madt], 0
    mov byte [acpi_seen_dmar], 0
    mov byte [acpi_bad_rsdp], 0
    ; ACPI BIOS search order: first KiB of EBDA, then E0000..FFFFF.
    movzx esi, word [0x40e]
    shl esi, 4
    cmp esi, 0x80000
    jb .rom
    cmp esi, 0x9fc00
    ja .rom
    lea edi, [esi + 1024]
    call acpi_find_rsdp
    jnc .found
.rom:
    mov esi, 0xe0000
    mov edi, 0x100000
    call acpi_find_rsdp
    jnc .found
    cmp byte [acpi_bad_rsdp], 0
    jne .bad
    jmp .done
.found:
    mov byte [acpi_stride], 4
    mov ebx, [esi + 16]
    cmp byte [esi + 15], 2
    jb .root
    mov ecx, [esi + 20]
    cmp ecx, 36
    jb .bad
    cmp ecx, 4096
    ja .bad
    mov eax, esi
    add eax, ecx
    jc .bad
    cmp eax, edi
    ja .bad
    call acpi_checksum
    jc .bad
    cmp dword [esi + 28], 0
    jne .bad
    mov eax, [esi + 24]
    test eax, eax
    jz .root
    mov ebx, eax
    mov byte [acpi_stride], 8
.root:
    mov esi, ebx
    call acpi_sdt_valid
    jc .bad
    mov eax, 0x54445352       ; RSDT
    cmp byte [acpi_stride], 8
    jne .root_signature
    mov eax, 0x54445358       ; XSDT
.root_signature:
    cmp [esi], eax
    jne .bad
    sub ecx, 36
    movzx ebx, byte [acpi_stride]
    mov eax, ecx
    xor edx, edx
    div ebx
    test edx, edx
    jnz .bad
    cmp eax, 256
    ja .bad
    mov [acpi_entries], eax
    add esi, 36
    mov [acpi_cursor], esi
.next:
    cmp dword [acpi_entries], 0
    je .done
    dec dword [acpi_entries]
    mov edi, [acpi_cursor]
    movzx eax, byte [acpi_stride]
    add [acpi_cursor], eax
    cmp eax, 8
    jne .entry
    cmp dword [edi + 4], 0
    jne .bad
.entry:
    mov esi, [edi]
    mov eax, esi
    mov ecx, 36
    call acpi_range
    jc .bad
    mov ebx, [esi]
    call acpi_sdt_valid
    jc .invalid_table
    cmp ebx, 0x43495041       ; APIC
    je .madt
    cmp ebx, 0x52414d44       ; DMAR
    jne .next
    cmp byte [acpi_seen_dmar], 0
    jne .bad_dmar
    mov byte [acpi_seen_dmar], 1
    pushad
    call acpi_dmar_normalize
    popad
    jmp .next
.madt:
    cmp byte [acpi_seen_madt], 0
    jne .bad_madt
    mov byte [acpi_seen_madt], 1
    pushad
    call acpi_madt_normalize
    popad
    jmp .next
.invalid_table:
    cmp ebx, 0x43495041
    je .bad_madt
    cmp ebx, 0x52414d44
    je .bad_dmar
    jmp .next
.bad_madt:
    call acpi_madt_unsupported
    mov byte [acpi_seen_madt], 1
    jmp .next
.bad_dmar:
    mov dword [boot_dma_address], 0
    mov dword [boot_dma_address + 4], 0
    mov dword [boot_dma_address + 8], 2
    mov dword [boot_dma_address + 12], 0
    mov byte [acpi_seen_dmar], 1
    jmp .next
.bad:
    call acpi_madt_unsupported
    mov dword [boot_dma_address], 0
    mov dword [boot_dma_address + 4], 0
    mov dword [boot_dma_address + 8], 2
    mov dword [boot_dma_address + 12], 0
.done:
    ret

; ESI..EDI is the fixed BIOS search area; found ESI stays at the RSDP.
acpi_find_rsdp:
    lea eax, [esi + 20]
    cmp eax, edi
    ja .absent
    cmp dword [esi], 0x20445352
    jne .next
    cmp dword [esi + 4], 0x20525450
    jne .next
    mov ecx, 20
    call acpi_checksum
    jnc .found
    mov byte [acpi_bad_rsdp], 1
.next:
    add esi, 16
    jmp acpi_find_rsdp
.absent:
    stc
    ret
.found:
    clc
    ret

; EAX address, ECX size. Only firmware-reported non-bad physical extents;
; firmware is the boot trust root, but malformed pointers cannot wrap or span
; an unreported hardware hole. The BIOS search window itself is also readable.
acpi_range:
    pushad
    test ecx, ecx
    jz .bad
    cmp eax, 0x1000
    jb .bad
    mov edx, eax
    add edx, ecx
    jc .bad
    cmp eax, 0xe0000
    jb .map
    cmp edx, 0x100000
    jbe .ok
.map:
    mov edi, memory_map_address
    mov ebx, [boot_info_address + 16]
.region:
    cmp dword [edi + 4], 0
    jne .next
    cmp dword [edi + 16], 5
    je .next
    cmp eax, [edi]
    jb .next
    mov ebp, [edi]
    mov esi, [edi + 4]
    add ebp, [edi + 8]
    adc esi, [edi + 12]
    jc .bad
    test esi, esi
    jnz .ok
    cmp edx, ebp
    jbe .ok
.next:
    add edi, 24
    dec ebx
    jnz .region
.bad:
    popad
    stc
    ret
.ok:
    popad
    clc
    ret

; Preserve registers; CF is clear iff the bounded bytes sum to zero.
acpi_checksum:
    push eax
    push ecx
    push esi
    xor eax, eax
.byte:
    add al, [esi]
    inc esi
    dec ecx
    jnz .byte
    test al, al
    pop esi
    pop ecx
    pop eax
    jnz .bad
    clc
    ret
.bad:
    stc
    ret

; ESI input; ECX validated length output; EBX is preserved for signature.
acpi_sdt_valid:
    mov eax, esi
    mov ecx, 36
    call acpi_range
    jc .bad
    mov ecx, [esi + 4]
    cmp ecx, 36
    jb .bad
    cmp ecx, 65536
    ja .bad
    call acpi_range
    jc .bad
    jmp acpi_checksum
.bad:
    stc
    ret

acpi_madt_normalize:
    cmp ecx, 44
    jb acpi_madt_unsupported
    mov eax, [esi + 36]
    test eax, eax
    jz acpi_madt_unsupported
    test eax, 4095
    jnz acpi_madt_unsupported
    ; The initial profile preserves legacy IRQ routing through BSP virtual wire.
    cmp dword [esi + 40], 1
    jne acpi_madt_unsupported
    mov [boot_cpus_address + 16], eax
    lea edi, [esi + ecx]
    add esi, 44
    xor ebp, ebp             ; LAPIC-address override count
.next:
    cmp esi, edi
    je .done
    lea eax, [esi + 2]
    cmp eax, edi
    ja acpi_madt_unsupported
    movzx ecx, byte [esi + 1]
    cmp ecx, 2
    jb acpi_madt_unsupported
    lea eax, [esi + ecx]
    cmp eax, edi
    ja acpi_madt_unsupported
    cmp byte [esi], 0
    je .cpu
    cmp byte [esi], 5
    je .override
    cmp byte [esi], 9
    je .x2apic
.advance:
    add esi, ecx
    jmp .next
.cpu:
    cmp ecx, 8
    jne acpi_madt_unsupported
    test dword [esi + 4], 1
    jz .advance
    test dword [esi + 4], ~3
    jnz acpi_madt_unsupported
    movzx edx, byte [esi + 3]
    mov ebx, [boot_cpus_address + 12]
    cmp ebx, 4
    jae acpi_madt_unsupported
    xor eax, eax
.unique:
    cmp eax, ebx
    je .append
    cmp edx, [boot_cpus_address + 24 + eax * 4]
    je acpi_madt_unsupported
    inc eax
    jmp .unique
.append:
    mov [boot_cpus_address + 24 + ebx * 4], edx
    inc dword [boot_cpus_address + 12]
    jmp .advance
.override:
    cmp ecx, 12
    jne acpi_madt_unsupported
    inc ebp
    cmp ebp, 1
    jne acpi_madt_unsupported
    cmp word [esi + 2], 0
    jne acpi_madt_unsupported
    cmp dword [esi + 8], 0
    jne acpi_madt_unsupported
    mov eax, [esi + 4]
    test eax, eax
    jz acpi_madt_unsupported
    test eax, 4095
    jnz acpi_madt_unsupported
    mov [boot_cpus_address + 16], eax
    jmp .advance
.x2apic:
    cmp ecx, 16
    jne acpi_madt_unsupported
    test dword [esi + 8], 1
    jnz acpi_madt_unsupported
    jmp .advance
.done:
    cmp dword [boot_cpus_address + 12], 0
    je acpi_madt_unsupported
    mov dword [boot_cpus_address + 8], 1
    ret
acpi_madt_unsupported:
    mov edi, boot_cpus_address + 8
    xor eax, eax
    mov ecx, 40 / 4
    rep stosd
    mov dword [boot_cpus_address + 8], 2
    ret

acpi_stride: db 4
acpi_seen_madt: db 0
acpi_seen_dmar: db 0
acpi_bad_rsdp: db 0
align 4
acpi_cursor: dd 0
acpi_entries: dd 0
