// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Standalone native consumer of the Files operations used by Notes Save As.
#include <xos/file_client.hpp>
#include <xos/sdk.hpp>

namespace {
using namespace xos;
constexpr const char* scratch = "/xew/draft.tmp";
constexpr const char* occupied = "/xew/original.txt";
constexpr const char* saved = "/xew/result.txt";
constexpr char original[] = "existing\r\n";
u8 input[16384], chunk[file::response_data_size];
file::client files{};

bool read_stdin(u32& size) {
    size = 0;
    while (size != sizeof(input)) {
        auto n = sdk::read(0, input + size, sizeof(input) - size);
        if (n == process_error_would_block) { sdk::yield(); continue; }
        if (n < 0 || n > i64(sizeof(input) - size)) return false;
        if (!n) return size > file::request_data_size;
        size += u32(n);
    }
    return false;
}

bool matches(u32 pin, const u8* bytes, u32 length, u32 identity) {
    u32 size = 0, flags = 0, inode = 0;
    if (files.fstat(pin, size, flags, inode) || !inode || size != length ||
        (identity && inode != identity) || (flags & (file::stat_unlinked | file::stat_is_directory))) return false;
    for (u32 pos = 0; pos < length;) {
        const u32 n = length - pos < sizeof(chunk) ? length - pos : sizeof(chunk);
        if (files.read_at(pin, chunk, n, pos) != n) return false;
        for (u32 i = 0; i < n; ++i) if (chunk[i] != bytes[pos + i]) return false;
        pos += n;
    }
    return files.read_at(pin, chunk, 1, length) == 0;
}

bool verified(const char* name, const u8* bytes, u32 length, u32 identity = 0) {
    u32 pin = 0, size = 0, version = 0;
    if (files.open(name, file::read_only | file::open_pin, pin, size, version)) return false;
    const bool ok = matches(pin, bytes, length, identity);
    return !files.close(pin) && ok;
}
}

extern "C" int xos_user_main(const xos::startup_info* info) {
    if (!info || info->argc != 2 || !info->argv) return 1;
    const char* action = reinterpret_cast<const char* const*>(info->argv)[1];
    const bool save = sdk::equal(action, "save");
    if (!save && !sdk::equal(action, "reopen")) return 2;
    u32 bytes = 0, handle = 0, size = 0, flags = 0, inode = 0;
    if (!read_stdin(bytes) || !files.init()) return 3;
    const auto* expected = reinterpret_cast<const u8*>(original);
    if (!verified(occupied, expected, sizeof(original) - 1)) return 4;
    if (save) {
        if (files.open(scratch, file::write_only | file::open_create | file::open_exclusive,
                       handle, size, flags) || size) return 5;
        if (files.fstat(handle, size, flags, inode) || !inode) return 6;
        for (u32 pos = 0; pos < bytes;) {
            const u32 n = bytes - pos < file::request_data_size ? bytes - pos : file::request_data_size;
            if (files.write(handle, input + pos, n) != n) return 7;
            pos += n;
        }
        if (files.sync() || files.close(handle)) return 8;
        u32 pin = 0;
        if (files.open(scratch, file::read_only | file::open_pin, pin, size, flags) ||
            !matches(pin, input, bytes, inode)) return 9;
        if (files.rename_noreplace(scratch, occupied) != i64(file::status::exists)) return 10;
        if (!verified(occupied, expected, sizeof(original) - 1) ||
            !verified(scratch, input, bytes, inode)) return 11;
        if (files.rename_noreplace(scratch, saved)) return 12;
        if (!matches(pin, input, bytes, inode) || files.close(pin) || files.sync()) return 13;
    }
    if (files.stat(scratch, size, flags) != i64(file::status::not_found)) return 14;
    if (!verified(saved, input, bytes, inode) || !verified(occupied, expected, sizeof(original) - 1)) return 15;
    sdk::print(save ? "saved copy, collision preserved\n" : "reopened copy and original\n");
    return 0;
}
