// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/abi_types.hpp>

namespace xos::mwh {
// The private pipe carries only counted NUL-terminated strings. It never
// contains native pointers, mapping requests or a caller-specified entry.
inline constexpr u32 exec_vector_limit = 24, exec_string_limit = 4096;
struct image_parameters {
    const char* path;
    u32 argc, envc;
    const char* argv[exec_vector_limit];
    const char* envp[exec_vector_limit];
};
struct image_arguments {
    struct {
        u32 argc, envc, bytes, reserved;
    } header;
    char data[16384];

    bool valid_header() const {
        return header.argc && header.argc <= exec_vector_limit && header.envc <= exec_vector_limit &&
               !header.reserved && header.bytes <= sizeof(data) && header.bytes >= header.argc + header.envc + 2;
    }
    bool unpack(image_parameters& args) const {
        if (!valid_header()) return false;
        u32 offset = 0;
        auto take = [&](const char*& value, u32 limit) {
            value = data + offset;
            for (u32 i = 0; i < limit && offset < header.bytes; ++i)
                if (!data[offset++]) return true;
            return false;
        };
        if (!take(args.path, 256) || args.path[0] != '/') return false;
        args.argc = header.argc;
        args.envc = header.envc;
        for (u32 i = 0; i < args.argc; ++i)
            if (!take(args.argv[i], exec_string_limit)) return false;
        for (u32 i = 0; i < args.envc; ++i)
            if (!take(args.envp[i], exec_string_limit)) return false;
        return offset == header.bytes;
    }

    template<class Copy>
    i64 capture(const u64* args, Copy copy) {
        header = {};
        auto take = [&](u64 pointer, u32 limit) -> i64 {
            if (!pointer) return -14;
            u32 offset = 0;
            while (offset < limit) {
                if (header.bytes == sizeof(data)) return -7;
                // Bound the request to this one page and the unfilled
                // payload. Only bytes through the first NUL are published.
                u32 size = 4096 - static_cast<u32>(pointer & 4095);
                if (size > 64) size = 64;
                if (size > limit - offset) size = limit - offset;
                if (size > sizeof(data) - header.bytes) size = static_cast<u32>(sizeof(data) - header.bytes);
                if (pointer > ~u64{0} - (size - 1) || copy(pointer, data + header.bytes, size, false) != size)
                    return -14;
                for (u32 i = 0; i < size; ++i)
                    if (!data[header.bytes++]) return 0;
                offset += size;
                if (pointer > ~u64{0} - size) return -14;
                pointer += size;
            }
            return limit == 256 ? -36 : -7;
        };
        auto vector = [&](u64 array, u32& count) -> i64 {
            if (!array) return 0;
            for (;;) {
                u64 pointer = 0;
                if (array > ~u64{0} - (sizeof(pointer) - 1) ||
                    copy(array, &pointer, sizeof(pointer), false) != sizeof(pointer)) return -14;
                if (!pointer) return 0;
                if (count == exec_vector_limit) return -7;
                if (const auto error = take(pointer, exec_string_limit)) return error;
                if (array > ~u64{0} - sizeof(pointer)) return -14;
                array += sizeof(pointer);
                ++count;
            }
        };
        if (const auto error = take(args[0], 256)) return error;
        if (!data[0]) return -2;
        if (data[0] != '/') return -95;
        if (const auto error = vector(args[1], header.argc)) return error;
        if (!header.argc) {
            data[header.bytes++] = 0;
            header.argc = 1;
        }
        return vector(args[2], header.envc);
    }
};
static_assert(sizeof(image_arguments) == 16 + 16384);
} // namespace xos::mwh
