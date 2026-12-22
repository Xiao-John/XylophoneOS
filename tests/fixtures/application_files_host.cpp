// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "storage/application_files.hpp"
#include <array>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <vector>

using namespace xos;
namespace av = xos::user::application_volume;
namespace {
using block = std::array<u8, av::block_bytes>;
struct disk {
    std::map<u64, block> live, durable;
    u32 writes = 0, flushes = 0, fail_flush = 0;
    bool persist_on_failure = false;
    av::block_io io() {
        return {this, 4096,
            [](void* context, u64 index, u8* out) {
                auto& self = *static_cast<disk*>(context);
                if (index >= 4096) return false;
                auto found = self.live.find(index);
                if (found == self.live.end()) std::memset(out, 0, av::block_bytes);
                else std::memcpy(out, found->second.data(), av::block_bytes);
                return true;
            },
            [](void* context, u64 index, const u8* in) {
                auto& self = *static_cast<disk*>(context);
                if (index >= 4096) return false;
                ++self.writes;
                std::memcpy(self.live[index].data(), in, av::block_bytes);
                return true;
            },
            [](void* context) {
                auto& self = *static_cast<disk*>(context);
                const bool failed = ++self.flushes == self.fail_flush;
                if (!failed || self.persist_on_failure) self.durable = self.live;
                return !failed;
            }};
    }
    void crash() { live = durable; fail_flush = 0; persist_on_failure = false; }
};
constexpr av::principal owner{1000, 10}, group{2000, 10}, stranger{3000, 20};
constexpr u8 uuid[16]{1, 2, 3};
u64 next_transaction(const av::volume& volume) { return volume.current()->transaction_id + 1; }
struct fixture {
    disk device;
    av::volume volume{device.io()};
    std::unique_ptr<av::file_store> files = std::make_unique<av::file_store>(volume);
    fixture() {
        assert(volume.format(uuid) == av::status::ok);
        assert(files->initialize(owner, 0770, 1) == av::status::ok);
    }
    u64 create(const char* name, u32 mode = 0640) {
        u64 id = 0;
        assert(files->create(name, owner, mode, next_transaction(volume), id) == av::status::ok);
        return id;
    }
};

void files_and_permissions() {
    fixture test;
    const u64 id = test.create("alpha");
    u64 denied_id = 99;
    const u32 before = test.device.writes;
    assert(test.files->create("secret", stranger, 0600, next_transaction(test.volume), denied_id) == av::status::denied);
    assert(denied_id == 0 && before == test.device.writes);
    const u64 far = (u64{1} << 32) + av::block_bytes - 2;
    const u8 text[]{'x', 'y', 'z', 'w'};
    assert(test.files->write(id, group, far, text, sizeof(text), next_transaction(test.volume)) == av::status::denied);
    assert(test.files->write(id, owner, far, text, sizeof(text), next_transaction(test.volume)) == av::status::ok);
    u8 output[16]; u32 actual = 0;
    std::memset(output, 0xff, sizeof(output));
    assert(test.files->read(id, group, far - 4, output, 8, actual) == av::status::ok && actual == 8);
    for (u32 i = 0; i < 4; ++i) assert(output[i] == 0);
    assert(std::memcmp(output + 4, text, 4) == 0);
    assert(test.files->read(id, stranger, far, output, 4, actual) == av::status::denied && actual == 0);
    assert(test.files->chmod(id, group, 0666, next_transaction(test.volume)) == av::status::denied);
    assert(test.files->chmod(id, owner, 0600, next_transaction(test.volume)) == av::status::ok);
    assert(test.files->read(id, group, far, output, 4, actual) == av::status::denied);
    assert(test.files->truncate(id, owner, far + 1, next_transaction(test.volume)) == av::status::ok);
    assert(test.files->truncate(id, owner, far + 4, next_transaction(test.volume)) == av::status::ok);
    assert(test.files->read(id, owner, far, output, 4, actual) == av::status::ok && actual == 4);
    assert(output[0] == 'x' && output[1] == 0 && output[2] == 0 && output[3] == 0);
    assert(test.files->rename("alpha", "renamed", owner, false, next_transaction(test.volume)) == av::status::ok);
    av::file_info info;
    assert(test.files->stat("alpha", owner, info) == av::status::not_found);
    assert(test.files->stat("renamed", owner, info) == av::status::ok && info.object_id == id && info.size == far + 4);
    test.device.crash();
    assert(test.files->recover() == av::status::ok);
    assert(test.files->stat("renamed", owner, info) == av::status::ok && info.object_id == id && info.mode == 0600);
    assert(test.files->read(id, owner, far, output, 4, actual) == av::status::ok && output[0] == 'x' && output[1] == 0);
    const u64 replacement = test.create("replacement");
    assert(test.files->rename("replacement", "renamed", owner, false, next_transaction(test.volume)) == av::status::exists);
    assert(test.files->rename("replacement", "renamed", owner, true, next_transaction(test.volume)) == av::status::ok);
    assert(test.files->stat("renamed", owner, info) == av::status::ok && info.object_id == replacement);
    assert(test.files->read(id, owner, 0, output, 4, actual) == av::status::not_found);
    assert(test.files->unlink("renamed", owner, next_transaction(test.volume)) == av::status::ok);
    test.device.crash();
    assert(test.files->recover() == av::status::ok);
    assert(test.create("renamed") > replacement);
    std::puts("APPLICATION_FILES_IDENTITY_PERMISSION_SPARSE_PASS");
}

void bounded_admission() {
    fixture test;
    const u64 id = test.create("budget");
    std::vector<u8> data(128 * 1024, 0x5a); // Actual data now exceeds the old 96 KiB inline limit.
    assert(test.files->write(id, owner, 0, data.data(), data.size(), next_transaction(test.volume)) == av::status::ok);
    u32 before = test.device.writes;
    std::vector<u8> oversized(4096 * av::block_bytes, 0x6b);
    assert(test.files->write(id, owner, data.size(), oversized.data(), oversized.size(),
                             next_transaction(test.volume)) == av::status::no_space);
    assert(test.files->write(id, owner, ~u64{0}, data.data(), 1, next_transaction(test.volume)) == av::status::invalid);
    assert(before == test.device.writes);
    assert(test.files->truncate(id, owner, 0, next_transaction(test.volume)) == av::status::ok);
    assert(test.files->write(id, owner, (u64{1} << 40), data.data(), 1, next_transaction(test.volume)) == av::status::ok);
    for (u32 i = 1; i < av::max_files; ++i) {
        char name[16]; std::snprintf(name, sizeof(name), "file_%u", i); test.create(name);
    }
    before = test.device.writes; u64 result = 99;
    assert(test.files->create("overflow", owner, 0600, next_transaction(test.volume), result) == av::status::no_space);
    assert(before == test.device.writes && result == 0);
    av::file_info listing[av::max_files]; u32 count = 99;
    listing[0].object_id = 987;
    assert(test.files->list(owner, listing, 1, count) == av::status::no_space && count == 0 && listing[0].object_id == 987);
    assert(test.files->list(owner, listing, av::max_files, count) == av::status::ok && count == av::max_files);
    std::puts("APPLICATION_FILES_BOUNDED_ADMISSION_PASS");
}

void atomic_publication() {
    for (u32 boundary = 1; boundary <= 2; ++boundary) for (bool persisted : {false, true}) {
        fixture test;
        const u64 old = test.create("destination");
        const u64 replacement = test.create("replacement");
        test.device.fail_flush = test.device.flushes + boundary;
        test.device.persist_on_failure = persisted;
        const auto result = test.files->rename("replacement", "destination", owner, true, next_transaction(test.volume));
        assert(result == (boundary == 1 ? av::status::not_committed : av::status::outcome_unknown));
        av::file_info info;
        assert(test.files->stat("destination", owner, info) == av::status::recovery_required);
        test.device.crash();
        assert(test.files->recover() == av::status::ok);
        assert(test.files->stat("destination", owner, info) == av::status::ok);
        assert(info.object_id == (boundary == 2 && persisted ? replacement : old));
        assert(test.files->stat("replacement", owner, info) == (boundary == 2 && persisted ? av::status::not_found : av::status::ok));
    }
    fixture test;
    auto other = std::make_unique<av::file_store>(test.volume);
    assert(other->recover() == av::status::ok);
    test.create("new");
    u64 result = 0;
    assert(other->create("stale", owner, 0600, next_transaction(test.volume), result) == av::status::recovery_required);
    assert(other->recover() == av::status::ok);
    assert(other->create("current", owner, 0600, next_transaction(test.volume), result) == av::status::ok);
    std::puts("APPLICATION_FILES_ATOMIC_RECOVERY_PASS cuts=4");
}

void invalid_catalog() {
    fixture test;
    test.create("one"); test.create("two");
    std::vector<u8> snapshot(av::max_snapshot_bytes); u64 length = 0;
    assert(test.volume.read_snapshot(snapshot.data(), snapshot.size(), length) == av::status::ok);
    // Duplicate a persistent object identity inside a correctly sealed root.
    std::memcpy(snapshot.data() + 64 + 152, snapshot.data() + 64, 8);
    const auto root = *test.volume.current();
    assert(test.volume.commit(root.sequence, root.transaction_id + 1, root.next_object_id,
                             snapshot.data(), length) == av::status::ok);
    assert(test.files->recover() == av::status::corrupt);
    std::puts("APPLICATION_FILES_MALFORMED_ROOT_PASS");
}
void open_object_lifetime() {
    fixture test;
    const u64 old = test.create("name");
    const u8 bytes[]{7, 8, 9};
    assert(test.files->write(old, owner, 0, bytes, sizeof(bytes), next_transaction(test.volume)) == av::status::ok);
    assert(test.files->retain(old, stranger, 4) == av::status::denied);
    assert(test.files->retain(old, owner, 6) == av::status::ok);
    assert(test.files->retain(old, owner, 4) == av::status::ok);
    const u64 replacement = test.create("replacement");
    assert(test.files->rename("replacement", "name", owner, true, next_transaction(test.volume)) == av::status::ok);
    av::file_info info{};
    assert(test.files->stat("name", owner, info) == av::status::ok && info.object_id == replacement);
    assert(test.files->stat_id(old, info) == av::status::ok && !info.name[0]);
    av::file_info listing[av::max_files]; u32 count = 0;
    assert(test.files->list(owner, listing, av::max_files, count) == av::status::ok && count == 1);
    u8 out[3]{}; u32 actual = 0;
    assert(test.files->read(old, owner, 0, out, sizeof(out), actual) == av::status::ok && actual == 3);
    assert(std::memcmp(out, bytes, 3) == 0);
    assert(test.files->release(old, next_transaction(test.volume)) == av::status::ok);
    assert(test.files->retained());
    assert(test.files->write(old, owner, 1, bytes, 1, next_transaction(test.volume)) == av::status::ok);
    assert(test.files->release(old, next_transaction(test.volume)) == av::status::ok);
    assert(!test.files->retained() && test.files->stat_id(old, info) == av::status::not_found);
    assert(test.files->release(old, next_transaction(test.volume)) == av::status::invalid);
    assert(test.files->retain(replacement, owner, 6) == av::status::ok);
    assert(test.files->unlink("name", owner, next_transaction(test.volume)) == av::status::ok);
    assert(test.files->list(owner, nullptr, 0, count) == av::status::ok && count == 0);
    test.device.crash();
    assert(test.files->recover() == av::status::ok && !test.files->retained());
    assert(test.files->stat_id(replacement, info) == av::status::not_found);
    assert(test.create("name") > replacement);
    std::puts("APPLICATION_FILES_OPEN_LIFETIME_PASS");
}

void orphan_close_failure() {
    for (u32 boundary = 1; boundary <= 2; ++boundary) {
        fixture test;
        const u64 id = test.create("held");
        assert(test.files->retain(id, owner, 4) == av::status::ok);
        assert(test.files->unlink("held", owner, next_transaction(test.volume)) == av::status::ok);
        test.device.fail_flush = test.device.flushes + boundary;
        assert(test.files->release(id, next_transaction(test.volume)) ==
            (boundary == 1 ? av::status::not_committed : av::status::outcome_unknown));
        assert(test.files->retained());
        test.device.crash();
        assert(test.files->recover() == av::status::ok);
        av::file_info info{};
        assert(test.files->stat_id(id, info) == av::status::not_found && !test.files->retained());
    }
    std::puts("APPLICATION_FILES_ORPHAN_RECOVERY_PASS cuts=2");
}
}
int main() {
    files_and_permissions(); bounded_admission(); atomic_publication(); invalid_catalog();
    open_object_lifetime(); orphan_close_failure();
    std::puts("APPLICATION_FILES_HOST_PASS");
}
