// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/abi_types.hpp>

namespace xos::user::application_volume {

inline constexpr u32 block_bytes = 4096;
inline constexpr u64 max_snapshot_bytes = 128 * 1024;
inline constexpr u64 data_region_begin = 2 + 2 * (max_snapshot_bytes / block_bytes);
inline constexpr u32 max_data_blocks = 65536; // Explicit 256 MiB physical pool profile.

enum class status {
    ok, invalid, unformatted, corrupt, io_error, conflict, no_space,
    exhausted, not_committed, outcome_unknown, recovery_required,
    not_found, exists, denied
};

// The caller owns an exclusive volume region and serializes all operations.
// Callbacks finish DMA/buffer access before returning, including on failure.
// A successful flush is a real persistence barrier, not a cached acknowledgement.
struct block_io {
    void* context;
    u64 blocks;
    bool (*read)(void*, u64, u8*);
    bool (*write)(void*, u64, const u8*);
    bool (*flush)(void*);
};

struct checkpoint {
    u8 volume_uuid[16]{};
    u64 sequence = 0;
    u64 volume_blocks = 0;
    u64 snapshot_block = 0;
    u64 snapshot_bytes = 0;
    u64 next_free_block = 0;
    u64 next_object_id = 0;
    u64 transaction_id = 0;
    u8 request_digest[32]{};
    u8 snapshot_digest[32]{};
    u64 data_block = 0, data_blocks = 0; // Internal v2; zero for metadata-only v1.
};

// Versioned, copy-on-write metadata-root storage for F26. This is not a namespace,
// file service, permission check, allocator, or public wire/SDK interface.
class volume {
public:
    constexpr explicit volume(block_io io) : io_(io) {}
    volume(const volume&) = delete;
    volume& operator=(const volume&) = delete;

    status format(const u8 (&uuid)[16]); // Only two completely blank headers.
    status recover();                 // Flush, scan, validate referenced bytes.
    status synchronize();             // A real barrier; failure requires recovery.
    status commit(u64 expected_sequence, u64 transaction_id, u64 next_object_id,
                  const u8* snapshot, u64 length);
    status read_snapshot(u8* output, u64 capacity, u64& length);
    const checkpoint* current() const { return ready_ ? &current_ : nullptr; }

private:
    friend class file_store;
    u32 data_capacity() const;
    status commit_data_root(u64, u64, u64, const u8*, u64);
    status commit_root(u64, u64, u64, const u8*, u64, u64, u64);
    status read_data(u64 block, u8* output);
    status write_data(u64 block, const u8* input);
    bool usable() const;
    status check_snapshot(const checkpoint& entry, u8* output);
    void encode(const checkpoint& entry);
    bool decode(u32 slot, checkpoint& entry) const;
    status publish(const checkpoint& entry);

    block_io io_;
    checkpoint current_{};
    bool ready_ = false;
    u8 buffer_[block_bytes]{};
};

const char* status_name(status result);

}
