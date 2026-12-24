// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include "application_volume.hpp"

namespace xos::user::application_volume {

inline constexpr u32 max_files = 32, max_name_bytes = 63;
struct principal { u32 uid; u32 gid; };
struct file_info {
    u64 object_id = 0, size = 0, content_generation = 0;
    u32 uid = 0, gid = 0, mode = 0;
    char name[max_name_bytes + 1]{};
};

// Trusted service-internal policy interface. The service, not a client request,
// supplies the authenticated principal. IDs locate objects; they grant no rights.
// Single writer, bounded flat namespace. Keep this large object off small stacks.
// The owning service serializes this object and holds one retain per live open
// description. Recovery invalidates every retain; it reclaims durable orphans.
class file_store {
public:
    constexpr explicit file_store(volume& backing) : backing_(backing) {}
    file_store(const file_store&) = delete;
    file_store& operator=(const file_store&) = delete;
    status recover();
    status initialize(principal owner, u32 mode, u64 transaction_id);
    status list(principal who, file_info* output, u32 capacity, u32& count) const;
    status stat(const char* name, principal who, file_info& out) const;
    status stat_id(u64 object_id, file_info& out) const;
    status retain(u64 object_id, principal who, u32 rights);
    status release(u64 object_id, u64 transaction_id);
    bool retained() const;
    status create(const char* name, principal who, u32 mode, u64 transaction_id, u64& object_id);
    status read(u64 object_id, principal who, u64 offset, u8* output, u32 requested, u32& actual) const;
    status write(u64 object_id, principal who, u64 offset, const u8* data, u32 length, u64 transaction_id);
    status truncate(u64 object_id, principal who, u64 size, u64 transaction_id);
    status chmod(u64 object_id, principal who, u32 mode, u64 transaction_id);
    status rename(const char* before, const char* after, principal who, bool replace, u64 transaction_id);
    status unlink(const char* name, principal who, u64 transaction_id);

private:
    static constexpr u32 radix_entries = 64, tree_levels = 9, bitmap_bytes = max_data_blocks / 8;
    static constexpr u32 legacy_max_pages = 24;
    struct block_ref { u64 block = 0; u8 digest[32]{}; };
    struct catalog {
        principal owner{};
        u32 mode = 0, file_count = 0, pool_blocks = 0;
        file_info files[max_files]{};
        block_ref roots[max_files]{};
        u8 allocated[bitmap_bytes]{};
    };
    static bool valid_name(const char* name);
    static bool permits(principal who, u32 uid, u32 gid, u32 mode, u32 rights);
    static i32 find_name(const catalog& state, const char* name);
    static i32 find_id(const catalog& state, u64 id);
    status erase_file(catalog& state, u32 slot);
    status detach_file(catalog& state, u32 slot);
    u32 reference_count(u64 object_id) const;
    bool directory_access(principal who, u32 rights) const;
    bool live() const;
    status check_file(u64 id, principal who, u32 rights, u32& slot) const;
    bool decode(u64 length, u64 next_object_id);
    u64 encode();
    status publish(u64 transaction_id, u64 next_object_id);
    static block_ref reference_at(const u8* bytes);
    static void store_reference(u8* bytes, const block_ref& ref);
    static bool used(const u8* bitmap, u32 index);
    static void set_used(u8* bitmap, u32 index, bool value);
    bool valid_block(u64 block) const;
    status fail(status result) const;
    status prepare(u64 transaction_id, u64 required);
    status allocate(block_ref& ref);
    status read_block(const block_ref& ref, u8* output) const;
    status read_node(const block_ref&, u64 object, u32 level, u64 prefix) const;
    status save_node(block_ref&, u32 level);
    status load_page(u32 slot, u64 index, u8* output, bool consecutive = false) const;
    status set_page(block_ref&, u64 object, u32 level, u64 prefix, u64 index, const block_ref& data);
    status clear_tree(catalog&, const block_ref&, u64 object, u32 level, u64 prefix);
    status trim_tree(block_ref&, u64 object, u32 level, u64 prefix, u64 size, bool preview,
                     u64& required, bool& changed);
    status validate_tree(const block_ref&, u64 object, u32 level, u64 prefix, u64 size, u8* seen) const;

    volume& backing_;
    mutable bool ready_ = false;
    bool legacy_ = false;
    u64 sequence_ = 0;
    u32 allocation_cursor_ = 0;
    catalog current_{}, pending_{};
    struct reference { u64 object_id = 0; u32 count = 0; };
    reference references_[max_files]{};
    struct legacy_page { u64 object = 0, index = 0, offset = 0; };
    legacy_page legacy_pages_[legacy_max_pages]{};
    u32 legacy_page_count_ = 0;
    u8 encoded_[max_snapshot_bytes]{};
    // Fixed metadata scratch; actual new-format file bytes live only on disk.
    mutable u8 nodes_[tree_levels][block_bytes]{}, page_buffer_[block_bytes]{};
};
}
