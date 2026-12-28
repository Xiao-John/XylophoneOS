// SPDX-License-Identifier: MIT AND LicenseRef-MITNC-1.0
// Historical MIT base and pre-migration Apache-2.0 grants are retained.
#pragma once
#include <xos/sdk.hpp>

// Two private, one-way pipes between the supervisor and the built-in installer.
// The worker pulls bounded slices of the opaque boot module. Only the
// supervisor can call sys_boot_payload. No file path is supplied by the parent.
namespace xos::user::boot_install {
inline constexpr u32 max_packages = 16;
struct request {
    u64 offset;
    u64 bytes; // zero terminates the requests and precedes a single report
};
struct report {
    u32 installed;
    u32 bundle;
    u32 count;
    u8 digest[32];
    char packages[max_packages][160];
};
static_assert(sizeof(report) <= process_pipe_bytes);

inline char bundle_upper(char value) {
    return value >= 'a' && value <= 'z' ? static_cast<char>(value - 'a' + 'A') : value;
}

inline bool bundle_name_equal(const char* left, const char* right) {
    u32 i = 0;
    while (left[i] != '\0' && right[i] != '\0') {
        if (bundle_upper(left[i]) != bundle_upper(right[i])) { return false; }
        ++i;
    }
    return left[i] == '\0' && right[i] == '\0';
}

// A member name is one FAT filename: type 5 installs it under /usr/bin, and
// type 2/3/4 stage it under incoming. Backslash and the FAT metacharacters are
// therefore path separators/illegal, not merely diagnostics.
inline bool valid_bundle_name(const char* name) {
    u32 length = 0;
    while (name[length] != '\0') {
        if (length >= 127) { return false; }
        ++length;
    }
    if (length == 0) { return false; }
    for (u32 i = 0; i < length; ++i) {
        const u8 c = static_cast<u8>(name[i]);
        if (c < 0x20 || c > 0x7e) { return false; }
        if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' ||
            c == '"' || c == '<' || c == '>' || c == '|') { return false; }
    }
    if ((length == 1 && name[0] == '.') ||
        (length == 2 && name[0] == '.' && name[1] == '.')) { return false; }
    if (name[length - 1] == '.' || name[length - 1] == ' ') { return false; }
    u32 base_length = 0;
    while (base_length < length && name[base_length] != '.') { ++base_length; }
    const char b0 = bundle_upper(name[0]);
    if (base_length == 3) {
        const char b1 = bundle_upper(name[1]), b2 = bundle_upper(name[2]);
        if ((b0=='C'&&b1=='O'&&b2=='N') || (b0=='P'&&b1=='R'&&b2=='N') ||
            (b0=='A'&&b1=='U'&&b2=='X') || (b0=='N'&&b1=='U'&&b2=='L')) { return false; }
    }
    if (base_length == 4) {
        const char b1 = bundle_upper(name[1]), b2 = bundle_upper(name[2]);
        const char b3 = name[3];
        if (b0=='C' && b1=='O' && b2=='M' && b3 >= '1' && b3 <= '9') { return false; }
        if (b0=='L' && b1=='P' && b2=='T' && b3 >= '1' && b3 <= '9') { return false; }
    }
    return true;
}

inline constexpr char incoming[] = "/var/cache/xypm/incoming/";
static_assert(sizeof(incoming) - 1 + 128 <= sizeof(report::packages[0]));

inline bool valid_report(const report& result) {
    if (result.installed > 1 || result.bundle > 1 || result.count > max_packages ||
        (result.count && (!result.installed || !result.bundle))) return false;
    for (u32 i = 0; i < result.count; ++i) {
        const char* path = result.packages[i];
        for (u32 j = 0; j < sizeof(incoming) - 1; ++j) {
            if (path[j] != incoming[j]) return false;
        }
        // The name checker reads at most 128 bytes, including the terminator.
        if (!valid_bundle_name(path + sizeof(incoming) - 1)) return false;
    }
    return true;
}

inline bool transfer(u32 token, u64 address, u64 bytes, bool writing) {
    const auto operation = token < 3 ? (writing ? sys_handle_write : sys_handle_read)
                                     : (writing ? sys_pipe_write : sys_pipe_read);
    while (bytes) {
        const i64 amount = sdk::syscall(operation, token, address, bytes);
        if (amount == process_error_would_block) {
            if (sdk::syscall(sys_pipe_wait, token) != 0) return false;
            continue;
        }
        if (amount <= 0 || static_cast<u64>(amount) > bytes) return false;
        address += static_cast<u64>(amount);
        bytes -= static_cast<u64>(amount);
    }
    return true;
}
inline bool send(u32 token, const void* data, u64 bytes) {
    return transfer(token, reinterpret_cast<u64>(data), bytes, true);
}
inline bool receive(u32 token, void* data, u64 bytes) {
    return transfer(token, reinterpret_cast<u64>(data), bytes, false);
}
}

namespace xos::ui {
// Called only with an active process guard. False retains the recovery gate.
bool run_boot_installer(u32 image, u64 size);
}
