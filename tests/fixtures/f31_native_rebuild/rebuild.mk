# SPDX-License-Identifier: LicenseRef-MITNC-1.0
CC := x86_64-elf-gcc
CXX := x86_64-elf-g++
SRC := /src
OUT ?= /out/a
WC_SOURCE ?= $(SRC)/wc.c
COMMON := -O2 -fno-omit-frame-pointer --sysroot=/sysroot
CFLAGS := $(COMMON) -std=gnu11 -fno-builtin
CXXFLAGS := $(COMMON) -std=gnu++20 -D_GNU_SOURCE=1 -I$(SRC)
LDFLAGS := -static --sysroot=/sysroot
OBJS := $(OUT)/main.o $(OUT)/xypm_recover.o $(OUT)/native_file_client.o $(OUT)/native_console.o $(OUT)/native_syscall.o

.PHONY: all wc xypm
all: wc xypm
wc: $(OUT)/wc
xypm: $(OUT)/xypm

$(OUT)/wc.o: $(WC_SOURCE)
	$(CC) $(CFLAGS) -c $< -o $@
$(OUT)/wc: $(OUT)/wc.o
	$(CC) $(LDFLAGS) -Wl,-Map,$(OUT)/wc.map $^ -o $@

$(OUT)/%.o: $(SRC)/%.cpp
	$(CXX) $(CXXFLAGS) -c $< -o $@
$(OUT)/xypm: $(OBJS)
	$(CXX) $(LDFLAGS) -Wl,-Map,$(OUT)/xypm.map $^ -o $@
