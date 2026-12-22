; SPDX-License-Identifier: LicenseRef-MITNC-1.0
; Canonicalize already translated 24-byte memory_region records before any
; kernel/module destination is admitted. DS=ES=0, real mode; preserves GPRs.
; Scratch 0x5000..0x55ff is dead before the ELF/display readers reuse low RAM.
; Non-usable types always outrank usable RAM. Equal/adjacent kinds coalesce;
; holes stay absent. Arithmetic and the 64-record output budget fail closed.
normalize_memory_map:
    pushad
    cld
    mov ecx, [boot_info_address + 16]
    test ecx, ecx
    jz .bad
    cmp ecx, 64
    ja .bad
    mov [.raw_count], ecx
    mov si, memory_map_address
    mov di, 0x5000
    imul cx, cx, 12
    rep movsw
    mov dword [.count], 0
    mov dword [.cursor], 0xffffffff
    mov dword [.cursor + 4], 0xffffffff
    mov esi, 0x5000
    mov ecx, [.raw_count]
.validate:
    cmp dword [esi + 20], 1
    jne .bad
    cmp dword [esi + 16], 1
    jb .bad
    cmp dword [esi + 16], 5
    ja .bad
    mov eax, [esi + 8]
    or eax, [esi + 12]
    jz .bad
    mov eax, [esi]
    mov edx, [esi + 4]
    add eax, [esi + 8]
    adc edx, [esi + 12]
    jc .bad
    mov eax, [esi]
    mov edx, [esi + 4]
    cmp edx, [.cursor + 4]
    ja .validated
    jb .first
    cmp eax, [.cursor]
    jae .validated
.first:
    mov [.cursor], eax
    mov [.cursor + 4], edx
.validated:
    add esi, 24
    dec ecx
    jnz .validate
.interval:
    mov dword [.next], 0xffffffff
    mov dword [.next + 4], 0xffffffff
    mov dword [.have_next], 0
    mov dword [.kind], 0
    mov esi, 0x5000
    mov ecx, [.raw_count]
.scan:
    mov eax, [esi]
    mov edx, [esi + 4]
    call .endpoint
    add eax, [esi + 8]
    adc edx, [esi + 12]
    call .endpoint
    ; This region owns cursor exactly when base <= cursor < end.
    cmp edx, [.cursor + 4]
    jb .scanned
    ja .end_after
    cmp eax, [.cursor]
    jbe .scanned
.end_after:
    mov eax, [esi + 4]
    cmp eax, [.cursor + 4]
    ja .scanned
    jb .covers
    mov eax, [esi]
    cmp eax, [.cursor]
    ja .scanned
.covers:
    mov eax, [esi + 16]
    cmp eax, [.kind]
    jbe .scanned
    mov [.kind], eax
.scanned:
    add esi, 24
    dec ecx
    jnz .scan
    cmp dword [.have_next], 0
    je .done
    cmp dword [.kind], 0
    je .advance
    mov eax, [.next]
    mov edx, [.next + 4]
    sub eax, [.cursor]
    sbb edx, [.cursor + 4]
    mov ebx, [.count]
    test ebx, ebx
    jz .append
    imul edi, ebx, 24
    add edi, memory_map_address - 24
    mov ebx, [.kind]
    cmp [edi + 16], ebx
    jne .append
    mov ebx, [edi]
    mov ebp, [edi + 4]
    add ebx, [edi + 8]
    adc ebp, [edi + 12]
    cmp ebp, [.cursor + 4]
    jne .append
    cmp ebx, [.cursor]
    jne .append
    add [edi + 8], eax
    adc [edi + 12], edx
    jmp .advance
.append:
    mov ebx, [.count]
    cmp ebx, 64
    jae .bad
    imul edi, ebx, 24
    add edi, memory_map_address
    mov [edi + 8], eax
    mov [edi + 12], edx
    mov eax, [.cursor]
    mov edx, [.cursor + 4]
    mov [edi], eax
    mov [edi + 4], edx
    mov eax, [.kind]
    mov [edi + 16], eax
    mov dword [edi + 20], 1
    inc dword [.count]
.advance:
    mov eax, [.next]
    mov edx, [.next + 4]
    mov [.cursor], eax
    mov [.cursor + 4], edx
    jmp .interval
.done:
    mov eax, [.count]
    test eax, eax
    jz .bad
    mov [boot_info_address + 16], eax
    popad
    clc
    ret
.bad:
    mov dword [boot_info_address + 16], 0
    mov dword [boot_info_address + 52], 0
    popad
    stc
    ret
.endpoint:
    cmp edx, [.cursor + 4]
    jb .ignored
    ja .after
    cmp eax, [.cursor]
    jbe .ignored
.after:
    cmp dword [.have_next], 0
    je .select
    cmp edx, [.next + 4]
    ja .ignored
    jb .select
    cmp eax, [.next]
    jae .ignored
.select:
    mov [.next], eax
    mov [.next + 4], edx
    mov dword [.have_next], 1
.ignored:
    ret
align 4
.raw_count dd 0
.count dd 0
.cursor dq 0
.next dq 0
.have_next dd 0
.kind dd 0
