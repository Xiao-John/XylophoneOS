// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/process_abi.hpp>
#include <xos/text.hpp>
#include "xew_protocol.hpp"

namespace xos::xew {
// A single unambiguous filename below /xew. Reject separators, dot entries,
// embedded NULs and FAT's trailing-dot aliases at both ends of the channel.
inline bool file_name(const u8* data, u32 length) {
    if (!length || length > 96 || data[0] == '.' || data[length - 1] == '.') return false;
    for (u32 i = 0; i < length; ++i) {
        const auto c = data[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '_' || c == '.' || c == '-')) return false;
    }
    // Match the case-insensitive recovery namespace reserved by Files.
    const auto lower = [](u8 c) { return c | 0x20; };
    return !(length >= 7 && lower(data[0]) == 'x' && lower(data[1]) == 'o' && lower(data[2]) == 's' &&
             data[length - 4] == '.' && lower(data[length - 3]) == 't' && lower(data[length - 2]) == 'm' &&
             lower(data[length - 1]) == 'p');
}
inline bool guest_path(const u8* data, u32 length, char (&path)[102]) {
    if (!file_name(data, length)) return false;
    __builtin_memcpy(path, "/xew/", 5);
    __builtin_memcpy(path + 5, data, length);
    path[5 + length] = 0;
    return true;
}
struct arguments {
    u32 count;
    const char* values[process_max_args];
    char path[102];

    bool parse(const u8* data, u32 length) {
        if (length < 5 || length > 15 * 1024) return false;
        __builtin_memcpy(&count, data, sizeof(count));
        if (!count || count > process_max_args) return false;
        u32 pos = 4;
        for (u32 i = 0; i < count; ++i) {
            const u32 start = pos;
            while (pos < length && data[pos]) ++pos;
            const u32 bytes = pos - start;
            if (pos == length || bytes >= process_max_arg_bytes) return false;
            values[i] = reinterpret_cast<const char*>(data + start);
            if (!text::valid(values[i], bytes) || (!i && !guest_path(data + start, bytes, path))) return false;
            ++pos;
        }
        return pos == length;
    }
};

struct command {
    arguments args{};
    const u8* input{};
    u32 input_bytes{};

    bool parse(operation op, const u8* data, u32 length) {
        input = nullptr;
        input_bytes = 0;
        if (op == operation::execute) return args.parse(data, length);
        if (op != operation::exec_stdin || length < 4 || length > max_payload) return false;
        // Keep binary stdin outside the original, strictly parsed argv area.
        u32 arg_bytes;
        __builtin_memcpy(&arg_bytes, data, sizeof(arg_bytes));
        if (arg_bytes > length - 4 || length - 4 - arg_bytes > max_stdin ||
            !args.parse(data + 4, arg_bytes)) return false;
        input = data + 4 + arg_bytes;
        input_bytes = length - 4 - arg_bytes;
        return true;
    }
};
}
