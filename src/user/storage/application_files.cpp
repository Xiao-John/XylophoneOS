// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "application_files.hpp"
#include <xos/fault_sha256.hpp>

namespace xos::user::application_volume {
namespace {
constexpr u64 maximum = ~u64{0};
constexpr u32 header_bytes = 64, legacy_record_bytes = 112, record_bytes = 152;
constexpr u32 reference_bytes = 40, node_header_bytes = 64, page_record_bytes = block_bytes + 16;
static_assert(header_bytes + max_files * record_bytes + max_data_blocks / 8 <= max_snapshot_bytes);

u64 read_le(const u8* data, u32 bytes) {
    u64 value = 0;
    for (u32 i = 0; i < bytes; ++i) value |= u64(data[i]) << (8 * i);
    return value;
}
void write_le(u8* data, u64 value, u32 bytes) {
    for (u32 i = 0; i < bytes; ++i) data[i] = u8(value >> (8 * i));
}
bool zero(const u8* data, u32 bytes) {
    for (u32 i = 0; i < bytes; ++i) if (data[i]) return false;
    return true;
}
u32 name_length(const char* name) {
    if (!name) return max_name_bytes + 1;
    u32 length = 0;
    while (length <= max_name_bytes && name[length]) ++length;
    return length;
}
bool same_name(const char* left, const char* right) {
    const u32 length = name_length(left);
    return length == name_length(right) && !__builtin_memcmp(left, right, length);
}
void set_name(file_info& file, const char* name) {
    __builtin_memset(file.name, 0, sizeof(file.name));
    __builtin_memcpy(file.name, name, name_length(name));
}
void block_digest(const u8* data, u8* output) {
    sha256 hash; hash.update(data, block_bytes); hash.finish(output);
}
}

bool file_store::valid_name(const char* name) {
    const u32 length = name_length(name);
    if (!length || length > max_name_bytes || (length == 1 && name[0] == '.') ||
        (length == 2 && name[0] == '.' && name[1] == '.')) return false;
    for (u32 i = 0; i < length; ++i) if (name[i] == '/') return false;
    return true;
}
bool file_store::permits(principal who, u32 uid, u32 gid, u32 mode, u32 rights) {
    if (who.uid == 0) return true;
    const u32 shift = who.uid == uid ? 6 : who.gid == gid ? 3 : 0;
    return ((mode >> shift) & rights) == rights;
}
bool file_store::directory_access(principal who, u32 rights) const {
    return permits(who, current_.owner.uid, current_.owner.gid, current_.mode, rights);
}
bool file_store::live() const {
    return ready_ && backing_.current() && backing_.current()->sequence == sequence_;
}
i32 file_store::find_name(const catalog& state, const char* name) {
    for (u32 i = 0; i < state.file_count; ++i)
        if (state.files[i].name[0] && same_name(state.files[i].name, name)) return static_cast<i32>(i);
    return -1;
}
i32 file_store::find_id(const catalog& state, u64 id) {
    for (u32 i = 0; i < state.file_count; ++i)
        if (state.files[i].object_id == id) return static_cast<i32>(i);
    return -1;
}
status file_store::check_file(u64 id, principal who, u32 rights, u32& slot) const {
    if (!live()) return status::recovery_required;
    const i32 found = find_id(current_, id);
    if (found < 0) return status::not_found;
    slot = static_cast<u32>(found);
    const auto& file = current_.files[slot];
    if (legacy_ && (rights & 2)) return status::invalid; // Read-only legacy export, never in-place conversion.
    return permits(who, file.uid, file.gid, file.mode, rights) ? status::ok : status::denied;
}

u64 file_store::encode() {
    const u32 bitmap_size = (pending_.pool_blocks + 7) / 8;
    const u64 length = header_bytes + pending_.file_count * record_bytes + bitmap_size;
    __builtin_memset(encoded_, 0, static_cast<usize>(length));
    __builtin_memcpy(encoded_, "XOSFILE1", 8);
    write_le(encoded_ + 8, 3, 4);
    write_le(encoded_ + 12, pending_.file_count, 4);
    write_le(encoded_ + 16, pending_.pool_blocks, 4);
    write_le(encoded_ + 20, pending_.owner.uid, 4);
    write_le(encoded_ + 24, pending_.owner.gid, 4);
    write_le(encoded_ + 28, pending_.mode, 4);
    write_le(encoded_ + 32, bitmap_size, 4);
    write_le(encoded_ + 36, tree_levels, 4);
    write_le(encoded_ + 40, data_region_begin, 8);
    u64 offset = header_bytes;
    for (u32 i = 0; i < pending_.file_count; ++i, offset += record_bytes) {
        const auto& file = pending_.files[i];
        u8* bytes = encoded_ + offset;
        write_le(bytes, file.object_id, 8);
        write_le(bytes + 8, file.size, 8);
        write_le(bytes + 16, file.content_generation, 8);
        write_le(bytes + 24, file.uid, 4);
        write_le(bytes + 28, file.gid, 4);
        write_le(bytes + 32, file.mode, 4);
        const u32 count = name_length(file.name);
        write_le(bytes + 36, count, 4);
        __builtin_memcpy(bytes + 40, file.name, count);
        store_reference(bytes + legacy_record_bytes, pending_.roots[i]);
    }
    __builtin_memcpy(encoded_ + offset, pending_.allocated, bitmap_size);
    return length;
}

bool file_store::decode(u64 length, u64 next_object_id) {
    if (length < header_bytes || __builtin_memcmp(encoded_, "XOSFILE1", 8)) return false;
    const u64 version = read_le(encoded_ + 8, 4);
    if (version != 1 && version != 2 && version != 3) return false;
    legacy_ = version != 3;
    pending_ = {};
    pending_.file_count = static_cast<u32>(read_le(encoded_ + 12, 4));
    const u32 count_at_16 = static_cast<u32>(read_le(encoded_ + 16, 4));
    legacy_page_count_ = legacy_ ? count_at_16 : 0;
    pending_.pool_blocks = legacy_ ? 0 : count_at_16;
    pending_.owner.uid = static_cast<u32>(read_le(encoded_ + 20, 4));
    pending_.owner.gid = static_cast<u32>(read_le(encoded_ + 24, 4));
    pending_.mode = static_cast<u32>(read_le(encoded_ + 28, 4));
    if (pending_.file_count > max_files || (pending_.mode & ~0777u)) return false;
    const u32 stride = legacy_ ? legacy_record_bytes : record_bytes;
    if (legacy_) {
        if (backing_.current()->data_blocks || !zero(encoded_ + 32, 32) || legacy_page_count_ > legacy_max_pages ||
            length != header_bytes + pending_.file_count * stride + legacy_page_count_ * page_record_bytes) return false;
    } else {
        const u32 bytes = (pending_.pool_blocks + 7) / 8;
        if (!pending_.pool_blocks || pending_.pool_blocks > max_data_blocks ||
            pending_.pool_blocks != backing_.current()->data_blocks ||
            read_le(encoded_ + 32, 4) != bytes || read_le(encoded_ + 36, 4) != tree_levels ||
            read_le(encoded_ + 40, 8) != data_region_begin || !zero(encoded_ + 48, 16) ||
            length != header_bytes + pending_.file_count * stride + bytes) return false;
    }
    u64 offset = header_bytes;
    for (u32 i = 0; i < pending_.file_count; ++i, offset += stride) {
        auto& file = pending_.files[i];
        const u8* bytes = encoded_ + offset;
        file.object_id = read_le(bytes, 8);
        file.size = read_le(bytes + 8, 8);
        file.content_generation = read_le(bytes + 16, 8);
        file.uid = static_cast<u32>(read_le(bytes + 24, 4));
        file.gid = static_cast<u32>(read_le(bytes + 28, 4));
        file.mode = static_cast<u32>(read_le(bytes + 32, 4));
        const u32 count = static_cast<u32>(read_le(bytes + 36, 4));
        if (!file.object_id || file.object_id >= next_object_id || !file.content_generation ||
            (file.mode & ~0777u) || count > max_name_bytes ||
            !zero(bytes + 40 + count, legacy_record_bytes - 40 - count)) return false;
        __builtin_memcpy(file.name, bytes + 40, static_cast<usize>(count));
        if ((!count && version == 1) || (count && !valid_name(file.name)) ||
            name_length(file.name) != count) return false;
        for (u32 previous = 0; previous < i; ++previous)
            if (file.object_id == pending_.files[previous].object_id ||
                (count && same_name(file.name, pending_.files[previous].name))) return false;
        if (!legacy_) {
            pending_.roots[i] = reference_at(bytes + legacy_record_bytes);
            const auto& root = pending_.roots[i];
            if (root.block ? !valid_block(root.block) : !zero(root.digest, 32)) return false;
        }
    }
    if (!legacy_) {
        __builtin_memcpy(pending_.allocated, encoded_ + offset, (pending_.pool_blocks + 7) / 8);
        for (u32 index = pending_.pool_blocks; index != max_data_blocks; ++index)
            if (used(pending_.allocated, index)) return false;
    }
    for (u32 i = 0; i < legacy_page_count_; ++i, offset += page_record_bytes) {
        auto& page = legacy_pages_[i];
        page.object = read_le(encoded_ + offset, 8);
        page.index = read_le(encoded_ + offset + 8, 8);
        page.offset = offset + 16;
        const i32 slot = find_id(pending_, page.object);
        if (slot < 0) return false;
        const u64 size = pending_.files[slot].size;
        if (!size || page.index > (size - 1) / block_bytes) return false;
        for (u32 previous = 0; previous < i; ++previous)
            if (page.object == legacy_pages_[previous].object && page.index == legacy_pages_[previous].index) return false;
        if (page.index == size / block_bytes && size % block_bytes &&
            !zero(encoded_ + page.offset + size % block_bytes, static_cast<u32>(block_bytes - size % block_bytes))) return false;
    }
    return true;
}

file_store::block_ref file_store::reference_at(const u8* bytes) {
    block_ref ref{}; ref.block = read_le(bytes, 8);
    __builtin_memcpy(ref.digest, bytes + 8, 32); return ref;
}
void file_store::store_reference(u8* bytes, const block_ref& ref) {
    write_le(bytes, ref.block, 8); __builtin_memcpy(bytes + 8, ref.digest, 32);
}
bool file_store::used(const u8* bitmap, u32 index) {
    return (bitmap[index / 8] & (1u << (index % 8))) != 0;
}
void file_store::set_used(u8* bitmap, u32 index, bool value) {
    const u8 bit = static_cast<u8>(1u << (index % 8));
    if (value) bitmap[index / 8] |= bit;
    else bitmap[index / 8] &= static_cast<u8>(~bit);
}
bool file_store::valid_block(u64 block) const {
    const auto* root = backing_.current();
    return root && root->data_blocks && block >= root->data_block &&
        block - root->data_block < root->data_blocks;
}
status file_store::fail(status result) const { ready_ = false; return result; }

status file_store::prepare(u64 transaction, u64 required) {
    if (!live()) return status::recovery_required;
    if (legacy_) return status::invalid;
    const auto& root = *backing_.current();
    if (!transaction || transaction <= root.transaction_id) return status::conflict;
    if (root.sequence == maximum) return status::exhausted;
    u64 available = 0;
    for (u32 index = 0; index < current_.pool_blocks; ++index)
        if (!used(current_.allocated, index)) ++available;
    if (required > available) return status::no_space;
    pending_ = current_; allocation_cursor_ = 0;
    return status::ok;
}
status file_store::allocate(block_ref& ref) {
    for (u32 scanned = 0; scanned < pending_.pool_blocks; ++scanned) {
        const u32 index = allocation_cursor_++;
        if (allocation_cursor_ == pending_.pool_blocks) allocation_cursor_ = 0;
        // Candidate frees never make a page of the current durable root reusable.
        if (used(current_.allocated, index) || used(pending_.allocated, index)) continue;
        set_used(pending_.allocated, index, true);
        ref = {}; ref.block = data_region_begin + index; return status::ok;
    }
    return status::no_space; // Preflight must reserve every new page and path node.
}
status file_store::read_block(const block_ref& ref, u8* output) const {
    if (!valid_block(ref.block)) return fail(status::corrupt);
    const status result = backing_.read_data(ref.block, output);
    if (result != status::ok) return fail(result);
    u8 checksum[32]; block_digest(output, checksum);
    return __builtin_memcmp(checksum, ref.digest, 32) ? fail(status::corrupt) : status::ok;
}
status file_store::read_node(const block_ref& ref, u64 object, u32 level, u64 prefix) const {
    u8* bytes = nodes_[level];
    const status result = read_block(ref, bytes);
    if (result != status::ok) return result;
    if (__builtin_memcmp(bytes, "XOSIDX03", 8) || read_le(bytes + 8, 4) != 3 ||
        read_le(bytes + 12, 4) != level || read_le(bytes + 16, 8) != object ||
        read_le(bytes + 24, 8) != prefix || !zero(bytes + 32, node_header_bytes - 32) ||
        !zero(bytes + node_header_bytes + radix_entries * reference_bytes,
              block_bytes - node_header_bytes - radix_entries * reference_bytes)) return fail(status::corrupt);
    bool any = false;
    for (u32 index = 0; index < radix_entries; ++index) {
        const auto child = reference_at(bytes + node_header_bytes + index * reference_bytes);
        if (child.block ? !valid_block(child.block) : !zero(child.digest, 32)) return fail(status::corrupt);
        any = any || child.block;
    }
    return any ? status::ok : fail(status::corrupt);
}
status file_store::save_node(block_ref& ref, u32 level) {
    block_ref next = ref;
    if (!ref.block || used(current_.allocated, static_cast<u32>(ref.block - data_region_begin))) {
        const status allocated = allocate(next);
        if (allocated != status::ok) return fail(allocated);
        if (ref.block) set_used(pending_.allocated, static_cast<u32>(ref.block - data_region_begin), false);
    }
    const status written = backing_.write_data(next.block, nodes_[level]);
    if (written != status::ok) return fail(written);
    block_digest(nodes_[level], next.digest); ref = next;
    return status::ok;
}
status file_store::load_page(u32 slot, u64 index, u8* output, bool consecutive) const {
    if (legacy_) {
        for (u32 page = 0; page < legacy_page_count_; ++page)
            if (legacy_pages_[page].object == current_.files[slot].object_id && legacy_pages_[page].index == index) {
                __builtin_memcpy(output, encoded_ + legacy_pages_[page].offset, block_bytes); return status::ok;
            }
        __builtin_memset(output, 0, block_bytes); return status::ok;
    }
    block_ref ref = current_.roots[slot];
    u64 prefix = 0;
    for (u32 depth = tree_levels; depth != 0; --depth) {
        if (!ref.block) { __builtin_memset(output, 0, block_bytes); return status::ok; }
        const u32 level = depth - 1;
        // prefix is the first page under this node. Consecutive pages in
        // one read share the verified path down to the first new subtree.
        if (!consecutive || index == prefix) {
            const status result = read_node(ref, current_.files[slot].object_id, level, prefix);
            if (result != status::ok) return result;
        }
        const u32 part = static_cast<u32>((index >> (6 * level)) & (radix_entries - 1));
        prefix += u64(part) << (6 * level);
        ref = reference_at(nodes_[level] + node_header_bytes + part * reference_bytes);
    }
    if (!ref.block) { __builtin_memset(output, 0, block_bytes); return status::ok; }
    return read_block(ref, output);
}
status file_store::set_page(block_ref& ref, u64 object, u32 level, u64 prefix,
                            u64 index, const block_ref& data) {
    u8* bytes = nodes_[level];
    if (ref.block) {
        const status result = read_node(ref, object, level, prefix);
        if (result != status::ok) return result;
    } else {
        __builtin_memset(bytes, 0, block_bytes); __builtin_memcpy(bytes, "XOSIDX03", 8);
        write_le(bytes + 8, 3, 4); write_le(bytes + 12, level, 4);
        write_le(bytes + 16, object, 8); write_le(bytes + 24, prefix, 8);
    }
    const u32 part = static_cast<u32>((index >> (6 * level)) & (radix_entries - 1));
    u8* position = bytes + node_header_bytes + part * reference_bytes;
    block_ref child = reference_at(position);
    if (!level) {
        if (child.block) set_used(pending_.allocated, static_cast<u32>(child.block - data_region_begin), false);
        child = data;
    } else {
        const status result = set_page(child, object, level - 1, prefix + (u64(part) << (6 * level)), index, data);
        if (result != status::ok) return result;
    }
    store_reference(position, child);
    return save_node(ref, level);
}
status file_store::clear_tree(catalog& state, const block_ref& ref, u64 object, u32 level, u64 prefix) {
    if (!ref.block) return status::ok;
    const status result = read_node(ref, object, level, prefix);
    if (result != status::ok) return result;
    for (u32 index = 0; index < radix_entries; ++index) {
        const auto child = reference_at(nodes_[level] + node_header_bytes + index * reference_bytes);
        if (!child.block) continue;
        if (level) {
            const status cleared = clear_tree(state, child, object, level - 1, prefix + (u64(index) << (6 * level)));
            if (cleared != status::ok) return cleared;
        } else set_used(state.allocated, static_cast<u32>(child.block - data_region_begin), false);
    }
    set_used(state.allocated, static_cast<u32>(ref.block - data_region_begin), false);
    return status::ok;
}
status file_store::trim_tree(block_ref& ref, u64 object, u32 level, u64 prefix,
                            u64 size, bool preview, u64& required, bool& changed) {
    changed = false;
    if (!ref.block) return status::ok;
    const u64 full = size / block_bytes, kept = full + (size % block_bytes != 0);
    if (prefix >= kept) {
        if (!preview) {
            const status result = clear_tree(pending_, ref, object, level, prefix);
            if (result != status::ok) return result;
        }
        ref = {}; changed = true; return status::ok;
    }
    if (prefix + (u64{1} << (6 * (level + 1))) <= full) return status::ok;
    const status loaded = read_node(ref, object, level, prefix);
    if (loaded != status::ok) return loaded;
    bool any = false;
    for (u32 index = 0; index < radix_entries; ++index) {
        u8* position = nodes_[level] + node_header_bytes + index * reference_bytes;
        block_ref child = reference_at(position);
        if (!child.block) continue;
        if (level) {
            bool child_changed = false;
            const status result = trim_tree(child, object, level - 1, prefix + (u64(index) << (6 * level)),
                                             size, preview, required, child_changed);
            if (result != status::ok) return result;
            changed = changed || child_changed;
        } else if (prefix + index >= kept) {
            if (!preview) set_used(pending_.allocated, static_cast<u32>(child.block - data_region_begin), false);
            child = {}; changed = true;
        } else if (prefix + index == full && size % block_bytes) {
            ++required; changed = true;
            if (!preview) {
                const status result = read_block(child, page_buffer_);
                if (result != status::ok) return result;
                const u32 tail = static_cast<u32>(size % block_bytes);
                __builtin_memset(page_buffer_ + tail, 0, block_bytes - tail);
                block_ref next{};
                const status allocated = allocate(next);
                if (allocated != status::ok) return fail(allocated);
                const status written = backing_.write_data(next.block, page_buffer_);
                if (written != status::ok) return fail(written);
                block_digest(page_buffer_, next.digest);
                set_used(pending_.allocated, static_cast<u32>(child.block - data_region_begin), false);
                child = next;
            }
        }
        store_reference(position, child); any = any || child.block;
    }
    if (!changed) return status::ok;
    if (!any) {
        if (!preview) set_used(pending_.allocated, static_cast<u32>(ref.block - data_region_begin), false);
        ref = {}; return status::ok;
    }
    ++required;
    return preview ? status::ok : save_node(ref, level);
}
status file_store::validate_tree(const block_ref& ref, u64 object, u32 level,
                                u64 prefix, u64 size, u8* seen) const {
    if (!ref.block) return status::ok;
    if (!valid_block(ref.block)) return fail(status::corrupt);
    const u32 own_index = static_cast<u32>(ref.block - data_region_begin);
    if (used(seen, own_index)) return fail(status::corrupt);
    set_used(seen, own_index, true);
    const status loaded = read_node(ref, object, level, prefix);
    if (loaded != status::ok) return loaded;
    for (u32 index = 0; index < radix_entries; ++index) {
        const auto child = reference_at(nodes_[level] + node_header_bytes + index * reference_bytes);
        if (!child.block) continue;
        const u64 page = prefix + (u64(index) << (6 * level));
        if (!size || page > (size - 1) / block_bytes) return fail(status::corrupt);
        if (level) {
            const status result = validate_tree(child, object, level - 1, page, size, seen);
            if (result != status::ok) return result;
        } else {
            const u32 data_index = static_cast<u32>(child.block - data_region_begin);
            if (used(seen, data_index)) return fail(status::corrupt);
            set_used(seen, data_index, true);
            const status result = read_block(child, page_buffer_);
            if (result != status::ok) return result;
            if (page == size / block_bytes && size % block_bytes &&
                !zero(page_buffer_ + size % block_bytes, static_cast<u32>(block_bytes - size % block_bytes)))
                return fail(status::corrupt);
        }
    }
    return status::ok;
}

status file_store::recover() {
    ready_ = false; legacy_ = false; legacy_page_count_ = 0;
    for (auto& entry : references_) entry = {};
    status result = backing_.recover();
    if (result != status::ok) return result;
    u64 length = 0;
    result = backing_.read_snapshot(encoded_, sizeof(encoded_), length);
    if (result != status::ok) return result;
    if (!length) return status::unformatted;
    if (!decode(length, backing_.current()->next_object_id)) return status::corrupt;
    if (!legacy_) {
        __builtin_memset(current_.allocated, 0, sizeof(current_.allocated));
        for (u32 slot = 0; slot < pending_.file_count; ++slot) {
            const auto& file = pending_.files[slot];
            result = validate_tree(pending_.roots[slot], file.object_id, tree_levels - 1, 0,
                                   file.size, current_.allocated);
            if (result != status::ok) return result;
        }
        if (__builtin_memcmp(current_.allocated, pending_.allocated, bitmap_bytes)) return status::corrupt;
    }
    current_ = pending_;
    sequence_ = backing_.current()->sequence;
    ready_ = true;
    bool orphans = false;
    for (u32 i = 0; i < pending_.file_count;) {
        if (pending_.files[i].name[0]) { ++i; continue; }
        result = erase_file(pending_, i);
        if (result != status::ok) { ready_ = false; return result; }
        orphans = true;
    }
    if (orphans) {
        if (legacy_) { current_ = pending_; return status::ok; } // Read-only export hides old durable orphans.
        const auto root = *backing_.current();
        if (root.transaction_id == maximum) { ready_ = false; return status::exhausted; }
        result = publish(root.transaction_id + 1, root.next_object_id);
        if (result != status::ok) { ready_ = false; return result; }
    }
    return status::ok;
}
status file_store::publish(u64 transaction_id, u64 next_object_id) {
    if (legacy_) return status::invalid;
    const auto* root = backing_.current();
    if (!root) { ready_ = false; return status::recovery_required; }
    const u64 sequence = root->sequence;
    const u64 length = encode();
    const status result = backing_.commit_data_root(sequence, transaction_id, next_object_id, encoded_, length);
    if (result == status::ok) { current_ = pending_; sequence_ = backing_.current()->sequence; ready_ = true; }
    else if (!backing_.current()) ready_ = false;
    return result;
}
status file_store::initialize(principal owner, u32 mode, u64 transaction_id) {
    const auto* root = backing_.current();
    if (!root) return status::recovery_required;
    if (root->snapshot_bytes) return status::exists;
    if (mode & ~0777u) return status::invalid;
    if (!backing_.data_capacity()) return status::no_space;
    pending_ = {};
    legacy_ = false;
    pending_.owner = owner;
    pending_.mode = mode;
    pending_.pool_blocks = backing_.data_capacity();
    return publish(transaction_id, root->next_object_id);
}
status file_store::list(principal who, file_info* output, u32 capacity, u32& count) const {
    count = 0;
    if (!live()) return status::recovery_required;
    if (!directory_access(who, 4)) return status::denied;
    u32 named = 0;
    for (u32 i = 0; i < current_.file_count; ++i) if (current_.files[i].name[0]) ++named;
    if (capacity < named || (!output && named)) return status::no_space;
    for (u32 i = 0; i < current_.file_count; ++i)
        if (current_.files[i].name[0]) output[count++] = current_.files[i];
    return status::ok;
}
status file_store::stat(const char* name, principal who, file_info& out) const {
    if (!live()) return status::recovery_required;
    if (!valid_name(name)) return status::invalid;
    if (!directory_access(who, 1)) return status::denied;
    const i32 slot = find_name(current_, name);
    if (slot < 0) return status::not_found;
    out = current_.files[slot];
    return status::ok;
}
status file_store::stat_id(u64 id, file_info& out) const {
    if (!live()) return status::recovery_required;
    const i32 slot = find_id(current_, id);
    if (slot < 0) return status::not_found;
    out = current_.files[slot];
    return status::ok;
}
u32 file_store::reference_count(u64 id) const {
    for (const auto& entry : references_) if (entry.object_id == id) return entry.count;
    return 0;
}
bool file_store::retained() const {
    for (const auto& entry : references_) if (entry.count) return true;
    return false;
}
status file_store::retain(u64 id, principal who, u32 rights) {
    if (rights & ~6u) return status::invalid;
    u32 slot = 0;
    const status checked = check_file(id, who, rights, slot);
    if (checked != status::ok) return checked;
    for (auto& entry : references_) if (entry.object_id == id) {
        if (entry.count == ~u32{0}) return status::exhausted;
        ++entry.count;
        return status::ok;
    }
    for (auto& entry : references_) if (!entry.count) {
        entry = {id, 1};
        return status::ok;
    }
    return status::no_space;
}
status file_store::release(u64 id, u64 transaction_id) {
    if (!live()) return status::recovery_required;
    for (auto& entry : references_) if (entry.object_id == id && entry.count) {
        if (entry.count == 1) {
            const i32 slot = find_id(current_, id);
            if (slot < 0) return status::corrupt;
            if (!current_.files[slot].name[0]) {
                pending_ = current_;
                const status erased = erase_file(pending_, static_cast<u32>(slot));
                if (erased != status::ok) return erased;
                const status result = publish(transaction_id, backing_.current()->next_object_id);
                if (result != status::ok) return result;
            }
            entry = {};
        } else --entry.count;
        return status::ok;
    }
    return status::invalid;
}
status file_store::create(const char* name, principal who, u32 mode, u64 transaction_id, u64& object_id) {
    object_id = 0;
    if (!live()) return status::recovery_required;
    if (legacy_) return status::invalid;
    if (!valid_name(name) || (mode & ~0777u)) return status::invalid;
    if (!directory_access(who, 3)) return status::denied;
    if (find_name(current_, name) >= 0) return status::exists;
    if (current_.file_count == max_files) return status::no_space;
    const u64 next = backing_.current()->next_object_id;
    if (next == maximum) return status::exhausted;
    pending_ = current_;
    auto& file = pending_.files[pending_.file_count++];
    file = {};
    pending_.roots[pending_.file_count - 1] = {};
    file.object_id = next;
    file.content_generation = 1;
    file.uid = who.uid; file.gid = who.gid; file.mode = mode;
    set_name(file, name);
    const status result = publish(transaction_id, next + 1);
    if (result == status::ok) object_id = next;
    return result;
}
status file_store::read(u64 id, principal who, u64 offset, u8* output, u32 requested, u32& actual) const {
    actual = 0;
    u32 slot = 0;
    const status checked = check_file(id, who, 4, slot);
    if (checked != status::ok) return checked;
    if ((!output && requested) || requested > maximum - offset) return status::invalid;
    const u64 size = current_.files[slot].size;
    if (offset >= size) return status::ok;
    const u32 length = size - offset < requested ? static_cast<u32>(size - offset) : requested;
    for (u32 done = 0; done < length;) {
        const u64 position = offset + done;
        const u32 within = static_cast<u32>(position % block_bytes);
        const u32 bytes = length - done < block_bytes - within ? length - done : block_bytes - within;
        const status loaded = load_page(slot, position / block_bytes, page_buffer_, done != 0);
        if (loaded != status::ok) return loaded;
        __builtin_memcpy(output + done, page_buffer_ + within, bytes);
        done += bytes;
    }
    actual = length;
    return status::ok;
}
status file_store::write(u64 id, principal who, u64 offset, const u8* data, u32 length, u64 transaction_id) {
    u32 slot = 0;
    const status checked = check_file(id, who, 2, slot);
    if (checked != status::ok) return checked;
    if ((!data && length) || length > maximum - offset) return status::invalid;
    if (!length) return status::ok;
    if (current_.files[slot].content_generation == maximum) return status::exhausted;
    const u64 end = offset + length;
    const u64 first = offset / block_bytes, last = (end - 1) / block_bytes;
    u64 needed = last - first + 1;
    for (u32 level = 0; level < tree_levels; ++level)
        needed += (last >> (6 * (level + 1))) - (first >> (6 * (level + 1))) + 1;
    const status prepared = prepare(transaction_id, needed);
    if (prepared != status::ok) return prepared;
    for (u32 done = 0; done < length;) {
        const u64 position = offset + done, index = position / block_bytes;
        const u32 within = static_cast<u32>(position % block_bytes);
        const u32 bytes = length - done < block_bytes - within ? length - done : block_bytes - within;
        if (within || bytes != block_bytes) {
            const status loaded = load_page(slot, index, page_buffer_);
            if (loaded != status::ok) return loaded;
        }
        __builtin_memcpy(page_buffer_ + within, data + done, bytes);
        block_ref page{};
        const status allocated = allocate(page);
        if (allocated != status::ok) return fail(allocated);
        const status written = backing_.write_data(page.block, page_buffer_);
        if (written != status::ok) return fail(written);
        block_digest(page_buffer_, page.digest);
        const status indexed = set_page(pending_.roots[slot], id, tree_levels - 1, 0, index, page);
        if (indexed != status::ok) return indexed;
        done += bytes;
    }
    if (pending_.files[slot].size < end) pending_.files[slot].size = end;
    ++pending_.files[slot].content_generation;
    return publish(transaction_id, backing_.current()->next_object_id);
}
status file_store::truncate(u64 id, principal who, u64 size, u64 transaction_id) {
    u32 slot = 0;
    const status checked = check_file(id, who, 2, slot);
    if (checked != status::ok) return checked;
    if (current_.files[slot].size == size) return status::ok;
    if (current_.files[slot].content_generation == maximum) return status::exhausted;
    status prepared = prepare(transaction_id, 0);
    if (prepared != status::ok) return prepared;
    if (size < current_.files[slot].size) {
        block_ref preview = current_.roots[slot]; u64 needed = 0; bool changed = false;
        const status planned = trim_tree(preview, id, tree_levels - 1, 0, size, true, needed, changed);
        if (planned != status::ok) return planned;
        prepared = prepare(transaction_id, needed);
        if (prepared != status::ok) return prepared;
        needed = 0;
        const status trimmed = trim_tree(pending_.roots[slot], id, tree_levels - 1, 0, size, false, needed, changed);
        if (trimmed != status::ok) return trimmed;
    }
    pending_.files[slot].size = size;
    ++pending_.files[slot].content_generation;
    return publish(transaction_id, backing_.current()->next_object_id);
}
status file_store::chmod(u64 id, principal who, u32 mode, u64 transaction_id) {
    u32 slot = 0;
    const status checked = check_file(id, who, 0, slot);
    if (checked != status::ok) return checked;
    if (mode & ~0777u) return status::invalid;
    if (who.uid && who.uid != current_.files[slot].uid) return status::denied;
    pending_ = current_;
    pending_.files[slot].mode = mode;
    return publish(transaction_id, backing_.current()->next_object_id);
}
status file_store::erase_file(catalog& state, u32 slot) {
    const u64 id = state.files[slot].object_id;
    if (!legacy_) {
        const status cleared = clear_tree(state, state.roots[slot], id, tree_levels - 1, 0);
        if (cleared != status::ok) return cleared;
    }
    state.files[slot] = state.files[--state.file_count];
    state.roots[slot] = state.roots[state.file_count];
    state.files[state.file_count] = {};
    state.roots[state.file_count] = {};
    return status::ok;
}
status file_store::detach_file(catalog& state, u32 slot) {
    if (reference_count(state.files[slot].object_id)) set_name(state.files[slot], "");
    else return erase_file(state, slot);
    return status::ok;
}
status file_store::rename(const char* before, const char* after, principal who, bool replace, u64 transaction_id) {
    if (!live()) return status::recovery_required;
    if (legacy_) return status::invalid;
    if (!valid_name(before) || !valid_name(after)) return status::invalid;
    if (!directory_access(who, 3)) return status::denied;
    const i32 source = find_name(current_, before), target = find_name(current_, after);
    if (source < 0) return status::not_found;
    if (source == target) return status::ok;
    if (target >= 0 && !replace) return status::exists;
    const u64 id = current_.files[source].object_id;
    pending_ = current_;
    if (target >= 0) {
        const status detached = detach_file(pending_, static_cast<u32>(target));
        if (detached != status::ok) return detached;
    }
    set_name(pending_.files[find_id(pending_, id)], after);
    return publish(transaction_id, backing_.current()->next_object_id);
}
status file_store::unlink(const char* name, principal who, u64 transaction_id) {
    if (!live()) return status::recovery_required;
    if (legacy_) return status::invalid;
    if (!valid_name(name)) return status::invalid;
    if (!directory_access(who, 3)) return status::denied;
    const i32 slot = find_name(current_, name);
    if (slot < 0) return status::not_found;
    pending_ = current_;
    const status detached = detach_file(pending_, static_cast<u32>(slot));
    if (detached != status::ok) return detached;
    return publish(transaction_id, backing_.current()->next_object_id);
}
}
