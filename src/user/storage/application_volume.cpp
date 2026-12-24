// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "application_volume.hpp"
#include <xos/fault_sha256.hpp>

namespace xos::user::application_volume {
namespace {
constexpr u32 checksum_offset = block_bytes - 32;
constexpr u64 maximum = ~u64{0};

bool all_zero(const u8* data, u64 size) {
    for (u64 index = 0; index < size; ++index) if (data[index]) return false;
    return true;
}

u64 read_le(const u8* data, u32 bytes) {
    u64 value = 0;
    for (u32 index = 0; index < bytes; ++index) value |= u64(data[index]) << (8 * index);
    return value;
}

void write_le(u8* data, u64 value, u32 bytes) {
    for (u32 index = 0; index < bytes; ++index) data[index] = u8(value >> (8 * index));
}

void digest(const void* data, u64 size, u8 (&output)[32]) {
    sha256 hash;
    hash.update(data, static_cast<usize>(size));
    hash.finish(output);
}

u64 blocks_for(u64 length) { return length / block_bytes + (length % block_bytes != 0); }
u32 slot_for(u64 sequence) { return static_cast<u32>((sequence - 1) & 1); }

void request_hash(const checkpoint& previous, u64 expected, u64 transaction,
                  u64 next_object, const u8* data, u64 length, u64 data_block,
                  u64 data_blocks, u8 (&output)[32]) {
    u8 fields[48]{};
    write_le(fields, expected, 8);
    write_le(fields + 8, transaction, 8);
    write_le(fields + 16, next_object, 8);
    write_le(fields + 24, length, 8);
    write_le(fields + 32, data_block, 8);
    write_le(fields + 40, data_blocks, 8);
    sha256 hash;
    if (data_blocks) hash.update("XOSDAT02", 8);
    hash.update(previous.volume_uuid, sizeof(previous.volume_uuid));
    hash.update(fields, data_blocks ? sizeof(fields) : 32);
    hash.update(data, static_cast<usize>(length));
    hash.finish(output);
}
}

bool volume::usable() const {
    return io_.blocks >= 3 && io_.read && io_.write && io_.flush;
}

void volume::encode(const checkpoint& entry) {
    __builtin_memset(buffer_, 0, sizeof(buffer_));
    __builtin_memcpy(buffer_, "XOSAPP01", 8);
    write_le(buffer_ + 8, entry.data_blocks ? 2 : 1, 4);
    write_le(buffer_ + 12, block_bytes, 4);
    __builtin_memcpy(buffer_ + 16, entry.volume_uuid, 16);
    write_le(buffer_ + 32, entry.sequence, 8);
    write_le(buffer_ + 40, entry.volume_blocks, 8);
    write_le(buffer_ + 48, entry.snapshot_block, 8);
    write_le(buffer_ + 56, entry.snapshot_bytes, 8);
    write_le(buffer_ + 64, entry.next_free_block, 8);
    write_le(buffer_ + 72, entry.next_object_id, 8);
    write_le(buffer_ + 80, entry.transaction_id, 8);
    __builtin_memcpy(buffer_ + 88, entry.request_digest, 32);
    __builtin_memcpy(buffer_ + 120, entry.snapshot_digest, 32);
    write_le(buffer_ + 152, entry.data_block, 8);
    write_le(buffer_ + 160, entry.data_blocks, 8);
    u8 checksum[32];
    digest(buffer_, checksum_offset, checksum);
    __builtin_memcpy(buffer_ + checksum_offset, checksum, sizeof(checksum));
}

bool volume::decode(u32 slot, checkpoint& entry) const {
    const u64 version = read_le(buffer_ + 8, 4);
    if (__builtin_memcmp(buffer_, "XOSAPP01", 8) || (version != 1 && version != 2) ||
        read_le(buffer_ + 12, 4) != block_bytes || all_zero(buffer_ + 16, 16) ||
        !all_zero(buffer_ + (version == 1 ? 152 : 168), checksum_offset - (version == 1 ? 152 : 168))) return false;
    u8 checksum[32];
    digest(buffer_, checksum_offset, checksum);
    if (__builtin_memcmp(checksum, buffer_ + checksum_offset, sizeof(checksum))) return false;
    __builtin_memcpy(entry.volume_uuid, buffer_ + 16, 16);
    entry.sequence = read_le(buffer_ + 32, 8);
    entry.volume_blocks = read_le(buffer_ + 40, 8);
    entry.snapshot_block = read_le(buffer_ + 48, 8);
    entry.snapshot_bytes = read_le(buffer_ + 56, 8);
    entry.next_free_block = read_le(buffer_ + 64, 8);
    entry.next_object_id = read_le(buffer_ + 72, 8);
    entry.transaction_id = read_le(buffer_ + 80, 8);
    __builtin_memcpy(entry.request_digest, buffer_ + 88, 32);
    __builtin_memcpy(entry.snapshot_digest, buffer_ + 120, 32);
    entry.data_block = version == 2 ? read_le(buffer_ + 152, 8) : 0;
    entry.data_blocks = version == 2 ? read_le(buffer_ + 160, 8) : 0;
    if (version == 2 && (entry.data_block != data_region_begin || !entry.data_blocks ||
        entry.data_blocks > max_data_blocks || entry.data_block >= io_.blocks ||
        entry.data_blocks > io_.blocks - entry.data_block)) return false;
    const u64 metadata_end = entry.data_blocks ? entry.data_block : io_.blocks;
    if (!entry.sequence || slot_for(entry.sequence) != slot ||
        entry.volume_blocks != io_.blocks || !entry.next_object_id ||
        entry.snapshot_bytes > max_snapshot_bytes || entry.snapshot_block < 2 ||
        entry.snapshot_block > metadata_end ||
        blocks_for(entry.snapshot_bytes) > metadata_end - entry.snapshot_block ||
        entry.next_free_block != entry.snapshot_block + blocks_for(entry.snapshot_bytes)) return false;
    if (entry.sequence == 1) {
        return version == 1 && entry.transaction_id == 0 && entry.next_object_id == 1 &&
               entry.snapshot_block == 2 && entry.snapshot_bytes == 0 &&
               all_zero(entry.request_digest, 32);
    }
    return entry.transaction_id != 0;
}

status volume::check_snapshot(const checkpoint& entry, u8* output) {
    sha256 hash;
    u64 remaining = entry.snapshot_bytes;
    u64 block = entry.snapshot_block;
    u64 offset = 0;
    while (remaining) {
        if (!io_.read(io_.context, block++, buffer_)) return status::io_error;
        const u64 bytes = remaining < block_bytes ? remaining : block_bytes;
        hash.update(buffer_, static_cast<usize>(bytes));
        if (output) __builtin_memcpy(output + offset, buffer_, static_cast<usize>(bytes));
        offset += bytes;
        remaining -= bytes;
    }
    u8 checksum[32];
    hash.finish(checksum);
    return __builtin_memcmp(checksum, entry.snapshot_digest, sizeof(checksum))
        ? status::corrupt : status::ok;
}

status volume::recover() {
    ready_ = false;
    if (!usable()) return status::invalid;
    // Reconcile a final flush with an unknown outcome before exposing a root.
    if (!io_.flush(io_.context)) return status::io_error;
    checkpoint entries[2]{};
    bool valid[2]{};
    bool blank[2]{};
    for (u32 slot = 0; slot < 2; ++slot) {
        if (!io_.read(io_.context, slot, buffer_)) return status::io_error;
        blank[slot] = all_zero(buffer_, sizeof(buffer_));
        valid[slot] = decode(slot, entries[slot]);
        if (!blank[slot] && !valid[slot]) {
            u8 checksum[32];
            digest(buffer_, checksum_offset, checksum);
            // Only a torn/unsealed checkpoint may be skipped. A sealed but
            // unsupported version, geometry or extent is not an old root.
            if (!__builtin_memcmp(checksum, buffer_ + checksum_offset, sizeof(checksum)))
                return status::corrupt;
        }
    }
    if (!valid[0] && !valid[1]) return blank[0] && blank[1] ? status::unformatted : status::corrupt;
    const u32 chosen = !valid[0] ? 1 : !valid[1] ? 0 :
        entries[0].sequence > entries[1].sequence ? 0 : 1;
    const auto& selected = entries[chosen];
    if (valid[0] && valid[1]) {
        const auto& previous = entries[1 - chosen];
        if (__builtin_memcmp(selected.volume_uuid, previous.volume_uuid, 16) ||
            selected.sequence - previous.sequence != 1 ||
            selected.transaction_id <= previous.transaction_id ||
            selected.next_object_id < previous.next_object_id) return status::corrupt;
        const bool same_geometry = selected.data_block == previous.data_block &&
            selected.data_blocks == previous.data_blocks;
        const bool first_data_root = !previous.data_blocks && previous.sequence == 1 &&
            !previous.snapshot_bytes && selected.data_blocks;
        if (!same_geometry && !first_data_root) return status::corrupt;
        const u64 metadata_end = selected.data_blocks ? selected.data_block : io_.blocks;
        const u64 blocks = blocks_for(selected.snapshot_bytes);
        const bool appended = selected.snapshot_block == previous.next_free_block;
        const bool wrapped = selected.snapshot_block == 2 &&
            previous.next_free_block <= metadata_end &&
            blocks > metadata_end - previous.next_free_block &&
            selected.next_free_block <= previous.snapshot_block;
        if (!appended && !wrapped) return status::corrupt;
    }
    // A valid committed header with corrupt/unreadable data is never silently
    // rolled back to an older root: that could discard an acknowledged commit.
    const status checked = check_snapshot(selected, nullptr);
    if (checked != status::ok) return checked;
    current_ = selected;
    ready_ = true;
    return status::ok;
}

status volume::publish(const checkpoint& entry) {
    encode(entry);
    ready_ = false;
    if (!io_.write(io_.context, slot_for(entry.sequence), buffer_) ||
        !io_.flush(io_.context)) return status::outcome_unknown;
    current_ = entry;
    ready_ = true;
    return status::ok;
}

status volume::format(const u8 (&uuid)[16]) {
    ready_ = false;
    if (!usable() || all_zero(uuid, sizeof(uuid))) return status::invalid;
    for (u32 slot = 0; slot < 2; ++slot) {
        if (!io_.read(io_.context, slot, buffer_)) return status::io_error;
        if (!all_zero(buffer_, sizeof(buffer_))) return status::conflict;
    }
    checkpoint initial{};
    __builtin_memcpy(initial.volume_uuid, uuid, sizeof(uuid));
    initial.sequence = 1;
    initial.volume_blocks = io_.blocks;
    initial.snapshot_block = initial.next_free_block = 2;
    initial.next_object_id = 1;
    digest(nullptr, 0, initial.snapshot_digest);
    if (!io_.flush(io_.context)) return status::not_committed;
    return publish(initial);
}

status volume::commit(u64 expected_sequence, u64 transaction_id, u64 next_object_id,
                      const u8* snapshot, u64 length) {
    return commit_root(expected_sequence, transaction_id, next_object_id, snapshot, length,
                       current_.data_block, current_.data_blocks);
}

u32 volume::data_capacity() const {
    if (current_.data_blocks) return static_cast<u32>(current_.data_blocks);
    if (io_.blocks <= data_region_begin) return 0;
    const u64 count = io_.blocks - data_region_begin;
    return static_cast<u32>(count < max_data_blocks ? count : max_data_blocks);
}

status volume::commit_data_root(u64 expected, u64 transaction, u64 next_object,
                                const u8* snapshot, u64 length) {
    if (!ready_) return status::recovery_required;
    if (!current_.data_blocks && (current_.sequence != 1 || current_.snapshot_bytes)) return status::conflict;
    const u32 blocks = data_capacity();
    if (!blocks) return status::no_space;
    return commit_root(expected, transaction, next_object, snapshot, length, data_region_begin, blocks);
}

status volume::commit_root(u64 expected_sequence, u64 transaction_id, u64 next_object_id,
                           const u8* snapshot, u64 length, u64 data_block, u64 data_blocks) {
    if (!ready_) return status::recovery_required;
    if ((!snapshot && length) || length > max_snapshot_bytes || !transaction_id ||
        !next_object_id) return status::invalid;
    u8 request[32];
    request_hash(current_, expected_sequence, transaction_id, next_object_id, snapshot, length,
                 data_block, data_blocks, request);
    if (transaction_id == current_.transaction_id) {
        return __builtin_memcmp(request, current_.request_digest, sizeof(request))
            ? status::conflict : status::ok;
    }
    if (transaction_id < current_.transaction_id || expected_sequence != current_.sequence ||
        next_object_id < current_.next_object_id) return status::conflict;
    if (current_.sequence == maximum) return status::exhausted;
    const u64 blocks = blocks_for(length);
    const u64 metadata_end = data_blocks ? data_block : io_.blocks;
    u64 start = current_.next_free_block;
    if (start > metadata_end) return status::conflict;
    if (blocks > metadata_end - start) {
        // Reuse only data older than the current durable root. Its extent and
        // header remain untouched until the replacement is fully flushed.
        if (blocks > current_.snapshot_block - 2) return status::no_space;
        start = 2;
    }
    checkpoint next = current_;
    next.data_block = data_block; next.data_blocks = data_blocks;
    ++next.sequence;
    next.snapshot_block = start;
    next.snapshot_bytes = length;
    next.next_free_block = start + blocks;
    next.next_object_id = next_object_id;
    next.transaction_id = transaction_id;
    __builtin_memcpy(next.request_digest, request, sizeof(request));
    digest(snapshot, length, next.snapshot_digest);
    ready_ = false;
    for (u64 index = 0; index < blocks; ++index) {
        __builtin_memset(buffer_, 0, sizeof(buffer_));
        const u64 offset = index * block_bytes;
        const u64 bytes = length - offset < block_bytes ? length - offset : block_bytes;
        __builtin_memcpy(buffer_, snapshot + offset, static_cast<usize>(bytes));
        if (!io_.write(io_.context, next.snapshot_block + index, buffer_)) return status::not_committed;
    }
    if (!io_.flush(io_.context)) return status::not_committed;
    return publish(next);
}

status volume::read_data(u64 block, u8* output) {
    if (!ready_) return status::recovery_required;
    if (!output || !current_.data_blocks || block < current_.data_block ||
        block - current_.data_block >= current_.data_blocks) return status::corrupt;
    if (io_.read(io_.context, block, output)) return status::ok;
    ready_ = false; return status::io_error;
}

status volume::write_data(u64 block, const u8* input) {
    if (!ready_) return status::recovery_required;
    if (!input || !current_.data_blocks || block < current_.data_block ||
        block - current_.data_block >= current_.data_blocks) return status::invalid;
    if (io_.write(io_.context, block, input)) return status::ok;
    ready_ = false; return status::not_committed;
}

status volume::synchronize() {
    if (!ready_) return status::recovery_required;
    if (io_.flush(io_.context)) return status::ok;
    ready_ = false;
    return status::outcome_unknown;
}

status volume::read_snapshot(u8* output, u64 capacity, u64& length) {
    length = 0;
    if (!ready_) return status::recovery_required;
    if (capacity < current_.snapshot_bytes || (!output && current_.snapshot_bytes)) return status::invalid;
    const status result = check_snapshot(current_, output);
    if (result != status::ok) { ready_ = false; return result; }
    length = current_.snapshot_bytes;
    return status::ok;
}

const char* status_name(status result) {
    switch (result) {
    case status::ok: return "ok";
    case status::invalid: return "invalid";
    case status::unformatted: return "unformatted";
    case status::corrupt: return "corrupt";
    case status::io_error: return "io_error";
    case status::conflict: return "conflict";
    case status::no_space: return "no_space";
    case status::exhausted: return "exhausted";
    case status::not_committed: return "not_committed";
    case status::outcome_unknown: return "outcome_unknown";
    case status::recovery_required: return "recovery_required";
    case status::not_found: return "not_found";
    case status::exists: return "exists";
    case status::denied: return "denied";
    }
    return "invalid";
}
}
