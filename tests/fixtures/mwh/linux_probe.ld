/* SPDX-License-Identifier: LicenseRef-MITNC-1.0 */
ENTRY(_start)
PHDRS { text PT_LOAD FLAGS(5); data PT_LOAD FLAGS(6); stack PT_GNU_STACK FLAGS(6); }
SECTIONS {
 . = 0x40000000;
 .text : { *(.text*) *(.rodata*) } :text
 . = ALIGN(4096);
 .data : { *(.data*) *(.bss*) } :data
 /DISCARD/ : { *(.comment) *(.note*) }
}
