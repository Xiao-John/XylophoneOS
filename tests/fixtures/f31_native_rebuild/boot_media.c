/* SPDX-License-Identifier: LicenseRef-MITNC-1.0 */
/* A native builder for the single KERNEL.ELF BIOS profile. The ordinary
   independent make_iso.py and host ELF tools check the complete result. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum {
    block_size = 2048, boot_lba = 26, loader_slot = 16384,
    boot_bytes = 1024 + loader_slot,
    root_lba = boot_lba + (boot_bytes + block_size - 1) / block_size,
    path_lba = root_lba + 1, kernel_lba = path_lba + 2,
    kernel_limit = 32 * 1024 * 1024,
    kernel_address = 0x100000, address_limit = 0x40000000
};

static const char *pending_output;
static FILE *pending_file;

static void fail(const char *message) {
    if (pending_file)
        (void)fclose(pending_file);
    if (pending_output && unlink(pending_output))
        fprintf(stderr, "boot-media: cannot remove incomplete output\n");
    fprintf(stderr, "boot-media: %s\n", message);
    exit(1);
}

static uint32_t read_file(const char *name, uint8_t *data, uint32_t limit) {
    FILE *file = fopen(name, "rb");
    if (!file)
        fail("cannot open input");
    size_t size = fread(data, 1, limit, file);
    int invalid = !size || fgetc(file) != EOF || ferror(file);
    if (fclose(file) || invalid)
        fail("input is empty, unreadable or too large");
    return (uint32_t)size;
}

static FILE *start_output(const char *name) {
    FILE *file = fopen(name, "wbx");
    if (!file)
        fail("cannot create a fresh output");
    pending_output = name;
    pending_file = file;
    return file;
}

static void finish_output(FILE *file) {
    pending_file = NULL;
    if (fclose(file))
        fail("closing output failed");
    pending_output = NULL;
}

static uint32_t little16(const uint8_t *data) {
    return (uint32_t)data[0] | ((uint32_t)data[1] << 8);
}

static uint32_t little32(const uint8_t *data) {
    return little16(data) | (little16(data + 2) << 16);
}

/* Every offset, size and physical address in this BIOS profile fits in u32. */
static uint32_t narrow64(const uint8_t *data) {
    if (little32(data + 4))
        fail("ELF field exceeds the BIOS profile");
    return little32(data);
}

static void bounded_table(uint32_t start, uint32_t bytes, uint32_t size) {
    if (start > size || bytes > size - start)
        fail("ELF table is outside the file");
}

struct layout {
    uint32_t rodata, data, tables, end, file_bytes;
};

static struct layout inspect(const uint8_t *data, uint32_t size) {
    static const uint32_t permissions[] = { 5, 4, 6 };
    if (size < 64 || memcmp(data, "\177ELF\2\1\1", 7) || little16(data + 16) != 2 ||
        little16(data + 18) != 62 || little32(data + 20) != 1 ||
        narrow64(data + 24) != kernel_address || little16(data + 52) != 64 ||
        little16(data + 54) != 56 || little16(data + 56) != 3 ||
        little16(data + 58) != 64)
        fail("expected a three-segment x86-64 kernel");
    const uint32_t phoff = narrow64(data + 32);
    bounded_table(phoff, 3 * 56, size);
    struct layout layout = {0};
    uint32_t previous_end = kernel_address, previous_offset = phoff + 3 * 56;
    for (unsigned i = 0; i < 3; ++i) {
        const uint8_t *ph = data + phoff + i * 56;
        const uint32_t offset = narrow64(ph + 8), address = narrow64(ph + 16);
        const uint32_t file_bytes = narrow64(ph + 32), memory_bytes = narrow64(ph + 40);
        bounded_table(offset, file_bytes, size);
        if (little32(ph) != 1 || little32(ph + 4) != permissions[i] ||
            narrow64(ph + 24) != address || narrow64(ph + 48) != 4096 ||
            offset % 4096 || address % 4096 || offset < previous_offset ||
            address < previous_end || (!i && address != kernel_address) ||
            !file_bytes || file_bytes > memory_bytes || address >= address_limit ||
            memory_bytes >= address_limit - address)
            fail("unexpected kernel load segment");
        previous_end = address + memory_bytes;
        previous_offset = offset + file_bytes;
        if (i == 1)
            layout.rodata = address;
        if (i == 2) {
            layout.data = address;
            layout.file_bytes = address + file_bytes - kernel_address;
            layout.end = previous_end;
        }
    }
    const uint32_t shoff = narrow64(data + 40), count = little16(data + 60);
    const uint32_t names_index = little16(data + 62);
    if (!names_index || names_index >= count)
        fail("invalid section names index");
    bounded_table(shoff, count * 64, size);
    const uint8_t *strings = data + shoff + names_index * 64;
    const uint32_t names = narrow64(strings + 24), bytes = narrow64(strings + 32);
    if (little32(strings + 4) != 3)
        fail("missing section names");
    bounded_table(names, bytes, size);
    for (unsigned i = 1; i < count; ++i) {
        const uint8_t *sh = data + shoff + i * 64;
        const uint32_t name = little32(sh);
        if (name >= bytes || !memchr(data + names + name, 0, bytes - name))
            fail("invalid section name");
        const char *label = (const char *)(data + names + name);
        if (!strcmp(label, ".bootstrap_tables")) {
            const uint32_t start = narrow64(sh + 16);
            if (layout.tables || little32(sh + 4) != 8 || narrow64(sh + 8) != 3 ||
                start % 4096 || start < kernel_address + layout.file_bytes ||
                start >= layout.end || narrow64(sh + 32) != layout.end - start ||
                layout.end - start != (((start + 0x1fffff) >> 21) + 1) * 4096)
                fail("invalid bootstrap table reservation");
            layout.tables = start;
        }
    }
    if (!layout.tables)
        fail("missing bootstrap table reservation");
    return layout;
}

static void write_layout(const char *name, struct layout layout, uint32_t size) {
    FILE *file = start_output(name);
    if (fprintf(file,
                "%%define kernel_load_address %u\n"
                "%%define kernel_memory_end %u\n"
                "%%define kernel_rodata_start %u\n"
                "%%define kernel_data_start %u\n"
                "%%define kernel_bootstrap_tables %u\n"
                "%%define kernel_elf_bytes %u\n"
                "%%define kernel_file_bytes %u\n"
                "%%define kernel_disk_sectors %u\n"
                "%%define iso_file_max_bytes 4294965248\n",
                (unsigned)kernel_address, layout.end, layout.rodata, layout.data, layout.tables,
                size, layout.file_bytes, (layout.file_bytes + 511) / 512) < 0)
        fail("layout output failed");
    finish_output(file);
    printf("boot-media: layout kernel=%u end=%u\n", size, layout.end);
}

static void le16(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void le32(uint8_t *p, uint32_t v) {
    le16(p, v);
    le16(p + 2, v >> 16);
}

static void be16(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static void be32(uint8_t *p, uint32_t v) {
    be16(p, v >> 16);
    be16(p + 2, v);
}

static void both16(uint8_t *p, uint32_t v) {
    le16(p, v);
    be16(p + 2, v);
}

static void both32(uint8_t *p, uint32_t v) {
    le32(p, v);
    be32(p + 4, v);
}

static uint8_t *record(uint8_t *p, uint32_t lba, uint32_t size, uint8_t flags,
                       const char *name, uint8_t length) {
    p[0] = (uint8_t)(33 + length + (length % 2 == 0));
    both32(p + 2, lba);
    both32(p + 10, size);
    p[18] = 126;
    p[19] = p[20] = 1;
    p[25] = flags;
    both16(p + 28, 1);
    p[32] = length;
    memcpy(p + 33, name, length);
    return p + p[0];
}

static uint8_t prefix[kernel_lba * block_size];

static void write_iso(const char *boot, const char *loader, const uint8_t *kernel,
                      uint32_t size, const char *name) {
    uint8_t *sector = prefix + boot_lba * block_size;
    if (read_file(boot, sector, 512) != 512 || little16(sector + 510) != 0xaa55)
        fail("bad BIOS sector");
    if (read_file(loader, sector + 1024, loader_slot) < 6 || sector[1024] != 0xeb ||
        memcmp(sector + 1026, "XOS2", 4))
        fail("bad BIOS loader");
    const uint32_t blocks = (size + block_size - 1) / block_size;
    uint8_t *pvd = prefix + 16 * block_size;
    for (unsigned d = 0; d < 3; ++d)
        memcpy(pvd + d * block_size + 1, "CD001\1", 6);
    pvd[0] = 1;
    memset(pvd + 8, ' ', 64);
    memcpy(pvd + 8, "XOS", 3);
    memcpy(pvd + 40, "XOS_ISO", 7);
    both32(pvd + 80, kernel_lba + blocks);
    both16(pvd + 120, 1);
    both16(pvd + 124, 1);
    both16(pvd + 128, block_size);
    both32(pvd + 132, 10);
    le32(pvd + 140, path_lba);
    be32(pvd + 148, path_lba + 1);
    record(pvd + 156, root_lba, block_size, 2, "\0", 1);
    pvd[881] = 1;
    memcpy(pvd + block_size + 7, "EL TORITO SPECIFICATION", 23);
    le32(pvd + block_size + 71, 25);
    pvd[2 * block_size] = 255;
    uint8_t *catalog = prefix + 25 * block_size;
    catalog[0] = 1;
    memset(catalog + 4, ' ', 24);
    memcpy(catalog + 4, "XOS", 3);
    le16(catalog + 30, 0xaa55);
    uint32_t sum = 0;
    for (unsigned i = 0; i < 32; i += 2)
        sum += little16(catalog + i);
    le16(catalog + 28, 0u - sum);
    catalog[32] = 0x88;
    le16(catalog + 38, boot_bytes / 512);
    le32(catalog + 40, boot_lba);
    uint8_t *next = record(prefix + root_lba * block_size, root_lba, block_size, 2, "\0", 1);
    next = record(next, root_lba, block_size, 2, "\1", 1);
    record(next, kernel_lba, size, 0, "KERNEL.ELF;1", 12);
    uint8_t *path = prefix + path_lba * block_size;
    path[0] = path[block_size] = 1;
    le32(path + 2, root_lba);
    le16(path + 6, 1);
    be32(path + block_size + 2, root_lba);
    be16(path + block_size + 6, 1);
    FILE *file = start_output(name);
    const uint32_t padding = blocks * block_size - size;
    if (fwrite(prefix, 1, sizeof(prefix), file) != sizeof(prefix) ||
        fwrite(kernel, 1, size, file) != size || fwrite(prefix, 1, padding, file) != padding)
        fail("ISO output failed");
    finish_output(file);
    printf("boot-media: ISO sectors=%u kernel=%u\n", kernel_lba + blocks, size);
}

int main(int argc, char **argv) {
    const int layout_mode = argc == 4 && !strcmp(argv[1], "layout");
    const int iso_mode = argc == 6 && !strcmp(argv[1], "iso");
    if (!layout_mode && !iso_mode)
        fail("usage: boot_media layout KERNEL INC | iso KERNEL BOOT LOADER ISO");
    uint8_t *kernel = malloc(kernel_limit);
    if (!kernel)
        fail("kernel buffer allocation failed");
    uint32_t size = read_file(argv[2], kernel, kernel_limit);
    struct layout layout = inspect(kernel, size);
    if (layout_mode)
        write_layout(argv[3], layout, size);
    else
        write_iso(argv[3], argv[4], kernel, size, argv[5]);
    free(kernel);
    return 0;
}
