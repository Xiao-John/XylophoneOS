/* SPDX-License-Identifier: LicenseRef-MITNC-1.0 */
OUTPUT_FORMAT(elf64-littleaarch64)
OUTPUT_ARCH(aarch64)
ENTRY(efi_main)
SECTIONS {
    . = 0x1000;
    .text : ALIGN(4096) { *(.text .text.*) }
    .rodata : ALIGN(4096) { *(.rodata .rodata.*) }
    .data : ALIGN(4096) { *(.data .data.*) *(.got .got.plt) }
    .bss : ALIGN(4096) { *(.bss .bss.*) *(COMMON) }
    /* Link metadata is read by elf_to_efi, not loaded as PE image sections. */
    .rela.dyn : { *(.rela.dyn) }
    .dynamic : { *(.dynamic) }
    .dynsym : { *(.dynsym) }
    .dynstr : { *(.dynstr) }
    .gnu.hash : { *(.gnu.hash) }
    .hash : { *(.hash) }
    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
