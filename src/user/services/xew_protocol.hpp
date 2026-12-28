// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/abi_types.hpp>

namespace xos::xew {
constexpr u32 signature = 0x31574558, version = 1, max_payload = 65536, response_bit = 1u << 31;
constexpr u32 agent_port = 4050, max_file = 60 * 1024, max_stdin = 60 * 1024;
enum class operation : u32 { ping = 1, query, execute, import_file, export_file, shutdown, open_console, exec_stdin, memory };
constexpr bool runs_program(operation op) {
    return op == operation::execute || op == operation::exec_stdin;
}
enum class result : i32 { ok, invalid, unavailable, io, launch, overflow, recovery, timeout, busy };
struct header {
    u32 magic, wire_version, type, flags;
    u64 id, length;
    bool valid(u64 expected) const {
        return magic == signature && wire_version == version && type >= 1 &&
               type <= static_cast<u32>(operation::memory) &&
               !flags && id == expected && id && id != ~u64{0} && length <= max_payload;
    }
};
struct reply {
    result status;
    u32 outcome;
    i64 code;
    u64 pid;
    u32 output_bytes, error_bytes;
};
static_assert(sizeof(header) == 32 && sizeof(reply) == 32);
struct response {
    reply info;
    u8 bytes[max_payload - sizeof(reply)];
};
static_assert(sizeof(response) == max_payload);
}
