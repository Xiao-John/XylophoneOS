# SPDX-License-Identifier: LicenseRef-MITNC-1.0
# This build consumes the original user modules and generated resource profile.
# The guest builds its image writer, all kernel objects, loader and ISO.
SRC := /src
CFG := /native
OUT := /kernel
CC_FOR_MEDIA := x86_64-elf-gcc
CFLAGS_FOR_MEDIA := --sysroot=/sysroot -static -std=gnu11 -O2 -fno-builtin -Wall -Wextra -Werror
ASM := nasm
CXX := x86_64-elf-g++
LD := x86_64-elf-ld
STRIP := x86_64-elf-strip

ARCH := $(SRC)/kernel/arch/x86_64
BOOT := $(SRC)/boot/x86
NASM_FLAGS := -f elf64 -g -F dwarf -Wall -Werror
BOOT_FLAGS := -f bin -Wall -Wno-reloc-abs-word -Wno-reloc-abs-dword -Werror -I$(BOOT)/ -I$(OUT)/
include $(CFG)/units.mk

.PHONY: image_tool assembly link iso
image_tool:
	$(CC_FOR_MEDIA) $(CFLAGS_FOR_MEDIA) $(CFG)/boot_media.c -o $(OUT)/boot_media

assembly:
	$(ASM) $(NASM_FLAGS) -Wno-reloc-rel-dword $(ARCH)/entry.asm -o $(OUT)/entry.o
	$(ASM) $(NASM_FLAGS) -Wno-reloc-abs-qword -Wno-reloc-rel-dword $(ARCH)/interrupts.asm -o $(OUT)/interrupts.o
	$(ASM) $(NASM_FLAGS) $(ARCH)/ap_trampoline.asm -o $(OUT)/ap_trampoline.o

link:
	$(LD) -m elf_x86_64 -static --build-id=none --no-undefined --fatal-warnings -z noexecstack -z max-page-size=4096 -Map $(OUT)/kernel.map -T $(ARCH)/kernel.ld $(OBJECTS) -o $(OUT)/kernel.elf
	$(STRIP) --strip-debug -o $(OUT)/kernel_boot.elf $(OUT)/kernel.elf
	$(OUT)/boot_media layout $(OUT)/kernel_boot.elf $(OUT)/kernel_layout.inc

iso:
	$(ASM) $(BOOT_FLAGS) $(BOOT)/boot_sector_iso.asm -o $(OUT)/boot_sector_iso.bin
	$(ASM) $(BOOT_FLAGS) $(BOOT)/kernel_loader_iso_file.asm -o $(OUT)/kernel_loader_iso_file.bin
	$(OUT)/boot_media iso $(OUT)/kernel_boot.elf $(OUT)/boot_sector_iso.bin $(OUT)/kernel_loader_iso_file.bin $(OUT)/xos-install.iso
