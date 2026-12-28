// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "src/user/services/boot_payload_source.hpp"
#include "src/user/services/boot_install.hpp"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace xos;
using user::boot_payload::source;

struct fixture {
    struct read_request { u64 offset; u32 count; };
    std::vector<u8> memory, file;
    std::vector<read_request> requests;
    u32 opened = 0, closed = 0, reads = 0, largest = 0;
    u32 short_limit = user::boot_payload::read_chunk;
    int read_failure = 0;
    bool wrong_size = false, fail_pin = false, fail_pin_with_handle = false, fail_close = false;

    static i64 memory_read(void* context, u64 offset, void* target, u32 count) {
        auto& self = *static_cast<fixture*>(context);
        if (!target && !count) return static_cast<i64>(self.memory.size());
        if (offset > self.memory.size() || count > self.memory.size() - offset) return -1;
        count = std::min(count, self.short_limit);
        std::memcpy(target, self.memory.data() + offset, count);
        return count;
    }
    static i64 pin(void* context, const char* path, u32& handle, u32& length) {
        auto& self = *static_cast<fixture*>(context);
        assert(std::strcmp(path, user::boot_payload::reference_path) == 0);
        if (self.fail_pin) return -1;
        ++self.opened;
        handle = 37;
        length = static_cast<u32>(self.file.size()) + (self.wrong_size ? 1u : 0u);
        return self.fail_pin_with_handle ? -1 : 0;
    }
    static i64 read(void* context, u32 handle, u64 offset, void* target, u32 count) {
        auto& self = *static_cast<fixture*>(context);
        assert(handle == 37 && self.opened == 1 && self.closed == 0);
        self.largest = std::max(self.largest, count);
        ++self.reads;
        self.requests.push_back({offset, count});
        if (self.read_failure == 1) return 0;
        if (self.read_failure == 2) return -1;
        if (self.read_failure == 3) return count + 1;
        if (offset > self.file.size() || count > self.file.size() - offset) return -1;
        count = std::min(count, self.short_limit);
        std::memcpy(target, self.file.data() + offset, count);
        return count;
    }
    static i64 close(void* context, u32 handle) {
        auto& self = *static_cast<fixture*>(context);
        assert(handle == 37 && self.opened == 1 && self.closed == 0);
        ++self.closed;
        return self.fail_close ? -1 : 0;
    }
    user::boot_payload::io adapter() { return {this, memory_read, pin, read, close}; }
    void little(u32 offset, u64 value, u32 count) {
        for (u32 i = 0; i < count; ++i) memory[offset + i] = static_cast<u8>(value >> (i * 8));
    }
    explicit fixture(usize length = (2u << 20) + 257) {
        file.resize(length);
        for (usize i = 0; i < file.size(); ++i) file[i] = static_cast<u8>(i * 73 + 11);
        std::memcpy(file.data(), "XOSBND1", 8);
        memory.resize(128);
        std::memcpy(memory.data(), "XOSBREF1", 8);
        little(8, 1, 4); little(12, 128, 4); little(16, file.size(), 8);
        constexpr auto path = user::boot_payload::reference_path;
        little(24, std::strlen(path), 4);
        std::memcpy(memory.data() + 64, path, std::strlen(path));
        sha256 hash;
        hash.update(file.data(), file.size());
        hash.finish(memory.data() + 32);
    }
};

int main() {
    {
        using namespace user::boot_install;
        report r{};
        assert(valid_report(r));
        r.count = 1;
        assert(!valid_report(r));
        r.installed = r.bundle = 1;
        assert(!valid_report(r));
        std::strcpy(r.packages[0], "/var/cache/xypm/incoming/a.xpk");
        assert(valid_report(r));
        r.bundle = 0;
        assert(!valid_report(r));
        r.bundle = 1;
        r.installed = 2;
        assert(!valid_report(r));
        r.installed = 1;
        r.count = max_packages + 1;
        assert(!valid_report(r));
        r.count = 1;
        for (const auto* path : {"/usr/bin/tool", "/var/cache/xypm/incoming/",
                                 "/var/cache/xypm/incoming/../x", "/var/cache/xypm/incoming/aux.xpk"}) {
            std::strcpy(r.packages[0], path);
            assert(!valid_report(r));
        }
        char* name = r.packages[0] + sizeof(incoming) - 1;
        std::memset(name, 'x', sizeof(r.packages[0]) - (sizeof(incoming) - 1));
        assert(!valid_report(r));
        name[127] = 0;
        assert(valid_report(r));
        std::puts("PASS boot_install: bounded reports and incoming paths");
    }
    {
        // Exercise the actual reader at the guest's large-payload size. Both
        // admission hashing and installation must issue one full transport
        // read per shared window, followed by an arbitrary final short block.
        fixture f((40u << 20) + 333);
        source input;
        assert(input.prepare(f.adapter()) && input.file_backed());
        constexpr u32 window = user::boot_payload::read_chunk;
        assert(window % 512 == 0 && window <= file::request_data_size &&
               window <= file::response_data_size);
        const usize windows = (f.file.size() + window - 1) / window;
        assert(f.requests.size() == windows && f.reads == windows);
        assert(f.opened == 1 && f.closed == 0);
        for (usize i = 0; i < windows; ++i) {
            const usize offset = i * window;
            const u32 count = static_cast<u32>(std::min<usize>(window, f.file.size() - offset));
            assert(f.requests[i].offset == offset && f.requests[i].count == count);
        }
        u8 buffer[window]{};
        sha256 copied_hash;
        usize offset = 0;
        while (offset < f.file.size()) {
            const u32 count = static_cast<u32>(std::min<usize>(sizeof(buffer), f.file.size() - offset));
            const u32 before = f.reads;
            assert(input.read(offset, buffer, count));
            assert(f.reads == before + 1);
            assert(f.requests.back().offset == offset && f.requests.back().count == count);
            assert(!std::memcmp(buffer, f.file.data() + offset, count));
            copied_hash.update(buffer, count);
            offset += count;
        }
        assert(f.reads == 2 * windows && offset == f.file.size());
        assert(f.requests.back().count == f.file.size() % window);
        u8 copied_digest[32]{}, admitted_digest[32]{};
        copied_hash.finish(copied_digest);
        assert(input.digest(admitted_digest));
        assert(!std::memcmp(copied_digest, f.memory.data() + 32, 32));
        assert(!std::memcmp(admitted_digest, copied_digest, 32));
        // Larger, unaligned caller requests still split without dropping bytes.
        u8 crossing[2 * window + 17]{};
        const u32 before = f.reads;
        assert(input.read(511, crossing, sizeof(crossing)));
        assert(f.reads == before + 3);
        assert(!std::memcmp(crossing, f.file.data() + 511, sizeof(crossing)));
        assert(input.close() && f.closed == 1);
        std::printf("PASS boot_payload_source: %zu bytes, %zu single-read windows per pass, %u-byte tail\n",
                    f.file.size(), windows, f.requests[windows - 1].count);
    }
    {
        fixture f;
        f.short_limit = 71;
        source input;
        assert(input.prepare(f.adapter()) && input.file_backed() && input.is_bundle());
        assert(input.size() == static_cast<i64>(f.file.size()));
        assert(f.opened == 1 && f.closed == 0 && f.largest <= user::boot_payload::read_chunk);
        u8 bytes[1025]{};
        assert(input.read(511, bytes, sizeof(bytes)));
        assert(!std::memcmp(bytes, f.file.data() + 511, sizeof(bytes)));
        assert(input.read(f.file.size(), bytes, 0));
        assert(!input.read(f.file.size(), bytes, 1));
        assert(!input.read(~u64{0} - 20, bytes, 30));
        assert(!input.read(0, nullptr, 1));
        u8 digest[32]{};
        assert(input.digest(digest) && !std::memcmp(digest, f.memory.data() + 32, 32));
        assert(input.close() && f.closed == 1 && input.close());
        assert(!input.prepare(f.adapter()) && f.opened == 1);
        assert(!input.read(0, bytes, 1));
        assert(input.is_bundle() && input.digest(digest));
    }
    for (u32 offset : {8u, 12u, 24u, 28u, 64u, 127u}) {
        fixture f;
        f.memory[offset] ^= 0x40;
        source input;
        assert(!input.prepare(f.adapter()) && input.size() < 0 && !f.opened && !f.closed);
    }
    for (u64 size : {u64{0}, u64{0xffffffffu}, u64{1} << 32, ~u64{0}}) {
        fixture f;
        f.little(16, size, 8);
        source input;
        assert(!input.prepare(f.adapter()) && !f.opened);
    }
    {
        fixture f;
        f.memory.push_back(0);
        source input;
        assert(!input.prepare(f.adapter()) && !f.opened);
    }
    for (int failure = 1; failure <= 3; ++failure) {
        fixture f;
        f.read_failure = failure;
        source input;
        assert(!input.prepare(f.adapter()) && input.size() < 0 && f.closed == 1);
        assert(input.close() && f.closed == 1);
    }
    {
        fixture f;
        f.file.back() ^= 0x80;
        source input;
        assert(!input.prepare(f.adapter()) && f.closed == 1);
        u8 digest[32]{};
        assert(!input.digest(digest));
    }
    {
        fixture f;
        f.wrong_size = true;
        source input;
        assert(!input.prepare(f.adapter()) && f.closed == 1 && !f.reads);
    }
    {
        fixture f;
        f.fail_pin = true;
        source input;
        assert(!input.prepare(f.adapter()) && !f.opened && !f.closed);
    }
    {
        fixture f;
        f.fail_pin_with_handle = true;
        source input;
        assert(!input.prepare(f.adapter()) && f.opened == 1 && f.closed == 1);
    }
    {
        fixture f;
        f.fail_close = true;
        source input;
        assert(input.prepare(f.adapter()) && !input.close() && f.closed == 1);
    }
    {
        fixture f;
        f.memory = f.file;
        f.short_limit = 17;
        source input;
        assert(input.prepare(f.adapter()) && !input.file_backed() && input.is_bundle());
        u8 bytes[129]{};
        assert(input.read(511, bytes, sizeof(bytes)));
        assert(!std::memcmp(bytes, f.memory.data() + 511, sizeof(bytes)));
        assert(input.close() && !f.opened);
    }
    {
        fixture f;
        f.memory.clear();
        source input;
        assert(input.prepare(f.adapter()) && input.size() == 0 && input.close());
    }
    std::puts("PASS boot_payload_source: pinned bounded reads, reference rejection, SHA binding, release and legacy RAM");
}
