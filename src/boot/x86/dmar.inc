; SPDX-License-Identifier: LicenseRef-MITNC-1.0
; Called by the loader only after SDT extent and checksum validation.
; ESI = DMAR table, ECX = bounded table length. Clobbers general registers.
; boot_info v3 offset 160 is the normalized 16-byte DMA-remapping record.
; One segment-zero DRHD must cover every admitted root-bus requester, either
; INCLUDE_PCI_ALL or individually listed endpoints. No RMRR/bridge scopes.
bits 32
acpi_dmar_normalize:
    mov dword [boot_info_address + 160], 0
    mov dword [boot_info_address + 164], 0
    mov dword [boot_info_address + 168], 2
    mov dword [boot_info_address + 172], 0
    cmp ecx, 64
    jb .done
    cmp ecx, 2120                 ; header + unit + at most 256 endpoints/IOAPIC
    ja .done
    cmp word [esi + 48], 0          ; DRHD
    jne .done
    movzx eax, word [esi + 50]
    cmp eax, 16
    jb .done
    add eax, 48
    cmp eax, ecx                   ; one whole unit; no trailing RMRR/unit
    jne .done
    cmp byte [esi + 52], 1          ; include-all or explicit endpoint scopes
    ja .done
    cmp byte [esi + 53], 0
    jne .done
    cmp word [esi + 54], 0          ; segment zero
    jne .done
    cmp dword [esi + 60], 0         ; first MMIO profile is DMA32
    jne .done
    mov eax, [esi + 56]
    test eax, eax
    jz .done
    test eax, 4095
    jnz .done
    mov edi, acpi_dmar_scopes
    xor eax, eax
    mov edx, ecx
    mov ecx, 8
    rep stosd
    mov ecx, edx
    mov byte [acpi_dmar_ioapic], 0
    lea edi, [esi + ecx]
    lea ebp, [esi + 64]
.scope:
    cmp ebp, edi
    je .coverage
    lea eax, [ebp + 8]
    cmp eax, edi
    ja .done
    cmp byte [ebp + 1], 8          ; only one PCI path element
    jne .done
    cmp word [ebp + 2], 0
    jne .done
    cmp byte [ebp + 6], 31
    ja .done
    cmp byte [ebp + 7], 7
    ja .done
    cmp byte [ebp], 3              ; IOAPIC source, interrupt remapping unused
    je .ioapic
    cmp byte [ebp], 1              ; PCI endpoint, no bridge/subhierarchy scope
    jne .done
    cmp byte [esi + 52], 0         ; endpoint scopes are invalid with include-all
    jne .done
    cmp word [ebp + 4], 0          ; reserved enumeration ID and root bus zero
    jne .done
    movzx eax, byte [ebp + 6]
    shl eax, 3
    movzx edx, byte [ebp + 7]
    or eax, edx
    bts dword [acpi_dmar_scopes], eax
    jc .done                      ; duplicate endpoint is not normalized away
    jmp .next_scope
.ioapic:
    cmp byte [acpi_dmar_ioapic], 0
    jne .done
    mov byte [acpi_dmar_ioapic], 1
.next_scope:
    add ebp, 8
    jmp .scope
.coverage:
    cmp byte [esi + 52], 1
    je .normalized
    xor ebx, ebx                  ; enumerate all root-bus devfn identities
    xor ebp, ebp
.function:
    call acpi_dmar_pci_read
    cmp ax, 0xffff
    je .next_function
    inc ebp
    bt dword [acpi_dmar_scopes], ebx
    jnc .done                     ; no unremapped root requester may be admitted
.next_function:
    inc ebx
    cmp ebx, 256
    jb .function
    test ebp, ebp
    jz .done
.normalized:
    movzx edx, byte [esi + 36]      ; width minus one
    inc edx
    cmp edx, 32
    jb .done
    cmp edx, 64
    ja .done
    mov eax, [esi + 56]
    mov [boot_info_address + 160], eax
    mov [boot_info_address + 172], edx
    mov dword [boot_info_address + 168], 1
.done:
    ret

; EBX=root devfn, EAX=PCI vendor/device. This is firmware normalization only;
; the kernel independently rejects bridges and any non-root PCI functions
; before enabling translation or the allocator. No raw scope crosses the ABI.
acpi_dmar_pci_read:
    mov eax, ebx
    shl eax, 8
    or eax, 0x80000000
    mov dx, 0xcf8
    out dx, eax
    mov dx, 0xcfc
    in eax, dx
    ret

align 4
acpi_dmar_scopes: times 32 db 0
acpi_dmar_ioapic: db 0
