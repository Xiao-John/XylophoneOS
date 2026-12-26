// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Production paged file storage; callbacks model volatile/durable block media.
#include "storage/application_files.hpp"
#include <xos/fault_sha256.hpp>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <vector>

using namespace xos;
namespace av = xos::user::application_volume;
namespace {
unsigned checks = 0;
void need(bool condition, const char* reason) {
    ++checks;
    if (!condition) { std::fprintf(stderr, "FAIL %s\n", reason); std::exit(1); }
}
u64 get(const u8* bytes, unsigned width = 8) {
    u64 value = 0;
    for (unsigned i = 0; i < width; ++i) value |= u64(bytes[i]) << (8 * i);
    return value;
}
void put(u8* bytes, u64 value, unsigned width = 8) {
    for (unsigned i = 0; i < width; ++i) bytes[i] = static_cast<u8>(value >> (8 * i));
}
using block = std::array<u8, av::block_bytes>;
struct disk {
    u64 blocks;
    std::map<u64, block> live, durable;
    std::set<u64> protected_blocks;
    u32 reads = 0;
    u64 writes = 0, flushes = 0, fail_write = 0, fail_flush = 0, fail_read_block = ~u64{0};
    bool persist_failure = false;
    explicit disk(u64 count) : blocks(count) {}
    av::block_io io() {
        return {this, blocks,
            [](void* context, u64 index, u8* output) {
                auto& self = *static_cast<disk*>(context);
                ++self.reads;
                if (index >= self.blocks || index == self.fail_read_block) return false;
                const auto found = self.live.find(index);
                if (found == self.live.end()) std::memset(output, 0, av::block_bytes);
                else std::memcpy(output, found->second.data(), av::block_bytes);
                return true;
            },
            [](void* context, u64 index, const u8* input) {
                auto& self = *static_cast<disk*>(context);
                need(index < self.blocks, "every write is inside the delegated volume region");
                need(!self.protected_blocks.count(index), "candidate never overwrites current durable metadata or data");
                const bool failed = ++self.writes == self.fail_write;
                if (!failed || self.persist_failure) {
                    std::memcpy(self.live[index].data(), input, av::block_bytes);
                    if (failed && self.persist_failure) self.durable[index] = self.live[index];
                }
                return !failed;
            },
            [](void* context) {
                auto& self = *static_cast<disk*>(context);
                const bool failed = ++self.flushes == self.fail_flush;
                if (!failed || self.persist_failure) self.durable = self.live;
                return !failed;
            }};
    }
    void crash() {
        live = durable; fail_write = fail_flush = 0; fail_read_block = ~u64{0};
        persist_failure = false; protected_blocks.clear();
    }
};
constexpr av::principal owner{1000, 10};
constexpr u8 uuid[16]{3, 4, 5};
struct fixture {
    disk device;
    av::volume volume;
    std::unique_ptr<av::file_store> files;
    explicit fixture(u64 blocks = av::data_region_begin + 2048)
        : device(blocks), volume(device.io()), files(std::make_unique<av::file_store>(volume)) {
        need(volume.format(uuid) == av::status::ok, "format metadata-only blank volume");
        need(files->initialize(owner, 0700, 1) == av::status::ok, "initialize a versioned on-disk data region");
        need(volume.current()->data_block == av::data_region_begin && volume.current()->data_blocks == blocks - av::data_region_begin,
             "partition geometry is published in the checkpoint");
    }
    u64 transaction() const { return volume.current()->transaction_id + 1; }
    u64 create(const char* name) {
        device.protected_blocks.clear(); u64 id = 0;
        need(files->create(name, owner, 0600, transaction(), id) == av::status::ok, "create persistent object");
        return id;
    }
    std::vector<u8> snapshot() {
        std::vector<u8> output(av::max_snapshot_bytes); u64 length = 0;
        need(volume.read_snapshot(output.data(), output.size(), length) == av::status::ok, "read validated metadata root");
        output.resize(static_cast<size_t>(length)); return output;
    }
    u32 protect() {
        device.protected_blocks.clear();
        const auto root = *volume.current();
        auto bytes = snapshot();
        need(get(bytes.data() + 8, 4) == 3, "catalog v3 separates page data from root");
        const u32 count = static_cast<u32>(get(bytes.data() + 12, 4));
        const auto* bitmap = bytes.data() + 64 + count * 152;
        u32 allocated = 0;
        for (u64 i = 0; i < root.data_blocks; ++i) if (bitmap[i / 8] & (1u << (i % 8))) {
            device.protected_blocks.insert(root.data_block + i); ++allocated;
        }
        device.protected_blocks.insert((root.sequence - 1) & 1);
        for (u64 i = 0; i < (root.snapshot_bytes + av::block_bytes - 1) / av::block_bytes; ++i)
            device.protected_blocks.insert(root.snapshot_block + i);
        return allocated;
    }
    u64 first_data() {
        const auto bytes = snapshot();
        u64 index = get(bytes.data() + 64 + 112);
        for (unsigned depth = 0; depth < 9; ++depth) index = get(device.live.at(index).data() + 64);
        return index;
    }
};

void capacity_and_reclamation() {
    fixture test; const u64 id = test.create("large");
    constexpr u32 bytes = 3 * 1024 * 1024;
    std::vector<u8> data(bytes), output(bytes);
    u32 actual = 0, allocated = 0;
    for (u32 round = 0; round < 3; ++round) {
        for (u32 i = 0; i < bytes; ++i) data[i] = static_cast<u8>((i * 17u + round * 29u) % 251u);
        test.protect(); const u64 flushes = test.device.flushes;
        need(test.files->write(id, owner, 0, data.data(), bytes, test.transaction()) == av::status::ok,
             "atomic write supports three MiB of actual content, repeatedly");
        need(test.device.flushes == flushes + 2, "data/index/root share first flush, checkpoint uses second flush");
        const u32 used = test.protect();
        if (round) need(used == allocated, "replaced physical pages and index nodes are reclaimed");
        allocated = used;
        need(test.volume.current()->snapshot_bytes < 4096, "multi-MiB data is not embedded in the checkpoint snapshot");
        test.device.crash();
        need(test.files->recover() == av::status::ok, "reopen and validate full tree and allocation bitmap");
        const u32 before = test.device.reads;
        need(test.files->read(id, owner, 0, output.data(), bytes, actual) == av::status::ok &&
             actual == bytes && output == data, "every byte of committed multi-MiB content survives recovery");
        const u32 full_reads = test.device.reads - before;
        auto crossing_reads = [&](u32 boundary) {
            u8 pair[2]{};
            const u32 start = test.device.reads;
            need(test.files->read(id, owner, boundary - 1, pair, 2, actual) == av::status::ok &&
                 actual == 2 && !std::memcmp(pair, data.data() + boundary - 1, 2), "unaligned two-page read");
            return test.device.reads - start;
        };
        const u32 same_leaf = crossing_reads(av::block_bytes);
        const u32 next_leaf = crossing_reads(64 * av::block_bytes);
        std::fprintf(stderr, "APPLICATION_PAGED_READS full_3mib=%u same_leaf=%u next_leaf=%u\n",
                     full_reads, same_leaf, next_leaf);
        need(full_reads == allocated, "one read per allocated index and data block for the whole file");
        need(same_leaf == 11 && next_leaf == 12, "adjacent pages revalidate only newly entered index nodes");
    }
    const u64 far = (u64{1} << 40) + av::block_bytes - 2;
    const u8 sparse[]{4, 5, 6, 7}; test.protect();
    need(test.files->write(id, owner, far, sparse, sizeof(sparse), test.transaction()) == av::status::ok,
         "64-bit sparse offset crosses two data pages beyond one TiB");
    u8 small[8]{};
    need(test.files->read(id, owner, far - 4, small, sizeof(small), actual) == av::status::ok && actual == 8 &&
         !small[0] && !small[1] && !small[2] && !small[3] && !std::memcmp(small + 4, sparse, 4),
         "holes are zero and only populated sparse pages are allocated");
    test.protect();
    need(test.files->truncate(id, owner, far + 1, test.transaction()) == av::status::ok, "COW truncate removes later pages and zeros tail");
    test.protect();
    need(test.files->truncate(id, owner, far + 4, test.transaction()) == av::status::ok, "sparse extension allocates no payload");
    need(test.files->read(id, owner, far, small, 4, actual) == av::status::ok && small[0] == 4 &&
         !small[1] && !small[2] && !small[3], "truncated bytes never reappear on extension");
    const auto writes = test.device.writes;
    need(test.files->write(id, owner, 0, data.data(), bytes, test.volume.current()->transaction_id) == av::status::conflict &&
         test.device.writes == writes, "transaction conflict is rejected before staging data");
    std::vector<u8> oversized(8 * 1024 * 1024, 0x5a);
    need(test.files->write(id, owner, 0, oversized.data(), static_cast<u32>(oversized.size()), test.transaction()) == av::status::no_space &&
         test.device.writes == writes, "whole-operation physical reservation precedes every disk write");
    test.protect();
    need(test.files->retain(id, owner, 6) == av::status::ok &&
         test.files->unlink("large", owner, test.transaction()) == av::status::ok,
         "open unlinked large object keeps its durable pages");
    test.protect();
    need(test.files->release(id, test.transaction()) == av::status::ok, "last close publishes large orphan reclamation");
    need(!test.protect(), "last close frees every index and data block in the new root");
    const u64 replacement = test.create("large"); need(replacement > id, "persistent object IDs are never recycled");
    test.protect();
    need(test.files->write(replacement, owner, 0, data.data(), bytes, test.transaction()) == av::status::ok,
         "freed physical capacity accepts a new large file");
    need(sizeof(av::file_store) < 256 * 1024, "working metadata memory does not scale with stored file bytes");
    std::puts("APPLICATION_PAGED_CAPACITY_PASS bytes=3145728 rewrites=3 sparse=1TiB pool=8MiB");
}

void sparse_read_path() {
    fixture test; const u64 id = test.create("sparse");
    constexpr u64 boundary = u64{1} << 40;
    constexpr u32 gap = 64 * av::block_bytes;
    std::vector<u8> expected(gap + 2), output(gap + 2, 0xff);
    expected.front() = 1; expected.back() = 2;
    need(test.files->write(id, owner, boundary - 1, &expected.front(), 1, test.transaction()) == av::status::ok &&
         test.files->write(id, owner, boundary + gap, &expected.back(), 1, test.transaction()) == av::status::ok,
         "write on both sides of a missing leaf at a high radix boundary");
    const u64 root = get(test.snapshot().data() + 64 + 112);
    u32 actual = 0;
    need(test.files->read(id, owner, boundary - 1, output.data(), gap + 2, actual) == av::status::ok &&
         actual == gap + 2 && output == expected, "skip a missing subtree and resume at the next leaf");
    test.device.live.at(root)[64] ^= 1;
    need(test.files->read(id, owner, boundary + gap, output.data(), 1, actual) == av::status::corrupt &&
         actual == 0, "new request rechecks index integrity even within the previous leaf");
}

void failure_boundaries() {
    struct cut { u32 write, flush; bool persisted; };
    const cut cuts[]{{1, 0, false}, {2, 0, true}, {11, 0, false}, {12, 0, false}, {12, 0, true},
                     {0, 1, false}, {0, 1, true}, {0, 2, false}, {0, 2, true}};
    for (const auto fault : cuts) {
        fixture test; const u64 id = test.create("atomic");
        std::array<u8, av::block_bytes> old{}, changed{}, output{}; old.fill(0x41); changed.fill(0x62);
        need(test.files->write(id, owner, 0, old.data(), old.size(), test.transaction()) == av::status::ok, "establish old durable file");
        test.protect(); const u64 old_sequence = test.volume.current()->sequence;
        test.device.persist_failure = fault.persisted;
        if (fault.write) test.device.fail_write = test.device.writes + fault.write;
        if (fault.flush) test.device.fail_flush = test.device.flushes + fault.flush;
        const bool header_attempted = fault.write == 12 || fault.flush == 2;
        const auto result = test.files->write(id, owner, 0, changed.data(), changed.size(), test.transaction());
        need(result == (header_attempted ? av::status::outcome_unknown : av::status::not_committed),
             "fault reports whether a checkpoint publication was attempted");
        u32 actual = 0;
        need(test.files->read(id, owner, 0, output.data(), output.size(), actual) == av::status::recovery_required,
             "failed staging/publication requires recovery before use");
        test.device.crash();
        need(test.files->recover() == av::status::ok, "recover one complete root after persistence cut");
        need(test.files->read(id, owner, 0, output.data(), output.size(), actual) == av::status::ok && actual == output.size(),
             "read recovered data through the actual index");
        const bool newer = header_attempted && fault.persisted;
        need(output == (newer ? changed : old) && test.volume.current()->sequence == old_sequence + (newer ? 1 : 0),
             "no mixed old/new data and no silent rollback of a persisted header");
    }
    std::puts("APPLICATION_PAGED_FAILURE_PASS cuts=9");
}

void corruption_and_geometry() {
    for (unsigned fault = 0; fault < 4; ++fault) {
        fixture test; const u64 id = test.create("checked");
        const u8 bytes[]{1, 2, 3};
        need(test.files->write(id, owner, 0, bytes, sizeof(bytes), test.transaction()) == av::status::ok, "publish checked file");
        if (fault == 0) test.device.live[test.first_data()][0] ^= 1;
        else if (fault == 1) test.device.fail_read_block = test.first_data();
        else if (fault == 2) {
            auto snapshot = test.snapshot();
            snapshot.back() ^= 0x80; // Sealed but unreachable allocation bit.
            const auto root = *test.volume.current();
            need(test.volume.commit(root.sequence, root.transaction_id + 1, root.next_object_id,
                                    snapshot.data(), snapshot.size()) == av::status::ok, "seal an invalid bitmap under a valid volume root");
        } else {
            const auto root = *test.volume.current();
            auto& header = test.device.live[(root.sequence - 1) & 1];
            put(header.data() + 152, 2); // A valid checksum must not hide overlapping geometry.
            sha256 hash; hash.update(header.data(), av::block_bytes - 32); hash.finish(header.data() + av::block_bytes - 32);
        }
        need(test.files->recover() == (fault == 1 ? av::status::io_error : av::status::corrupt),
             "payload, read error, bitmap or sealed geometry failure never falls back to an old file root");
    }
    std::puts("APPLICATION_PAGED_CORRUPTION_PASS cases=4");
}

void legacy_export() {
    for (u32 version : {1u, 2u}) {
        disk device(2048); av::volume volume(device.io());
        auto files = std::make_unique<av::file_store>(volume);
        need(volume.format(uuid) == av::status::ok, "format original metadata-only schema");
        std::vector<u8> root(64 + 112 + 16 + av::block_bytes);
        std::memcpy(root.data(), "XOSFILE1", 8); put(root.data() + 8, version, 4);
        put(root.data() + 12, 1, 4); put(root.data() + 16, 1, 4);
        put(root.data() + 20, owner.uid, 4); put(root.data() + 24, owner.gid, 4); put(root.data() + 28, 0700, 4);
        auto* file = root.data() + 64; const u64 far = (u64{1} << 32) + 5;
        put(file, 1); put(file + 8, far + 3); put(file + 16, 1);
        put(file + 24, owner.uid, 4); put(file + 28, owner.gid, 4); put(file + 32, 0600, 4);
        put(file + 36, 3, 4); std::memcpy(file + 40, "old", 3);
        auto* page = file + 112; put(page, 1); put(page + 8, far / av::block_bytes);
        std::memcpy(page + 16 + far % av::block_bytes, "old", 3);
        need(volume.commit(1, 1, 2, root.data(), root.size()) == av::status::ok, "write genuine v1/v2 inline catalog");
        const auto writes = device.writes;
        need(files->recover() == av::status::ok && device.writes == writes, "legacy catalog recovery is read-only");
        av::file_info info{};
        need(files->stat("old", owner, info) == av::status::ok && info.object_id == 1 && info.size == far + 3,
             "legacy identities, logical lengths and permissions remain exportable");
        u8 output[4]{}; u32 actual = 0;
        need(files->read(1, owner, far - 1, output, 4, actual) == av::status::ok && actual == 4 &&
             !output[0] && !std::memcmp(output + 1, "old", 3), "read old sparse content without reinterpretation");
        need(files->write(1, owner, 0, output, 1, 2) == av::status::invalid &&
             files->chmod(1, owner, 0644, 2) == av::status::invalid &&
             files->unlink("old", owner, 2) == av::status::invalid && device.writes == writes,
             "legacy data is never silently converted or overwritten");
    }
    std::puts("APPLICATION_PAGED_LEGACY_READ_ONLY_PASS versions=1,2");
}
}
int main() {
    capacity_and_reclamation(); sparse_read_path(); failure_boundaries(); corruption_and_geometry(); legacy_export();
    std::printf("APPLICATION_PAGED_HOST_PASS checks=%u\n", checks);
}
