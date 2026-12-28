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
    kernel_bias = 0xffff000000000000;
    . = kernel_bias + (DEFINED(apple_vz) ? 0x72000000 : 0x42000000);
    kernel_start = .;
    .text : AT(ADDR(.text) - kernel_bias) { KEEP(*(.text.entry)) *(.text .text.*) } :text
    . = ALIGN(4096);
    rodata_start = .;
    .rodata : AT(ADDR(.rodata) - kernel_bias) { *(.rodata .rodata.*) } :rodata
    . = ALIGN(4096);
    data_start = .;
    .data : AT(ADDR(.data) - kernel_bias) { *(.data .data.*) } :data
    . = ALIGN(4096);
    .bss (NOLOAD) : AT(ADDR(.bss) - kernel_bias) {
        bss_start = .;
        *(.bss .bss.*) *(COMMON)
        . = ALIGN(4096);
        bss_end = .;
        /* This gap is deliberately absent from the EL1 translation tables. */
        /* Fifteen secondary stacks with their own unmapped guard pages. */
        . += 15 * 20480 + 4096;
        kernel_stack_bottom = .;
        . += 16384;
        kernel_stack_top = .;
    } :data
    kernel_end = .;
    ASSERT(kernel_entry == kernel_start, "entry must start kernel text")
    ASSERT(kernel_end <= kernel_start + 0x2000000, "kernel exceeds platform load window")
    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
