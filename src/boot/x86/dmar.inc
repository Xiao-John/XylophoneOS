; SPDX-License-Identifier: Apache-2.0
; Called by the loader only after SDT extent and checksum validation.
; ESI = DMAR table, ECX = bounded table length. Clobbers general registers.
; boot_info v3 offset 160 is the normalized 16-byte DMA-remapping record.
; This first profile accepts one segment-zero INCLUDE_PCI_ALL DRHD and no
; device scopes/reserved-memory exceptions. Unsupported input is not absence.
bits 32
acpi_dmar_normalize:
    mov dword [boot_info_address + 160], 0
    mov dword [boot_info_address + 164], 0
    mov dword [boot_info_address + 168], 2
    mov dword [boot_info_address + 172], 0
    cmp ecx, 64
    jne .done
    cmp word [esi + 48], 0          ; DRHD
    jne .done
    cmp word [esi + 50], 16         ; no scopes or trailing structures
    jne .done
    cmp byte [esi + 52], 1          ; INCLUDE_PCI_ALL only
    jne .done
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
    movzx edx, byte [esi + 36]      ; width minus one
    inc edx
    cmp edx, 32
    jb .done
    cmp edx, 64
    ja .done
    mov [boot_info_address + 160], eax
    mov [boot_info_address + 172], edx
    mov dword [boot_info_address + 168], 1
.done:
    ret
