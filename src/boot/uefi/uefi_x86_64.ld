/* SPDX-License-Identifier: LicenseRef-MITNC-1.0 */
OUTPUT_FORMAT(elf64-x86-64)
OUTPUT_ARCH(i386:x86-64)
ENTRY(efi_main)

PHDRS {
    text PT_LOAD FLAGS(5);
    rodata PT_LOAD FLAGS(4);
    data PT_LOAD FLAGS(6);
    dynamic PT_DYNAMIC FLAGS(6);
}

SECTIONS {
    . = 0x1000;
    .text : ALIGN(4096) {
        *(.text .text.*)
    } :text
    .rodata : ALIGN(4096) {
        *(.rodata .rodata.*)
    } :rodata
    .data : ALIGN(4096) {
        *(.data .data.*)
        *(.got .got.plt)
    } :data
    .bss : ALIGN(4096) {
        *(.bss .bss.*)
        *(COMMON)
    } :data
    .rela.dyn : ALIGN(4096) {
        *(.rela.dyn)
        *(.rela.text .rela.rodata .rela.data)
    } :rodata
    .dynamic : { *(.dynamic) } :data :dynamic
    .dynsym : { *(.dynsym) } :rodata
    .dynstr : { *(.dynstr) } :rodata
    .hash : { *(.hash) *(.gnu.hash) } :rodata
    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
