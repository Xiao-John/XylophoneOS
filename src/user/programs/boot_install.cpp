// SPDX-License-Identifier: MIT AND LicenseRef-MITNC-1.0
// Historical MIT base and pre-migration Apache-2.0 grants are retained.
// Immutable boot worker. Files grants this process the ordinary P2 writer
// lease before any payload file is pinned or any work-volume path is created.
#include <xos/file_client.hpp>
#include <xos/fault_sha256.hpp>
#include "../services/boot_install.hpp"
#include "../services/boot_payload_source.hpp"

namespace {
using namespace xos;
using namespace xos::sdk;
namespace install = user::boot_install;
file::client client;
user::boot_payload::source payload_source;
install::report result_info{};
u64 module_size;
u8 dash_buffer[user::boot_payload::read_chunk];

i64 payload_memory(void*, u64 offset, void* output, u32 count) {
    if (!output && !count) return static_cast<i64>(module_size);
    const install::request request{offset, count};
    if (!count || !install::send(2, &request, sizeof(request)) ||
        !install::receive(0, output, count)) return -1;
    return count;
}
i64 payload_pin(void*, const char* path, u32& handle, u32& length) {
    u32 version = 0;
    return client.open(path, file::read_only | file::open_pin, handle, length, version);
}
i64 payload_file_read(void*, u32 handle, u64 offset, void* output, u32 count) {
    return client.read_at(handle, output, count, offset);
}
i64 payload_close(void*, u32 handle) { return client.close(handle); }

void error_line(const char* operation, i64 result) {
    print("[files] "); print(operation); print(" error="); signed_decimal(result); print("\n");
}

bool ensure_directory(const char* path) {
    u32 size = 0, flags = 0;
    i64 status = client.stat_info(path, size, flags);
    if (!status && !(flags & file::stat_is_directory)) {
        status = static_cast<i64>(file::status::not_directory);
    } else if (status == static_cast<i64>(file::status::not_found)) {
        status = client.mkdir(path);
    }
    if (status) error_line(path, status);
    return status == 0;
}

// --- XOSBND1 boot bundle (docs/contracts/xos_bundle_v1.md) ---
constexpr u32 bundle_header_size = 64;
constexpr u32 bundle_entry_size = 64;
constexpr u32 bundle_max_members = install::max_packages;
struct bundle_entry {
    u32 type;
    u32 name_off;
    u32 name_len;
    u32 reserved;
    u64 data_off;
    u64 data_len;
    u8 sha256[32];
};

bool boot_payload_is_bundle(u64 size) {
    return size >= 8 && payload_source.is_bundle();
}

bool read_payload(u64 offset, void* dst, u32 length) {
    return payload_source.read(offset, dst, length);
}

using install::bundle_name_equal;
using install::valid_bundle_name;

bool member_magic_ok(const bundle_entry& entry) {
    u8 magic[6]{};
    if (entry.type == 1 || entry.type == 5) {
        if (entry.data_len < 4) { return false; }
        if (!read_payload(entry.data_off, magic, 4)) { return false; }
        return magic[0] == 0x7f && magic[1] == 'E' && magic[2] == 'L' && magic[3] == 'F';
    }
    if (entry.data_len < 263) { return false; }
    if (!read_payload(entry.data_off + 257, magic, 6)) { return false; }
    return magic[0] == 'u' && magic[1] == 's' && magic[2] == 't' &&
           magic[3] == 'a' && magic[4] == 'r' && magic[5] == 0;
}

bool payload_is_zero(u64 offset, u64 length) {
    u8 scratch[512];
    while (length != 0) {
        const u32 chunk = length > sizeof(scratch) ? static_cast<u32>(sizeof(scratch))
                                                   : static_cast<u32>(length);
        if (!read_payload(offset, scratch, chunk)) { return false; }
        for (u32 i = 0; i < chunk; ++i) { if (scratch[i] != 0) { return false; } }
        offset += chunk;
        length -= chunk;
    }
    return true;
}

bool payload_digest(u8 digest[32]) {
    u8 verified[32]{};
    if (payload_source.digest(verified)) {
        for (u32 i = 0; i < 32; ++i) digest[i] = verified[i];
        return true;
    }
    const i64 size = payload_source.size();
    if (size <= 0) { return false; }
    sha256 hash;
    u64 offset = 0;
    while (offset < static_cast<u64>(size)) {
        u32 chunk = static_cast<u32>(static_cast<u64>(size) - offset);
        if (chunk > sizeof(dash_buffer)) { chunk = sizeof(dash_buffer); }
        if (!read_payload(offset, dash_buffer, chunk)) { return false; }
        hash.update(dash_buffer, chunk);
        offset += chunk;
    }
    hash.finish(digest);
    return true;
}

bool member_digest_ok(const bundle_entry& entry) {
    sha256 hash;
    u64 offset = 0;
    while (offset < entry.data_len) {
        u32 chunk = static_cast<u32>(entry.data_len - offset);
        if (chunk > sizeof(dash_buffer)) { chunk = sizeof(dash_buffer); }
        if (!read_payload(entry.data_off + offset, dash_buffer, chunk)) { return false; }
        hash.update(dash_buffer, chunk);
        offset += chunk;
    }
    u8 got[32];
    hash.finish(got);
    for (u32 i = 0; i < 32; ++i) { if (got[i] != entry.sha256[i]) { return false; } }
    return true;
}

// Write one member to an absolute path; refuses overwrite of a different existing file.
// base is the member's data_off inside the boot payload (0 for legacy whole-payload ELF).
bool install_member_file(const char* path, u64 length, const u8 want_sha[32], u64 base) {
    u32 existing = 0;
    u32 version = 0;
    const i64 st = client.stat(path, existing, version);
    if (st == 0) {
        if (existing != length) {
            print("[files] bundle conflict: "); print(path); print(" size\n");
            return false;
        }
        if (want_sha == nullptr) {
            print("[files] already present: "); print(path); print("\n");
            return true;
        }
        // Hash the file that is actually on disk, not the boot-payload copy:
        // comparing the payload with its own digest would accept any same-size
        // replacement silently.
        u32 handle = 0;
        u32 opened_size = 0;
        u32 opened_version = 0;
        const i64 opened = client.open(path, xos::file::read_only, handle,
                                       opened_size, opened_version);
        if (opened != 0 || opened_size != length) {
            if (opened == 0) { (void)client.close(handle); }
            print("[files] bundle conflict: "); print(path); print(" digest\n");
            return false;
        }
        sha256 hash;
        u64 offset = 0;
        bool read_ok = true;
        while (offset < length) {
            u32 count = static_cast<u32>(length - offset);
            if (count > sizeof(dash_buffer)) { count = sizeof(dash_buffer); }
            const i64 got_bytes = client.read(handle, dash_buffer, count);
            if (got_bytes <= 0) { read_ok = false; break; }
            hash.update(dash_buffer, static_cast<u32>(got_bytes));
            offset += static_cast<u64>(got_bytes);
        }
        (void)client.close(handle);
        if (!read_ok || offset != length) {
            print("[files] bundle conflict: "); print(path); print(" digest\n");
            return false;
        }
        u8 got[32];
        hash.finish(got);
        for (u32 i = 0; i < 32; ++i) {
            if (got[i] != want_sha[i]) {
                print("[files] bundle conflict: "); print(path); print(" digest\n");
                return false;
            }
        }
        print("[files] bundle already present: "); print(path); print("\n");
        return true;
    }
    if (st != static_cast<i64>(file::status::not_found)) {
        error_line("bundle-stat", st);
        return false;
    }
    i64 result = client.begin_replace(path, static_cast<u32>(length));
    if (result != 0) { error_line("bundle-stage", result); return false; }
    sha256 hash;
    u64 offset = 0;
    while (offset < length) {
        u32 count = static_cast<u32>(length - offset);
        if (count > sizeof(dash_buffer)) { count = sizeof(dash_buffer); }
        if (!read_payload(base + offset, dash_buffer, count)) {
            (void)client.abort_replace();
            return false;
        }
        hash.update(dash_buffer, count);
        result = client.chunk_replace(static_cast<u32>(offset), dash_buffer, count);
        if (result != 0) { break; }
        offset += count;
    }
    u8 got[32];
    hash.finish(got);
    if (result == 0 && want_sha != nullptr) {
        for (u32 i = 0; i < 32; ++i) {
            if (got[i] != want_sha[i]) {
                print("[files] bundle digest mismatch: "); print(path); print("\n");
                result = -1;
                break;
            }
        }
    }
    if (result == 0) { result = client.commit_replace(); }
    if (result != 0) {
        (void)client.abort_replace();
        error_line("bundle-write", result);
        return false;
    }
    if (want_sha == nullptr) {
        // Legacy raw-ELF install path: keep the historical probe string.
        print("[files] dash installed bytes=");
        decimal(static_cast<u32>(length));
        print("\n");
    } else {
        print("[files] bundle installed: ");
        print(path);
        print("\n");
    }
    return true;
}

void install_boot_payload() {
    result_info.installed = false;
    const i64 size = payload_source.size();
    if (size < 0) { print("[files] boot payload source rejected\n"); return; }
    if (size == 0) { result_info.installed = true; return; }
    // The install transport streams each member through a fixed-size buffer.
    // The native file protocol and FAT32 retain their explicit 32-bit file size.
    if (static_cast<u64>(size) > file::fat32_max_file_bytes) {
        print("[files] boot payload too large\n");
        return;
    }
    if (!boot_payload_is_bundle(static_cast<u64>(size))) {
        // Only a real ELF may take the legacy raw-dash path; any other bytes
        // would otherwise be persisted as /usr/bin/dash unverified.
        u8 magic[4]{};
        if (static_cast<u64>(size) < sizeof(magic) || !read_payload(0, magic, sizeof(magic)) ||
            magic[0] != 0x7f || magic[1] != 'E' || magic[2] != 'L' || magic[3] != 'F') {
            print("[files] boot payload is not ELF\n");
            return;
        }
        u32 existing = 0;
        u32 version = 0;
        if (client.stat("/usr/bin/dash", existing, version) == 0) {
            print("[files] already present: /usr/bin/dash\n");
            result_info.installed = true;
            return;
        }
        if (!ensure_directory("/usr") || !ensure_directory("/usr/bin")) { return; }
        if (!install_member_file("/usr/bin/dash", static_cast<u64>(size), nullptr, 0)) {
            return;
        }
        result_info.installed = true;
        return;
    }

    u8 header[bundle_header_size];
    if (!read_payload(0, header, bundle_header_size)) {
        print("[files] bundle header read failed\n");
        return;
    }
    const u32 bundle_version = user::boot_payload::little32(header + 8);
    const u32 count = user::boot_payload::little32(header + 12);
    const u64 total = user::boot_payload::little(header + 16, 8);
    const u32 names_bytes = user::boot_payload::little32(header + 24);
    if (bundle_version != 1 || count < 1 || count > bundle_max_members ||
        total != static_cast<u64>(size) || names_bytes > 2048) {
        print("[files] bundle header rejected\n");
        return;
    }
    for (u32 i = 28; i < bundle_header_size; ++i) {
        if (header[i] != 0) { print("[files] bundle reserved\n"); return; }
    }
    const u64 entries_off = bundle_header_size;
    const u64 entries_end = entries_off + bundle_entry_size * count;
    const u64 names_off = entries_end;
    const u64 names_end = names_off + names_bytes;
    if (names_end > total) { print("[files] bundle truncated\n"); return; }
    u8 names_buf[2048];
    if (names_bytes && !read_payload(names_off, names_buf, names_bytes)) {
        print("[files] bundle names read failed\n");
        return;
    }
    bundle_entry entries[bundle_max_members];
    char member_names[bundle_max_members][128]{};
    u8 raw[bundle_entry_size];
    u32 dash_count = 0;
    u32 xypm_count = 0;
    u32 daily_count = 0;
    for (u32 i = 0; i < count; ++i) {
        if (!read_payload(entries_off + bundle_entry_size * i, raw, bundle_entry_size)) {
            print("[files] bundle entries read failed\n");
            return;
        }
        bundle_entry& e = entries[i];
        e.type = user::boot_payload::little32(raw + 0);
        e.name_off = user::boot_payload::little32(raw + 4);
        e.name_len = user::boot_payload::little32(raw + 8);
        e.reserved = user::boot_payload::little32(raw + 12);
        e.data_off = user::boot_payload::little(raw + 16, 8);
        e.data_len = user::boot_payload::little(raw + 24, 8);
        for (u32 b = 0; b < 32; ++b) { e.sha256[b] = raw[32 + b]; }
        // Range checks use subtraction so a wrapped sum cannot pass them.
        if (e.reserved != 0 || e.name_len < 1 || e.name_len > 127 ||
            e.name_off > names_bytes || e.name_len > names_bytes - e.name_off ||
            e.data_len < 1 || e.data_off < names_end ||
            e.data_off > total || e.data_len > total - e.data_off ||
            (e.data_off & 3u) != 0 || e.type < 1 || e.type > 5) {
            print("[files] bundle entry rejected\n");
            return;
        }
        char* member_name = member_names[i];
        u32 name_used = 0;
        while (name_used < e.name_len && name_used + 1 < 128) {
            const u8 byte = names_buf[e.name_off + name_used];
            // Reject embedded NUL explicitly; C-string validation would silently
            // truncate the declared name and accept a different install target.
            if (byte == 0) { print("[files] bundle bad name\n"); return; }
            member_name[name_used] = static_cast<char>(byte);
            ++name_used;
        }
        member_name[name_used] = 0;
        if (!valid_bundle_name(member_name)) { print("[files] bundle bad name\n"); return; }
        if (e.type == 5 && bundle_name_equal(member_name, "dash")) {
            print("[files] bundle bad tool name\n");
            return;
        }
        for (u32 j = 0; j < i; ++j) {
            if (bundle_name_equal(member_names[j], member_name)) {
                print("[files] bundle duplicate name\n");
                return;
            }
        }
        if (e.type == 1) { ++dash_count; }
        if (e.type == 2) { ++xypm_count; }
        if (e.type == 3) { ++daily_count; }
    }
    // Mirror the host verifier (scripts/xos_bundle.py): the name region must
    // be a compact concatenation, so spans may not overlap or leave gaps or
    // unused tail bytes. count >= 1 is enforced above, so the first span
    // must start at 0.
    u32 name_start[bundle_max_members];
    u32 name_span_len[bundle_max_members];
    for (u32 i = 0; i < count; ++i) {
        name_start[i] = entries[i].name_off;
        name_span_len[i] = entries[i].name_len;
    }
    for (u32 i = 1; i < count; ++i) {
        const u32 start = name_start[i];
        const u32 length = name_span_len[i];
        u32 j = i;
        while (j > 0 && name_start[j - 1] > start) {
            name_start[j] = name_start[j - 1];
            name_span_len[j] = name_span_len[j - 1];
            --j;
        }
        name_start[j] = start;
        name_span_len[j] = length;
    }
    u32 names_cursor = 0;
    for (u32 i = 0; i < count; ++i) {
        if (name_start[i] != names_cursor) {
            print("[files] bundle names not compact\n");
            return;
        }
        names_cursor += name_span_len[i];
    }
    if (names_cursor != names_bytes) {
        print("[files] bundle names unused\n");
        return;
    }
    if (dash_count != 1 || xypm_count > 1 || daily_count > 1) {
        print("[files] bundle member roles rejected\n");
        return;
    }
    // Sort data spans and their names together (count <= 16).
    for (u32 i = 1; i < count; ++i) {
        bundle_entry key = entries[i];
        char key_name[128];
        for (u32 n = 0; n < 128; ++n) { key_name[n] = member_names[i][n]; }
        u32 j = i;
        while (j > 0 && entries[j - 1].data_off > key.data_off) {
            entries[j] = entries[j - 1];
            for (u32 n = 0; n < 128; ++n) { member_names[j][n] = member_names[j - 1][n]; }
            --j;
        }
        entries[j] = key;
        for (u32 n = 0; n < 128; ++n) { member_names[j][n] = key_name[n]; }
    }
    // Contract: overlap, every gap and the tail must be zero and no member may
    // escape its declared bytes. Check before touching the work disk.
    u64 cursor = names_end;
    for (u32 i = 0; i < count; ++i) {
        if (entries[i].data_off < cursor) {
            print("[files] bundle overlap\n");
            return;
        }
        if (!payload_is_zero(cursor, entries[i].data_off - cursor)) {
            print("[files] bundle non-zero padding\n");
            return;
        }
        cursor = entries[i].data_off + entries[i].data_len;
    }
    if (cursor > total || !payload_is_zero(cursor, total - cursor)) {
        print("[files] bundle non-zero padding\n");
        return;
    }
    u32 package_count = 0;
    for (u32 i = 0; i < count; ++i) {
        if (!member_magic_ok(entries[i])) {
            print("[files] bundle magic rejected\n");
            return;
        }
        if (entries[i].type >= 2 && entries[i].type <= 4) { ++package_count; }
    }
    if (package_count > user::boot_install::max_packages) {
        print("[files] bundle package count rejected\n");
        return;
    }
    // Verify every member digest before any disk mutation: a bad later member
    // must not leave an earlier member committed.
    for (u32 i = 0; i < count; ++i) {
        if (!member_digest_ok(entries[i])) {
            print("[files] bundle digest mismatch: ");
            if (entries[i].type == 1) {
                print("/usr/bin/dash");
            } else if (entries[i].type == 5) {
                print("/usr/bin/");
                print(member_names[i]);
            } else {
                print("/var/cache/xypm/incoming/");
                print(member_names[i]);
            }
            print("\n");
            return;
        }
    }

    if (!ensure_directory("/var") || !ensure_directory("/var/cache") ||
        !ensure_directory("/var/cache/xypm") || !ensure_directory("/var/cache/xypm/incoming") ||
        !ensure_directory("/usr") || !ensure_directory("/usr/bin")) { return; }

    for (u32 i = 0; i < count; ++i) {
        const bundle_entry& e = entries[i];
        const char* name = member_names[i];

        if (e.type == 1) {
            if (!install_member_file("/usr/bin/dash", e.data_len, e.sha256, e.data_off)) return;
            continue;
        }
        const char* prefix = e.type == 5 ? "/usr/bin/" : install::incoming;
        char path[sizeof(result_info.packages[0])]{};
        u32 used = 0;
        while (prefix[used]) { path[used] = prefix[used]; ++used; }
        for (u32 n = 0; n < e.name_len; ++n) path[used++] = name[n];
        if (!install_member_file(path, e.data_len, e.sha256, e.data_off)) return;
        if (e.type != 5) {
            // The count was checked before the first write. Publish only
            // committed members and suppress the entire list on failure.
            char* slot = result_info.packages[result_info.count++];
            for (u32 n = 0; n <= used; ++n) slot[n] = path[n];
        }
    }
    result_info.installed = true;
    print("[files] XOSBND1 bundle processed members=");
    decimal(count);
    print("\n");
}

void process_boot_module() {
    // Keep the immutable source pinned through validation and every install
    // transaction. The verified digest remains available for the marker after
    // releasing the pin; all source reads are finished by this point.
    (void)payload_source.prepare({nullptr, payload_memory, payload_pin,
                                  payload_file_read, payload_close});
    if (payload_source.file_backed()) {
        print("[files] boot payload source=file bytes=");
        decimal(static_cast<u64>(payload_source.size())); print("\n");
    }
    install_boot_payload();
    result_info.bundle = payload_source.is_bundle();
    if (result_info.installed && result_info.count && !payload_digest(result_info.digest)) {
        result_info.installed = false;
        print("[files] boot payload digest failed\n");
    }
    if (!payload_source.close()) {
        result_info.installed = false;
        print("[files] boot payload close failed\n");
    }
}

}

extern "C" int xos_user_main(const xos::startup_info*) {
    using namespace xos;
    pipe_status_snapshot input{}, requests{};
    if (sdk::query_pipe_status(0, input) || !(input.flags & pipe_status_read_end) ||
        sdk::query_pipe_status(2, requests) || !(requests.flags & pipe_status_write_end) ||
        !client.init() || client.maintenance_acquire() != 0) {
        sdk::print("[files] boot installer requires a maintenance session\n");
        return 1;
    }
    if (!install::receive(0, &module_size, sizeof(module_size)) || !module_size ||
        module_size > file::fat32_max_file_bytes) return 2;
    process_boot_module();
    // A declined payload is a completed inspection. Never publish the staged
    // list for it. Protocol failures and an abnormal exit retain the guard.
    if (!result_info.installed) {
        result_info.count = 0;
        sdk::print("[files] boot installation incomplete\n");
    }
    const install::request finished{};
    if (!install::send(2, &finished, sizeof(finished)) ||
        !install::send(2, &result_info, sizeof(result_info))) return 3;
    return 0;
}
