// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "session_catalog.hpp"
#include "mobius_approved.hpp"
#include <xos/file_client.hpp>
#include <cstdlib>
#include <cstring>
#include <new>

namespace mobius::catalog {
namespace {
result read_asset(void* context, const char* path, void* destination, unsigned limit, unsigned& size) {
    auto& fs = *static_cast<xos::file::client*>(context);
    using namespace xos;
    u32 handle = 0, flags = 0;
    if (!destination) {
        const auto code = fs.stat_info(path, size, flags);
        if (code == static_cast<i64>(file::status::not_found)) return result::absent;
        if (code || (flags & file::stat_is_directory)) return result::error;
        return result::present;
    }
    const auto code = fs.open(path, file::read_only | file::open_pin, handle, size, flags);
    if (code == static_cast<i64>(file::status::not_found)) return result::absent;
    if (code) return result::error;
    u32 offset = 0;
    while (offset < size && size <= limit) {
        const u32 remaining = size - offset;
        const u32 count = remaining < file::response_data_size ? remaining : file::response_data_size;
        const auto read = fs.read_at(handle, static_cast<u8*>(destination) + offset, count, offset);
        if (read <= 0 || read > count) break;
        offset += static_cast<u32>(read);
    }
    return fs.close(handle) == 0 && offset == size ? result::present : result::error;
}
}

const char* installed(snapshot& output) {
    output.count = 0;
    auto* fs = new (std::nothrow) xos::file::client{};
    const char* error = "Cannot connect to Files";
    if (fs && fs->init())
        error = scan({fs, read_asset}, expected_profile, approved, sizeof(approved) / sizeof(approved[0]), output);
    delete fs;
    return error;
}

const approval* resolve(const char* id, unsigned char digest[32]) {
    auto* list = new (std::nothrow) snapshot;
    if (!list) return nullptr;
    const approval* selected = nullptr;
    if (!installed(*list)) {
        for (unsigned i = 0; i < list->count; ++i) {
            const auto& app = list->entries[i];
            if (app.status == state::available && std::strcmp(app.id, id) == 0) selected = app.program;
        }
    }
    delete list;
    if (selected) {
        // Generated only from a validated, lowercase 64-character XPK file hash.
        const auto nibble = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
        for (unsigned i = 0; i < 32; ++i)
            digest[i] = static_cast<unsigned char>(nibble(selected->elf_hash[2 * i]) * 16 +
                                                   nibble(selected->elf_hash[2 * i + 1]));
    }
    return selected;
}
}
