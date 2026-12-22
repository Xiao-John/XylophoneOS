// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "../src/user/mwh/linux_elf.hpp"
#include "../src/user/mwh/root_path.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>
using namespace xos;
using namespace xos::mwh;
alignas(8) static u8 bytes[8192];
static bool read_bytes(void *, u64 offset, void *output, u32 length) {
    if (offset > sizeof(bytes) || length > sizeof(bytes) - offset)
        return false;
    memcpy(output, bytes + offset, length);
    return true;
}
static elf_header *header() { return reinterpret_cast<elf_header *>(bytes); }
static program_header *segment() { return reinterpret_cast<program_header *>(bytes + 64); }
static void valid() {
    memset(bytes, 0, sizeof(bytes));
    auto &h = *header();
    memcpy(h.ident, "\177ELF\2\1\1", 7);
    h.type = 3;
    h.machine = 62;
    h.version = 1;
    h.ehsize = 64;
    h.phoff = 64;
    h.phentsize = 56;
    h.phnum = 1;
    h.entry = 256;
    *segment() = {1, 5, 0, 0, 0, 512, 4096, 4096};
}
static bool inspect() {
    image_plan result{};
    return inspect_image(read_bytes, nullptr, sizeof(bytes), 0x40000000, result);
}
int main() {
    valid();
    assert(inspect());
    valid();
    header()->phoff = ~u64{0};
    assert(!inspect());
    valid();
    header()->entry = 8192;
    assert(!inspect());
    valid();
    segment()->flags = 7;
    assert(!inspect());
    valid();
    segment()->memory_bytes = 0;
    assert(!inspect());
    valid();
    segment()->offset = sizeof(bytes);
    assert(!inspect());
    valid();
    segment()->memory_bytes = ~u64{0};
    assert(!inspect());
    valid();
    segment()->alignment = 3;
    assert(!inspect());
    valid();
    header()->phnum = 2;
    segment()[1] = *segment();
    assert(!inspect());
    valid();
    header()->phnum = 2;
    segment()[1] = {3, 4, 4096, 0, 0, 5, 5, 1};
    memcpy(bytes + 4096, "/ld\0x", 5);
    assert(!inspect());
    memcpy(bytes + 4096, "/ld\0\0", 5);
    assert(!inspect());
    segment()[1].file_bytes = 4;
    assert(inspect());
    image_plan before{};
    before.entry = 123;
    header()->machine = 0;
    assert(!inspect_image(read_bytes, nullptr, sizeof(bytes), 0x40000000, before) && before.entry == 123);
    char path[256];
    assert(root_name("//lib/./libc.so.6", path, sizeof(path)) && !strcmp(path, "/mwh/rootfs/lib/libc.so.6"));
    assert(!root_name("/lib/../../bin/true", path, sizeof(path)));
    assert(!root_name("bin/true", path, sizeof(path)));
    assert(!root_name("/bin/true", path, 12));
    assert(root_name("/", path, sizeof(path)) && !strcmp(path, "/mwh/rootfs"));
    puts("MWH_ELF_PATH_PASS");
}
