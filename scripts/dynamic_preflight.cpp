// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/dynamic_elf.hpp>
#include "../src/user/loader/dynamic/bootstrap_image.hpp"
#include <cstdio>
#include <fstream>

namespace {
xos::dynamic::generation approved;
xos::dynamic::elf_image images[xos::dynamic::generation_max_objects];
struct opened_image {
    std::ifstream stream;
    xos::u64 size = 0;
    bool valid = false;
    explicit opened_image(const char* path) : stream(path, std::ios::binary) {
        if (!stream) return;
        stream.seekg(0, std::ios::end);
        const auto end = stream.tellg();
        if (end < 0) return;
        size = static_cast<xos::u64>(end);
        valid = true;
    }
};
bool read(void* context, xos::u64 offset, xos::u8* destination, xos::u32 length) {
    auto& file = *static_cast<opened_image*>(context);
    if (!file.valid || offset > file.size || length > file.size - offset ||
        (length && !destination)) return false;
    file.stream.clear();
    file.stream.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    if (!file.stream) return false;
    file.stream.read(reinterpret_cast<char*>(destination), length);
    return file.stream.gcount() == length && !file.stream.bad();
}
}
int main(int argc, char** argv) {
    using namespace xos;
    using namespace xos::dynamic;
    if (argc < 6) return 64;
    opened_image manifest(argv[1]);
    if (!manifest.valid || manifest.size < sizeof(generation_header) || manifest.size > sizeof(approved) ||
        !read(&manifest, 0, reinterpret_cast<u8*>(&approved), static_cast<u32>(manifest.size))) return 65;
    if (approved.header.size != manifest.size || argc != static_cast<int>(approved.header.object_count) + 2
        || validate_generation(approved) != error::none) return 66;
    for (u32 index = 0; index < approved.header.object_count; ++index) {
        opened_image file(argv[index + 2]);
        auto result = !file.valid || file.size != approved.objects[index].file_bytes ? error::bounds
            : verify_object(read, &file, approved.objects[index]);
        if (result == error::none && index) result = inspect_elf(read, &file, approved, index, images[index]);
        if (result == error::none && !index) {
            elf::load_plan plan{};
            result = inspect_bootstrap(read, &file, file.size, plan);
        }
        std::printf("DYNAMIC_PREFLIGHT object=%u error=%u symbols=%u relocations=%u versions=%u\n",
            index, static_cast<u32>(result), images[index].symbol_count,
            images[index].relocation_count, images[index].version_count);
        if (result != error::none) return 67;
    }
    const auto versions = check_versions(approved, images);
    std::printf("DYNAMIC_PREFLIGHT closure=%u\n", static_cast<u32>(versions));
    return versions == error::none ? 0 : 68;
}
