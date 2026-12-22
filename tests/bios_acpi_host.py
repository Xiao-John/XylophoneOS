# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Run the production BIOS ACPI control flow with a 64-bit host stack adapter.

The BIOS EBDA pointer read and push/pop register widths are adapted. The parser reads
an mmap-backed BIOS search window and actual RSDP/XSDT/MADT/DMAR bytes. This is
not AP startup, a kernel link, or guest qualification.
"""
import argparse
import os
from pathlib import Path
import subprocess

root = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output-dir', type=Path, required=True)
    args = parser.parse_args()
    args.output_dir.mkdir(parents=True, exist_ok=True)
    production = (root / 'src/boot/x86/acpi.inc').read_text()
    assert production.count('word [0x40e]') == 1
    production = production.replace('word [0x40e]', 'word [host_ebda]')
    production = production.replace('bits 32', 'bits 64')
    for register in ('eax', 'ecx', 'esi'):
        production = production.replace('push ' + register, 'push r' + register[1:])
        production = production.replace('pop ' + register, 'pop r' + register[1:])
    # Flat BIOS memory is writable before paging. Separate the same parser's
    # trailing state bytes for a normal host ELF with no writable code segment.
    production = production.replace('acpi_stride: db 4', 'section .data\nacpi_stride: db 4')
    dmar_production = (root / 'src/boot/x86/dmar.inc').read_text().replace('bits 32', 'bits 64')
    # Replace only config-port reads with two present root functions. All scope
    # validation, bitmap coverage and rejection execute the production parser.
    port_reader = '''    mov eax, ebx
    shl eax, 8
    or eax, 0x80000000
    mov dx, 0xcf8
    out dx, eax
    mov dx, 0xcfc
    in eax, dx
    ret'''
    assert dmar_production.count(port_reader) == 1
    dmar_production = dmar_production.replace(port_reader, '''    mov eax, 0xffffffff
    test ebx, ebx
    jz .present
    cmp ebx, 48
    jne .done
.present:
    mov eax, 0x12348086
.done:
    ret''')
    dmar_production = dmar_production.replace('acpi_dmar_scopes: times', 'section .data\nacpi_dmar_scopes: times')
    harness = r'''
bits 64
default abs
%define boot_info_address info
%define memory_map_address regions
%macro pushad 0
    push rax
    push rcx
    push rdx
    push rbx
    push rbp
    push rsi
    push rdi
%endmacro
%macro popad 0
    pop rdi
    pop rsi
    pop rbp
    pop rbx
    pop rdx
    pop rcx
    pop rax
%endmacro
%macro check 3
    cmp %1, %2
    mov ebx, %3
    jne failed
%endmacro
section .text
global _start
_start:
    ; MAP_FIXED_NOREPLACE, anonymous private, at the documented BIOS window.
    mov eax, 9
    mov edi, 0xe0000
    mov esi, 0x20000
    mov edx, 3
    mov r10d, 0x100022
    mov r8, -1
    xor r9d, r9d
    syscall
    cmp eax, 0xe0000
    mov edi, 99
    jne exit64
    mov dword [info + 16], 1
    call fixture
    call acpi_normalize
    check dword [info + 8], 3, 1
    check dword [info + 12], 176, 1
    check dword [info + 120], 1, 1
    check dword [info + 124], 4, 1
    check dword [info + 148], 42, 1
    check dword [info + 160], 0xfed90000, 1
    check dword [info + 168], 1, 1
    check dword [info + 172], 48, 1

    mov dword [xsdt + 44], madt
    call root_checksum
    call acpi_normalize
    check dword [info + 120], 2, 2
    check dword [info + 124], 0, 2
    call fixture
    inc byte [madt + 9]
    call acpi_normalize
    check dword [info + 120], 2, 3
    check dword [info + 168], 1, 3
    call fixture
    mov dword [madt + 4], 84
    mov esi, madt
    mov ecx, 84
    call checksum
    call acpi_normalize
    check dword [info + 120], 2, 4
    call fixture
    inc dword [dmar + 56]
    mov esi, dmar
    mov ecx, 64
    call checksum
    call acpi_normalize
    check dword [info + 168], 2, 5
    check dword [info + 160], 0, 5
    call fixture
    mov dword [xsdt + 44], 0x90000000
    call root_checksum
    call acpi_normalize
    check dword [info + 120], 2, 6
    check dword [info + 168], 2, 6
    call fixture
    mov dword [0xe0000 + 28], 1
    call rsdp_checksum
    call acpi_normalize
    check dword [info + 120], 2, 7
    call fixture
    inc byte [0xe0000 + 8]
    call acpi_normalize
    check dword [info + 120], 2, 8
    check dword [info + 168], 2, 8
    mov dword [0xe0000], 0
    call acpi_normalize
    check dword [info + 120], 0, 9
    check dword [info + 168], 0, 9
    call fixture
    mov dword [dmar + 4], 88
    mov word [dmar + 50], 40
    mov byte [dmar + 52], 0
    mov esi, dmar
    mov ecx, 88
    call checksum
    call acpi_normalize
    check dword [info + 168], 1, 10
    check dword [info + 160], 0xfed90000, 10
    mov byte [dmar + 86], 7       ; device 6 is present but now uncovered
    mov esi, dmar
    mov ecx, 88
    call checksum
    call acpi_normalize
    check dword [info + 168], 2, 11
    check dword [info + 160], 0, 11
    mov byte [dmar + 86], 6
    mov byte [dmar + 64], 2       ; no bridge/subhierarchy interpretation
    mov esi, dmar
    mov ecx, 88
    call checksum
    call acpi_normalize
    check dword [info + 168], 2, 12
    mov byte [dmar + 64], 3
    mov byte [dmar + 52], 1       ; include-all cannot also list PCI endpoints
    mov esi, dmar
    mov ecx, 88
    call checksum
    call acpi_normalize
    check dword [info + 168], 2, 13
    xor ebx, ebx
failed:
    mov edi, ebx
exit64:
    test edi, edi
    jnz .exit
    mov eax, 1
    mov edi, 1
    mov esi, message
    mov edx, message_end - message
    syscall
    xor edi, edi
.exit:
    mov eax, 60
    syscall
bits 64
fixture:
    mov esi, rsdp
    mov edi, 0xe0000
    mov ecx, 36
    rep movsb
    mov dword [xsdt + 44], dmar
    mov dword [madt + 4], 76
    mov dword [dmar + 4], 64
    mov word [dmar + 50], 16
    mov byte [dmar + 52], 1
    mov dword [dmar + 56], 0xfed90000
    mov esi, madt
    mov ecx, 76
    call checksum
    mov esi, dmar
    mov ecx, 64
    call checksum
    call root_checksum
    jmp rsdp_checksum
root_checksum:
    mov esi, xsdt
    mov ecx, 52
    jmp checksum
checksum:
    mov byte [esi + 9], 0
    mov edi, esi
    xor eax, eax
.sum:
    add al, [edi]
    inc edi
    loop .sum
    neg al
    mov [esi + 9], al
    ret
rsdp_checksum:
    mov esi, 0xe0000
    mov byte [esi + 8], 0
    mov byte [esi + 32], 0
    xor eax, eax
    mov ecx, 20
.first:
    add al, [esi + ecx - 1]
    loop .first
    neg al
    mov [esi + 8], al
    xor eax, eax
    mov ecx, 36
.extended:
    add al, [esi + ecx - 1]
    loop .extended
    neg al
    mov [esi + 32], al
    ret
'''
    tail = r'''
section .data
align 4
host_ebda: dw 0
align 4
regions: dd tables, 0, tables_end - tables, 0
         dd 3, 1
tables:
xsdt:
    db 'XSDT'
    dd 52
    db 1, 0
    times 26 db 0
    dd madt, 0, dmar, 0
madt:
    db 'APIC'
    dd 76
    db 1, 0
    times 26 db 0
    dd 0xfee00000, 1
    db 0, 8, 0, 0
    dd 1
    db 0, 8, 1, 2
    dd 1
    db 0, 8, 2, 7
    dd 1
    db 0, 8, 3, 42
    dd 1
    db 0, 8, 4, 9
    dd 1
dmar:
    db 'DMAR'
    dd 64
    db 1, 0
    times 26 db 0
    db 47, 0
    times 10 db 0
    dw 0, 16
    db 1, 0
    dw 0
    dq 0xfed90000
    db 3, 8, 0, 0, 0, 255, 0, 0
    db 1, 8, 0, 0, 0, 0, 0, 0
    db 1, 8, 0, 0, 0, 0, 6, 0
tables_end:
rsdp:
    db 'RSD PTR ', 0
    db 'XOSTST', 2
    dd 0, 36
    dd xsdt, 0
    dd 0
message: db 'bios_acpi_host PASS 13 production-parser cases', 10
message_end:
section .bss
align 16
info: resb 176
section .note.GNU-stack noalloc noexec nowrite progbits
'''
    source = args.output_dir / 'bios_acpi_host.asm'
    source.write_text(harness + production + '\nsection .text\n' +
                      dmar_production + tail)
    obj = args.output_dir / 'bios_acpi_host.o'
    binary = args.output_dir / 'bios_acpi_host'
    # Fixed-address host ELF deliberately uses linker-resolved absolute
    # references, unlike the flat BIOS binary, which has no relocations.
    subprocess.run([os.environ.get('NASM', 'nasm'), '-f', 'elf64', '-Wall', '-Werror',
                    '-Wno-reloc-abs-dword', '-Wno-reloc-rel-dword',
                    str(source), '-o', str(obj)], check=True)
    subprocess.run(['ld', '-z', 'noexecstack', str(obj), '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True)


if __name__ == '__main__':
    main()
