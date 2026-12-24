// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Sparse volatile/durable device around the production application-volume core.
#include "storage/application_volume.hpp"
#include <xos/fault_sha256.hpp>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <vector>

using namespace xos;
namespace av = xos::user::application_volume;
namespace {
unsigned checks = 0;
const u8 uuid[16] = {0x46, 0x32, 0x36, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13};
using block = std::array<u8, av::block_bytes>;
void require(bool condition, const char* message) {
    ++checks;
    if (!condition) { std::fprintf(stderr, "FAIL %s\n", message); std::exit(1); }
}
void expect(av::status actual, av::status expected, const char* message) {
    ++checks;
    if (actual != expected) {
        std::fprintf(stderr, "FAIL %s: actual=%s expected=%s\n", message,
                     av::status_name(actual), av::status_name(expected));
        std::exit(1);
    }
}
struct device {
    u64 blocks = 128;
    std::map<u64, block> working, durable;
    unsigned reads = 0, writes = 0, flushes = 0;
    unsigned fail_write = 0, fail_flush = 0;
    u64 fail_read_block = ~u64{0};
    u32 failed_write_bytes = 0;
    bool persist_failure = false;

    static bool read(void* context, u64 offset, u8* output) {
        auto& d = *static_cast<device*>(context);
        require(offset < d.blocks, "read block stays within u64 volume extent");
        ++d.reads;
        if (offset == d.fail_read_block) return false;
        const auto found = d.working.find(offset);
        if (found == d.working.end()) std::memset(output, 0, av::block_bytes);
        else std::memcpy(output, found->second.data(), av::block_bytes);
        return true;
    }
    static bool write(void* context, u64 offset, const u8* input) {
        auto& d = *static_cast<device*>(context);
        require(offset < d.blocks, "write block stays within u64 volume extent");
        if (++d.writes == d.fail_write) {
            if (d.failed_write_bytes) std::memcpy(d.working[offset].data(), input, d.failed_write_bytes);
            if (d.persist_failure) d.durable = d.working;
            return false;
        }
        std::memcpy(d.working[offset].data(), input, av::block_bytes);
        return true;
    }
    static bool flush(void* context) {
        auto& d = *static_cast<device*>(context);
        if (++d.flushes == d.fail_flush) {
            if (d.persist_failure) d.durable = d.working;
            return false;
        }
        d.durable = d.working;
        return true;
    }
    av::block_io io() { return {this, blocks, read, write, flush}; }
    void cold_reset() {
        working = durable;
        fail_write = fail_flush = 0;
        fail_read_block = ~u64{0};
        failed_write_bytes = 0;
        persist_failure = false;
    }
};

std::vector<u8> payload(u64 length, u8 seed) {
    std::vector<u8> result(length);
    for (u64 i = 0; i < length; ++i) result[i] = u8(seed + i * 19 + i / 251);
    return result;
}
void verify_snapshot(av::volume& volume, const std::vector<u8>& bytes) {
    std::vector<u8> output(bytes.size() + 1, 0xcc);
    u64 length = ~u64{0};
    expect(volume.read_snapshot(output.data(), bytes.size(), length), av::status::ok, "read verified snapshot");
    require(length == bytes.size() && !std::memcmp(output.data(), bytes.data(), bytes.size()) &&
            output.back() == 0xcc, "exact snapshot bytes and output boundary");
}
void identity_and_admission() {
    device d; av::volume volume(d.io());
    expect(volume.recover(), av::status::unformatted, "blank headers distinguish unformatted");
    const u8 zero_uuid[16]{};
    expect(volume.format(zero_uuid), av::status::invalid, "zero UUID rejected");
    expect(volume.format(uuid), av::status::ok, "format blank device");
    require(volume.current() && volume.current()->sequence == 1 && volume.current()->next_object_id == 1 &&
            !std::memcmp(volume.current()->volume_uuid, uuid, sizeof(uuid)), "initial persistent identity");
    const auto bytes = payload(av::block_bytes + 17, 3);
    expect(volume.commit(1, 7, 50, bytes.data(), bytes.size()), av::status::ok, "commit snapshot");
    const auto writes = d.writes, flushes = d.flushes;
    expect(volume.commit(1, 7, 50, bytes.data(), bytes.size()), av::status::ok, "identical transaction is idempotent");
    expect(volume.commit(1, 7, 51, bytes.data(), bytes.size()), av::status::conflict, "same transaction different request rejected");
    expect(volume.commit(1, 8, 50, bytes.data(), bytes.size()), av::status::conflict, "stale expected sequence rejected");
    expect(volume.commit(2, 6, 50, bytes.data(), bytes.size()), av::status::conflict, "retired transaction rejected");
    expect(volume.commit(2, 8, 49, bytes.data(), bytes.size()), av::status::conflict, "object identity cannot regress");
    expect(volume.commit(2, 8, 50, bytes.data(), ~u64{0}), av::status::invalid, "u64 length overflow rejected before access");
    require(d.writes == writes && d.flushes == flushes, "replay and rejected admission cause no writes or flushes");
    d.cold_reset(); av::volume reopened(d.io());
    expect(reopened.recover(), av::status::ok, "cold recovery");
    require(reopened.current()->next_object_id == 50 && reopened.current()->sequence == 2 &&
            !std::memcmp(reopened.current()->volume_uuid, uuid, sizeof(uuid)), "UUID and allocation cursor survive recovery");
    verify_snapshot(reopened, bytes);
    expect(reopened.commit(1, 7, 50, bytes.data(), bytes.size()), av::status::ok, "idempotency survives recovery");
    expect(reopened.format(uuid), av::status::conflict, "format refuses an existing volume");

    device full; full.blocks = 3; av::volume small(full.io());
    expect(small.format(uuid), av::status::ok, "small volume format");
    const auto full_writes = full.writes, full_flushes = full.flushes;
    expect(small.commit(1, 1, 2, bytes.data(), bytes.size()), av::status::no_space, "ENOSPC before data publication");
    require(full.writes == full_writes && full.flushes == full_flushes && small.current(), "ENOSPC preserves live root and disk");
    std::puts("APPLICATION_VOLUME_IDENTITY_ADMISSION_PASS");
}

enum class stage { data, data_flush, header, header_flush };
void persistence_failures() {
    struct fault { stage point; bool durable; u32 write_bytes; bool new_root; };
    const fault faults[] = {
        {stage::data, false, 127, false},
        {stage::data_flush, false, 0, false},
        {stage::data_flush, true, 0, false},
        {stage::header, true, 128, false},
        {stage::header, true, av::block_bytes, true},
        {stage::header_flush, false, 0, false},
        {stage::header_flush, true, 0, true},
    };
    const auto old_bytes = payload(av::block_bytes + 17, 9);
    const auto new_bytes = payload(av::block_bytes + 71, 21);
    for (const auto& fault : faults) {
        device d; av::volume volume(d.io());
        expect(volume.format(uuid), av::status::ok, "fault setup format");
        expect(volume.commit(1, 7, 50, old_bytes.data(), old_bytes.size()), av::status::ok, "fault setup durable old root");
        d.persist_failure = fault.durable;
        d.failed_write_bytes = fault.write_bytes;
        if (fault.point == stage::data) d.fail_write = d.writes + 2;
        if (fault.point == stage::header) d.fail_write = d.writes + 3;
        if (fault.point == stage::data_flush) d.fail_flush = d.flushes + 1;
        if (fault.point == stage::header_flush) d.fail_flush = d.flushes + 2;
        const bool before_header = fault.point == stage::data || fault.point == stage::data_flush;
        expect(volume.commit(2, 9, 100, new_bytes.data(), new_bytes.size()),
               before_header ? av::status::not_committed : av::status::outcome_unknown,
               "commit failure distinguishes unpublished root from unknown outcome");
        require(!volume.current(), "failed commit locks root until recovery");
        const auto writes = d.writes, flushes = d.flushes;
        expect(volume.commit(2, 9, 100, new_bytes.data(), new_bytes.size()), av::status::recovery_required,
               "no implicit retry after failed commit");
        require(d.writes == writes && d.flushes == flushes, "locked commit does not touch storage");
        d.cold_reset(); av::volume recovered(d.io());
        expect(recovered.recover(), av::status::ok, "cold recovery after persistence boundary failure");
        require(recovered.current()->sequence == (fault.new_root ? 3u : 2u) &&
                recovered.current()->next_object_id == (fault.new_root ? 100u : 50u),
                "recovery selects complete old or new root with matching identity state");
        verify_snapshot(recovered, fault.new_root ? new_bytes : old_bytes);
    }
    std::puts("APPLICATION_VOLUME_PERSISTENCE_BOUNDARIES_PASS cases=7");
}

void rehash(block& header);
void corruption_and_io() {
    const auto bytes = payload(97, 3);
    device original; av::volume volume(original.io());
    expect(volume.format(uuid), av::status::ok, "corruption setup format");
    expect(volume.commit(1, 1, 2, bytes.data(), bytes.size()), av::status::ok, "corruption setup commit");
    device torn = original;
    torn.durable[1][100] ^= 1;
    torn.cold_reset(); av::volume fallback(torn.io());
    expect(fallback.recover(), av::status::ok, "torn latest header can fall back");
    require(fallback.current()->sequence == 1, "fallback selects prior verified header");
    device unsupported = original;
    unsupported.durable[1][8] = 2;
    rehash(unsupported.durable[1]);
    unsupported.cold_reset(); av::volume unknown_version(unsupported.io());
    expect(unknown_version.recover(), av::status::corrupt,
           "checksummed unsupported newest version cannot fall back to valid older root");
    device corrupt = original;
    corrupt.durable[2][0] ^= 1;
    corrupt.cold_reset(); av::volume damaged(corrupt.io());
    expect(damaged.recover(), av::status::corrupt, "valid newest header with corrupt data fails closed");
    require(!damaged.current(), "corrupt committed snapshot never rolls back silently");
    device unreadable = original;
    unreadable.fail_read_block = 2; av::volume unavailable(unreadable.io());
    expect(unavailable.recover(), av::status::io_error, "unreadable committed snapshot is I/O error");
    device blank; blank.fail_read_block = 0; av::volume unknown(blank.io());
    expect(unknown.recover(), av::status::io_error, "failed header read is never unformatted");
    expect(unknown.format(uuid), av::status::io_error, "format does not overwrite an unreadable header");
    require(!blank.writes, "read error prevents formatting writes");
    std::puts("APPLICATION_VOLUME_CORRUPTION_IO_PASS");
}

void put64(block& header, u32 offset, u64 value) {
    for (u32 i = 0; i < 8; ++i) header[offset + i] = u8(value >> (8 * i));
}
void block_checksum() {
    // hashlib.sha256(bytes(range(256)) * 16).hexdigest()
    constexpr char expected[] = "c8f5d0341d54d951a71b136e6e2afcb14d11ed8489a7ae126a8fee0df6ecf193";
    alignas(8) u8 input[av::block_bytes + 1];
    for (u32 i = 0; i < av::block_bytes; ++i) input[i + 1] = static_cast<u8>(i);
    for (u32 split : {0u, 1u, 55u, 56u, 63u, 64u, 65u, 4095u, 4096u}) {
        sha256 checksum;
        checksum.update(input + 1, split);
        checksum.update(input + 1 + split, av::block_bytes - split);
        u8 digest[32];
        char text[65];
        checksum.finish(digest);
        hex_digest(digest, text);
        require(std::strcmp(text, expected) == 0, "unaligned and split block SHA-256");
    }
}
void rehash(block& header) {
    sha256 checksum;
    checksum.update(header.data(), av::block_bytes - 32);
    checksum.finish(header.data() + av::block_bytes - 32);
}
void wide_offsets() {
    const auto bytes = payload(97, 4);
    device d; d.blocks = (u64{1} << 20) + 64;
    av::volume original(d.io());
    expect(original.format(uuid), av::status::ok, "large sparse volume format");
    expect(original.commit(1, 1, 2, bytes.data(), bytes.size()), av::status::ok, "seed valid checkpoint encoding");
    // A legal single surviving checkpoint references an extent beyond 4 GiB.
    // Recompute its checksum; this avoids a million-iteration allocation test.
    const u64 high_block = (u64{1} << 20) + 1;
    d.durable[high_block] = d.durable[2];
    auto& header = d.durable[1];
    put64(header, 48, high_block);
    put64(header, 64, high_block + 1);
    rehash(header);
    d.durable.erase(0);
    d.cold_reset(); av::volume recovered(d.io());
    expect(recovered.recover(), av::status::ok, "recover snapshot beyond 4 GiB");
    verify_snapshot(recovered, bytes);
    expect(recovered.commit(2, 2, 3, bytes.data(), bytes.size()), av::status::ok, "commit beyond 4 GiB");
    require(d.durable.count(high_block + 1) == 1 && recovered.current()->snapshot_block == high_block + 1,
            "high block address is neither truncated nor reinterpreted as bytes");
    d.cold_reset(); av::volume reopened(d.io());
    expect(reopened.recover(), av::status::ok, "cold recovery of new high extent");
    verify_snapshot(reopened, bytes);

    device invalid = d;
    invalid.durable.erase(1);
    put64(invalid.durable[0], 48, ~u64{0});
    put64(invalid.durable[0], 64, 0);
    rehash(invalid.durable[0]);
    invalid.cold_reset(); av::volume overflow(invalid.io());
    expect(overflow.recover(), av::status::corrupt, "checksummed overflowing extent rejected before callback access");
    std::puts("APPLICATION_VOLUME_WIDE_OFFSETS_PASS");
}
void reuse_and_wrap_failures() {
    const auto old = payload(2 * av::block_bytes, 41);
    const auto next = payload(2 * av::block_bytes, 73);
    for (unsigned cut = 0; cut <= 5; ++cut) {
        device d; d.blocks = 6;
        av::volume volume(d.io());
        expect(volume.format(uuid), av::status::ok, "small reusable volume");
        expect(volume.commit(1, 1, 2, old.data(), old.size()), av::status::ok, "first half");
        expect(volume.commit(2, 2, 3, old.data(), old.size()), av::status::ok, "second half");
        if (cut >= 1 && cut <= 3) {
            d.fail_write = d.writes + cut;
            d.failed_write_bytes = 67;
            d.persist_failure = true;
        } else if (cut >= 4) d.fail_flush = d.flushes + cut - 3;
        const auto result = volume.commit(3, 3, 4, next.data(), next.size());
        expect(result, cut == 0 ? av::status::ok : cut == 3 || cut == 5
            ? av::status::outcome_unknown : av::status::not_committed, "wrap failure classified");
        d.cold_reset(); av::volume reopened(d.io());
        expect(reopened.recover(), av::status::ok, "wrap never overwrites current root");
        verify_snapshot(reopened, cut == 0 ? next : old);
        for (u64 iteration = 0; iteration < 30; ++iteration) {
            const auto root = *reopened.current();
            expect(reopened.commit(root.sequence, root.transaction_id + 1, root.next_object_id,
                                   next.data(), next.size()), av::status::ok, "repeated reuse");
            expect(reopened.recover(), av::status::ok, "both roots valid after reuse");
        }
        require(d.working.size() <= 6, "reclamation stays in volume");
    }
    std::puts("APPLICATION_VOLUME_REUSE_PASS cuts=5 rounds=180");
}
}
int main() {
    block_checksum();
    identity_and_admission(); persistence_failures(); corruption_and_io(); wide_offsets(); reuse_and_wrap_failures();
    std::printf("APPLICATION_VOLUME_HOST_PASS checks=%u\n", checks);
}
