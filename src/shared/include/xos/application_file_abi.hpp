// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <xos/file_abi.hpp>

namespace xos::application_file {
inline constexpr u32 version = 1, name_bytes = 64, data_bytes = 3600;
inline constexpr u32 compatibility_uid = 1, compatibility_gid = 1;
enum class action : u16 {
    mount = 1, state, grant, create, stat, list, open, close, read, write,
    truncate, chmod, rename, unlink, sync, clone, fstat,
};
enum class result : u32 {
    ok, invalid, unformatted, corrupt, io, conflict, no_space, exhausted,
    not_committed, outcome_unknown, recovery_required, not_found, exists,
    denied, bad_handle, busy, unsupported, transport_error,
};
inline constexpr u16 authority_read = 1, authority_write = 2,
    authority_manage = 4, authority_delegate = 8, authority_all = 15;
inline constexpr u16 access_read = 1, access_write = 2, access_append = 4;
inline constexpr u32 info_unlinked = 1;
struct [[gnu::packed]] file_info {
    u64 object_id, size, content_generation;
    u32 uid, gid, mode, flags;
    char name[name_bytes];
};
struct [[gnu::packed]] request {
    u32 version, size;
    u16 operation, flags;
    u32 handle;
    u64 offset;
    u32 length, mode;
    char name[name_bytes], target[name_bytes];
    u8 data[data_bytes];
};
struct [[gnu::packed]] volume_identity { u8 uuid[16]; u64 mount_generation; };
struct [[gnu::packed]] response {
    u32 version, size;
    u32 result_code, handle;
    u64 position;
    u32 length, reserved;
    volume_identity identity;
    file_info info;
    u8 data[data_bytes];
};
static_assert(sizeof(file_info) == 104);
static_assert(sizeof(request) == 3760 && sizeof(request) <= file::request_data_size);
static_assert(sizeof(response) == 3760 && sizeof(response) <= file::response_data_size);
}
