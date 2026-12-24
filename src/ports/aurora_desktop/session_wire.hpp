// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/abi_types.hpp>

namespace mobius::session {
using xos::i64;
using xos::u32;
using xos::u64;
using xos::u8;
inline constexpr u32 version = 1, app_capacity = 3, history_capacity = 64, app_id_capacity = 64;
inline constexpr u64 request_ns = 5000000000ULL;
enum class operation : u32 {
    hello = 1,
    launch = 2,
    query_request = 3,
    close_application = 4,
    list_running = 5,
    hello_result = 6,
    launch_result = 7,
    application_event = 8,
    request_result = 9,
    running_snapshot = 10
};
// A verified graphical ELF can take minutes to read from a guest FAT disk.
inline constexpr u64 launch_ns = 300000000000ULL;
inline constexpr u64 operation_budget_ns(operation action) {
    return action == operation::launch ? launch_ns : request_ns;
}
enum class error : i64 {
    ok = 0,
    invalid = -1,
    unsupported = -2,
    denied = -3,
    not_found = -4,
    busy = -5,
    resources = -6,
    timeout = -7,
    closed = -8,
    failed = -9,
    unknown_outcome = -10
};
enum class state : u32 { absent = 0, starting = 1, running = 2, exited = 3, failed = 4 };
struct command {
    operation action{};
    u64 request_id = 0, deadline_ns = 0, controller_generation = 0, desktop_generation = 0, target = 0;
    char app_id[app_id_capacity]{};
};
struct record {
    u64 request_id = 0, pid = 0, generation = 0;
    state phase = state::absent;
    u32 outcome = 0;
    i64 detail = 0, exit_code = 0;
    char app_id[app_id_capacity]{};
};
struct response {
    operation action{};
    u64 request_id = 0, deadline_ns = 0, controller_generation = 0, desktop_generation = 0;
    error result = error::ok;
    u32 count = 0;
    record records[app_capacity]{};
};
struct request_frame {
    u8 bytes[128]{};
};
struct response_frame {
    u8 bytes[448]{};
};
inline u32 get_u32(const u8* p) {
    u32 v = 0;
    for (u32 i = 0; i < 4; ++i)
        v |= u32(p[i]) << (i * 8);
    return v;
}
inline u64 get_u64(const u8* p) {
    u64 v = 0;
    for (u32 i = 0; i < 8; ++i)
        v |= u64(p[i]) << (i * 8);
    return v;
}
inline void put_u32(u8* p, u32 v) {
    for (u32 i = 0; i < 4; ++i)
        p[i] = u8(v >> (i * 8));
}
inline void put_u64(u8* p, u64 v) {
    for (u32 i = 0; i < 8; ++i)
        p[i] = u8(v >> (i * 8));
}
inline u32 text_length(const char* s) {
    u32 n = 0;
    while (n < app_id_capacity && s[n])
        ++n;
    return n;
}
inline bool same_text(const char* a, const char* b) {
    for (u32 i = 0; i < app_id_capacity; ++i) {
        if (a[i] != b[i])
            return false;
        if (!a[i])
            return true;
    }
    return false;
}
inline bool valid_text(const char* s) {
    const u32 n = text_length(s);
    if (!n || n == app_id_capacity)
        return false;
    for (u32 i = 0; i < n; ++i) {
        const char c = s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_'))
            return false;
    }
    return true;
}
inline bool decode_text(const u8* p, u32 n, char* s) {
    if (n >= app_id_capacity)
        return false;
    for (u32 i = 0; i < app_id_capacity; ++i) {
        if (i < n) {
            if (!p[i])
                return false;
            s[i] = char(p[i]);
        } else if (p[i])
            return false;
    }
    s[n] = 0;
    return !n || valid_text(s);
}
inline void encode_header(u8* p, u32 size, operation action, u64 id, u64 until, u64 controller, u64 desktop) {
    put_u32(p, version);
    put_u32(p + 4, size);
    put_u32(p + 8, u32(action));
    put_u64(p + 16, id);
    put_u64(p + 24, until);
    put_u64(p + 32, controller);
    put_u64(p + 40, desktop);
}
inline bool decode_header(const u8* p, u32 size) {
    return get_u32(p) == version && get_u32(p + 4) == size && !get_u32(p + 12);
}
inline request_frame encode(const command& c) {
    request_frame f{};
    encode_header(f.bytes, sizeof(f), c.action, c.request_id, c.deadline_ns, c.controller_generation,
                  c.desktop_generation);
    put_u64(f.bytes + 48, c.target);
    const u32 n = text_length(c.app_id);
    put_u32(f.bytes + 56, n);
    for (u32 i = 0; i < n && i < app_id_capacity; ++i)
        f.bytes[64 + i] = u8(c.app_id[i]);
    return f;
}
inline bool decode(const request_frame& f, command& c) {
    if (!decode_header(f.bytes, sizeof(f)) || get_u32(f.bytes + 60))
        return false;
    c = {};
    c.action = operation(get_u32(f.bytes + 8));
    c.request_id = get_u64(f.bytes + 16);
    c.deadline_ns = get_u64(f.bytes + 24);
    c.controller_generation = get_u64(f.bytes + 32);
    c.desktop_generation = get_u64(f.bytes + 40);
    c.target = get_u64(f.bytes + 48);
    if (!decode_text(f.bytes + 64, get_u32(f.bytes + 56), c.app_id))
        return false;
    if (!c.request_id || !c.deadline_ns || !c.controller_generation || !c.desktop_generation)
        return false;
    switch (c.action) {
    case operation::hello:
    case operation::list_running:
        return !c.target && !c.app_id[0];
    case operation::launch:
        return !c.target && valid_text(c.app_id);
    case operation::query_request:
    case operation::close_application:
        return c.target && !c.app_id[0];
    default:
        return false;
    }
}
inline response_frame encode(const response& r) {
    response_frame f{};
    encode_header(f.bytes, sizeof(f), r.action, r.request_id, r.deadline_ns, r.controller_generation,
                  r.desktop_generation);
    put_u64(f.bytes + 48, u64(r.result));
    put_u32(f.bytes + 56, r.count);
    for (u32 i = 0; i < r.count && i < app_capacity; ++i) {
        const auto& a = r.records[i];
        u8* p = f.bytes + 64 + i * 128;
        put_u64(p, a.request_id);
        put_u64(p + 8, a.pid);
        put_u64(p + 16, a.generation);
        put_u32(p + 24, u32(a.phase));
        put_u32(p + 28, a.outcome);
        put_u64(p + 32, u64(a.detail));
        put_u64(p + 40, u64(a.exit_code));
        const u32 n = text_length(a.app_id);
        put_u32(p + 48, n);
        for (u32 j = 0; j < n && j < app_id_capacity; ++j)
            p[56 + j] = u8(a.app_id[j]);
    }
    return f;
}
inline bool decode(const response_frame& f, response& r) {
    if (!decode_header(f.bytes, sizeof(f)) || get_u32(f.bytes + 60))
        return false;
    r = response{};
    r.action = operation(get_u32(f.bytes + 8));
    r.request_id = get_u64(f.bytes + 16);
    r.deadline_ns = get_u64(f.bytes + 24);
    r.controller_generation = get_u64(f.bytes + 32);
    r.desktop_generation = get_u64(f.bytes + 40);
    r.result = error(i64(get_u64(f.bytes + 48)));
    r.count = get_u32(f.bytes + 56);
    if (r.count > app_capacity || i64(r.result) > 0 || i64(r.result) < i64(error::unknown_outcome) ||
        !r.request_id || !r.deadline_ns || !r.controller_generation || !r.desktop_generation)
        return false;
    if (r.action < operation::hello_result || r.action > operation::running_snapshot)
        return false;
    for (u32 i = 0; i < app_capacity; ++i) {
        const u8* p = f.bytes + 64 + i * 128;
        if (i >= r.count) {
            for (u32 j = 0; j < 128; ++j)
                if (p[j])
                    return false;
            continue;
        }
        auto& a = r.records[i];
        a.request_id = get_u64(p);
        a.pid = get_u64(p + 8);
        a.generation = get_u64(p + 16);
        a.phase = state(get_u32(p + 24));
        a.outcome = get_u32(p + 28);
        a.detail = i64(get_u64(p + 32));
        a.exit_code = i64(get_u64(p + 40));
        if (get_u32(p + 52) || get_u64(p + 120) || !decode_text(p + 56, get_u32(p + 48), a.app_id) ||
            !valid_text(a.app_id) || !a.request_id || a.phase < state::starting || a.phase > state::failed)
            return false;
    }
    return true;
}
} // namespace mobius::session
