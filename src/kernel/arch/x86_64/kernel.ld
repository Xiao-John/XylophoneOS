/* SPDX-License-Identifier: MIT AND LicenseRef-MITNC-1.0 */
/* Historical MIT content and prior Apache-2.0 grants are retained. */
OUTPUT_FORMAT(elf64-x86-64)
OUTPUT_ARCH(i386:x86-64)
ENTRY(kernel_entry)
PHDRS {
    text PT_LOAD FLAGS(5);
    rodata PT_LOAD FLAGS(4);
    data PT_LOAD FLAGS(6);
}
SECTIONS {
    . = 0x100000;
    kernel_start = .;
    .text : { KEEP(*(.text.entry)) *(.text .text.*) } :text
    . = ALIGN(4096);
    rodata_start = .;
    .rodata : { *(.rodata .rodata.*) } :rodata
    . = ALIGN(4096);
    data_start = .;
    .data : { *(.data .data.*) } :data
    /* The entry path clears BSS but never walks C++ startup tables. */
    .runtime_callbacks : {
        KEEP(*(.ctors .ctors.* .dtors .dtors.*))
        KEEP(*(.preinit_array .preinit_array.* .init_array .init_array.* .fini_array .fini_array.*))
    } :data
    ASSERT(SIZEOF(.runtime_callbacks) == 0, "unsupported kernel runtime callbacks")
    kernel_file_end = .;
    . = ALIGN(4096);
    .bss (NOLOAD) : {
        bss_start = .;
        *(.bss .bss.*) *(COMMON)
        . = ALIGN(16);
        kernel_stack_bottom = .;
        . += 16384;
        kernel_stack_top = .;
        bss_end = .;
    } :data
    . = ALIGN(4096);
    /* Bootstrap leaf tables are reserved from actual image size, including
       their own pages. They are outside the entry-time BSS clear. */
    kernel_bootstrap_tables = .;
    .bootstrap_tables (NOLOAD) : {
        . += ((kernel_bootstrap_tables + 0x1fffff) / 0x200000 + 1) * 4096;
    } :data
    . = ALIGN(4096);
    kernel_end = .;
    ASSERT(kernel_entry == kernel_start, "entry must start kernel text")
    ASSERT(kernel_end < 0x40000000, "kernel overlaps compatibility user address range")
    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
