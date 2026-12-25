/* SPDX-License-Identifier: LicenseRef-MITNC-1.0 */
OUTPUT_FORMAT(elf64-littleaarch64)
OUTPUT_ARCH(aarch64)
ENTRY(kernel_entry)
PHDRS {
    text PT_LOAD FLAGS(5);
    rodata PT_LOAD FLAGS(4);
    data PT_LOAD FLAGS(6);
}
SECTIONS {
    . = 0x42000000;
    kernel_start = .;
    .text : { KEEP(*(.text.entry)) *(.text .text.*) } :text
    . = ALIGN(4096);
    rodata_start = .;
    .rodata : { *(.rodata .rodata.*) } :rodata
    . = ALIGN(4096);
    data_start = .;
    .data : { *(.data .data.*) } :data
    . = ALIGN(4096);
    .bss (NOLOAD) : {
        bss_start = .;
        *(.bss .bss.*) *(COMMON)
        . = ALIGN(4096);
        bss_end = .;
        /* This gap is deliberately absent from the EL1 translation tables. */
        . += 4096;
        kernel_stack_bottom = .;
        . += 16384;
        kernel_stack_top = .;
    } :data
    kernel_end = .;
    ASSERT(kernel_entry == kernel_start, "entry must start kernel text")
    ASSERT(kernel_end <= kernel_start + 0x200000, "kernel exceeds A0 bootstrap mapping")
    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
