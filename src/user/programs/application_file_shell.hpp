// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/application_file.hpp>
#include <xos/sdk.hpp>

namespace xos::user::application_shell {
namespace api = xos::application_file;
inline api::client client;
inline api::file_info entries[32];
inline u8 data[api::data_bytes];

inline bool equal(const char* a, const char* b) {
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}
inline bool number(const char* text, u64& value, u32 base = 10) {
    value = 0;
    if (!text || !*text) return false;
    for (; *text; ++text) {
        const u32 digit = static_cast<u8>(*text) - '0';
        if (digit >= base || value > (~u64{0} - digit) / base) return false;
        value = value * base + digit;
    }
    return true;
}
inline void hex(const u8* bytes, u32 length) {
    constexpr char digits[] = "0123456789abcdef";
    char pair[3]{};
    for (u32 i = 0; i < length; ++i) {
        pair[0] = digits[bytes[i] >> 4]; pair[1] = digits[bytes[i] & 15]; sdk::print(pair);
    }
}
inline void metadata(const api::file_info& info) {
    sdk::print("[app-file] id="); sdk::decimal(info.object_id);
    sdk::print(" size="); sdk::decimal(info.size);
    sdk::print(" generation="); sdk::decimal(info.content_generation);
    sdk::print(" uid="); sdk::decimal(info.uid);
    sdk::print(" gid="); sdk::decimal(info.gid);
    sdk::print(" mode="); sdk::decimal(info.mode);
    sdk::print(" name_hex=");
    u32 length = 0; while (length < api::name_bytes && info.name[length]) ++length;
    hex(reinterpret_cast<const u8*>(info.name), length); sdk::print("\n");
}
inline void run(u32 argc, char** argv) {
    if (!argc || equal(argv[0], "help")) {
        sdk::print("app-files state|mount|sync|list|stat NAME|create NAME OCTAL_MODE\n"
                   "app-files read NAME OFFSET LENGTH|write NAME OFFSET TEXT|truncate NAME SIZE\n"
                   "app-files chmod NAME OCTAL_MODE|rename OLD NEW [replace]|unlink NAME\n"
                   "app-files grant CHILD_PID RIGHTS (read=1 write=2 manage=4 delegate=8)\n");
        return;
    }
    const i64 now = sdk::syscall(sys_clock_monotonic);
    if (now < 0 || now > 0x7fffffffffffffffLL - 5000000000LL ||
        !client.set_deadline(static_cast<u64>(now + 5000000000LL)) || !client.init()) {
        sdk::print("[app-files] transport unavailable\n"); return;
    }
    auto result = api::result::invalid;
    api::file_info info{};
    u64 value = 0, second = 0;
    if (equal(argv[0], "state") && argc == 1) {
        result = client.state(value);
        if (result == api::result::ok) { sdk::print("[app-volume] sequence="); sdk::decimal(value); sdk::print("\n"); }
    } else if (equal(argv[0], "mount") && argc == 1) result = client.mount();
    else if (equal(argv[0], "sync") && argc == 1) result = client.sync();
    else if (equal(argv[0], "list") && argc == 1) {
        u32 count = 0; result = client.list(entries, 32, count);
        if (result == api::result::ok) for (u32 i = 0; i < count; ++i) metadata(entries[i]);
    } else if (equal(argv[0], "stat") && argc == 2) {
        result = client.stat(argv[1], info); if (result == api::result::ok) metadata(info);
    } else if (equal(argv[0], "create") && argc == 3 && number(argv[2], value, 8) && value <= 0777) {
        result = client.create(argv[1], static_cast<u32>(value), info);
        if (result == api::result::ok) metadata(info);
    } else if (equal(argv[0], "rename") && (argc == 3 || (argc == 4 && equal(argv[3], "replace"))))
        result = client.rename(argv[1], argv[2], argc == 4);
    else if (equal(argv[0], "unlink") && argc == 2) result = client.unlink(argv[1]);
    else if (equal(argv[0], "grant") && argc == 3 && number(argv[1], value) &&
             number(argv[2], second) && second <= api::authority_all)
        result = client.grant(value, static_cast<u16>(second));
    else {
        const bool reading = equal(argv[0], "read") && argc == 4 && number(argv[2], value) &&
            number(argv[3], second) && second <= api::data_bytes;
        const bool writing = equal(argv[0], "write") && argc == 4 && number(argv[2], value);
        const bool truncating = equal(argv[0], "truncate") && argc == 3 && number(argv[2], value);
        const bool changing_mode = equal(argv[0], "chmod") && argc == 3 && number(argv[2], value, 8) && value <= 0777;
        if (reading || writing || truncating || changing_mode) {
            u32 handle = 0;
            result = client.open(argv[1], reading || changing_mode ? api::access_read : api::access_write, handle, info);
            if (result == api::result::ok) {
                if (reading) {
                    u32 actual = 0; result = client.read(handle, value, data, static_cast<u32>(second), actual);
                    if (result == api::result::ok) { sdk::print("[app-data] bytes="); sdk::decimal(actual);
                        sdk::print(" hex="); hex(data, actual); sdk::print("\n"); }
                } else if (writing) {
                    u32 length = 0; while (length <= api::data_bytes && argv[3][length]) ++length;
                    result = length <= api::data_bytes ? client.write(handle, value, argv[3], length, second) : api::result::invalid;
                    if (result == api::result::ok) { sdk::print("[app-write] end="); sdk::decimal(second); sdk::print("\n"); }
                } else if (truncating) result = client.truncate(handle, value);
                else result = client.chmod(handle, static_cast<u32>(value));
                const auto closed = client.close(handle);
                if (result == api::result::ok) result = closed;
            }
        }
    }
    sdk::print("[app-files] result="); sdk::decimal(static_cast<u32>(result));
    if (result == api::result::transport_error) { sdk::print(" transport="); sdk::signed_decimal(client.transport_result()); }
    sdk::print("\n");
}
}
