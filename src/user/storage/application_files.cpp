// SPDX-License-Identifier: Apache-2.0
#include "application_files.hpp"

namespace xos::user::application_volume {
namespace {
constexpr u64 maximum = ~u64{0};
constexpr u32 header_bytes = 64, record_bytes = 112, page_record_bytes = block_bytes + 16;
static_assert(header_bytes + max_files * record_bytes + max_file_pages * page_record_bytes <= max_snapshot_bytes);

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
        if (state.files[i].name[0] && same_name(state.files[i].name, name)) return i;
    return -1;
}
i32 file_store::find_id(const catalog& state, u64 id) {
    for (u32 i = 0; i < state.file_count; ++i) if (state.files[i].object_id == id) return i;
    return -1;
}
i32 file_store::find_page(const catalog& state, u64 id, u64 page) {
    for (u32 i = 0; i < state.page_count; ++i)
        if (state.pages[i].object_id == id && state.pages[i].index == page) return i;
    return -1;
}
status file_store::check_file(u64 id, principal who, u32 rights, u32& slot) const {
    if (!live()) return status::recovery_required;
    const i32 found = find_id(current_, id);
    if (found < 0) return status::not_found;
    slot = static_cast<u32>(found);
    const auto& file = current_.files[slot];
    return permits(who, file.uid, file.gid, file.mode, rights) ? status::ok : status::denied;
}

u64 file_store::encode() {
    const u64 length = header_bytes + pending_.file_count * record_bytes + pending_.page_count * page_record_bytes;
    __builtin_memset(encoded_, 0, static_cast<usize>(length));
    __builtin_memcpy(encoded_, "XOSFILE1", 8);
    write_le(encoded_ + 8, 2, 4);
    write_le(encoded_ + 12, pending_.file_count, 4);
    write_le(encoded_ + 16, pending_.page_count, 4);
    write_le(encoded_ + 20, pending_.owner.uid, 4);
    write_le(encoded_ + 24, pending_.owner.gid, 4);
    write_le(encoded_ + 28, pending_.mode, 4);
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
    }
    for (u32 i = 0; i < pending_.page_count; ++i, offset += page_record_bytes) {
        const auto& page = pending_.pages[i];
        write_le(encoded_ + offset, page.object_id, 8);
        write_le(encoded_ + offset + 8, page.index, 8);
        __builtin_memcpy(encoded_ + offset + 16, page.bytes, block_bytes);
    }
    return length;
}

bool file_store::decode(u64 length, u64 next_object_id) {
    if (length < header_bytes || __builtin_memcmp(encoded_, "XOSFILE1", 8) ||
        !zero(encoded_ + 32, 32)) return false;
    const u64 version = read_le(encoded_ + 8, 4);
    if (version != 1 && version != 2) return false;
    pending_ = {};
    pending_.file_count = static_cast<u32>(read_le(encoded_ + 12, 4));
    pending_.page_count = static_cast<u32>(read_le(encoded_ + 16, 4));
    pending_.owner.uid = static_cast<u32>(read_le(encoded_ + 20, 4));
    pending_.owner.gid = static_cast<u32>(read_le(encoded_ + 24, 4));
    pending_.mode = static_cast<u32>(read_le(encoded_ + 28, 4));
    if (pending_.file_count > max_files || pending_.page_count > max_file_pages || (pending_.mode & ~0777u) ||
        length != header_bytes + pending_.file_count * record_bytes + pending_.page_count * page_record_bytes) return false;
    u64 offset = header_bytes;
    for (u32 i = 0; i < pending_.file_count; ++i, offset += record_bytes) {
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
            (file.mode & ~0777u) || count > max_name_bytes || !zero(bytes + 40 + count, record_bytes - 40 - count)) return false;
        __builtin_memcpy(file.name, bytes + 40, static_cast<usize>(count));
        if ((!count && version == 1) || (count && !valid_name(file.name)) ||
            name_length(file.name) != count) return false;
        for (u32 previous = 0; previous < i; ++previous)
            if (file.object_id == pending_.files[previous].object_id ||
                (count && same_name(file.name, pending_.files[previous].name))) return false;
    }
    for (u32 i = 0; i < pending_.page_count; ++i, offset += page_record_bytes) {
        auto& page = pending_.pages[i];
        page.object_id = read_le(encoded_ + offset, 8);
        page.index = read_le(encoded_ + offset + 8, 8);
        const i32 slot = find_id(pending_, page.object_id);
        if (slot < 0) return false;
        const u64 size = pending_.files[slot].size;
        if (!size || page.index > (size - 1) / block_bytes) return false;
        for (u32 previous = 0; previous < i; ++previous)
            if (page.object_id == pending_.pages[previous].object_id && page.index == pending_.pages[previous].index) return false;
        __builtin_memcpy(page.bytes, encoded_ + offset + 16, block_bytes);
        if (page.index == size / block_bytes && size % block_bytes &&
            !zero(page.bytes + size % block_bytes, block_bytes - size % block_bytes)) return false;
    }
    return true;
}

status file_store::recover() {
    ready_ = false;
    for (auto& entry : references_) entry = {};
    status result = backing_.recover();
    if (result != status::ok) return result;
    u64 length = 0;
    result = backing_.read_snapshot(encoded_, sizeof(encoded_), length);
    if (result != status::ok) return result;
    if (!length) return status::unformatted;
    if (!decode(length, backing_.current()->next_object_id)) return status::corrupt;
    current_ = pending_;
    sequence_ = backing_.current()->sequence;
    ready_ = true;
    bool orphans = false;
    for (u32 i = 0; i < pending_.file_count;) {
        if (pending_.files[i].name[0]) { ++i; continue; }
        erase_file(pending_, i);
        orphans = true;
    }
    if (orphans) {
        const auto root = *backing_.current();
        if (root.transaction_id == maximum) { ready_ = false; return status::exhausted; }
        result = publish(root.transaction_id + 1, root.next_object_id);
        if (result != status::ok) { ready_ = false; return result; }
    }
    return status::ok;
}
status file_store::publish(u64 transaction_id, u64 next_object_id) {
    const auto* root = backing_.current();
    if (!root) { ready_ = false; return status::recovery_required; }
    const u64 sequence = root->sequence;
    const u64 length = encode();
    const status result = backing_.commit(sequence, transaction_id, next_object_id, encoded_, length);
    if (result == status::ok) { current_ = pending_; sequence_ = backing_.current()->sequence; ready_ = true; }
    else if (!backing_.current()) ready_ = false;
    return result;
}
status file_store::initialize(principal owner, u32 mode, u64 transaction_id) {
    const auto* root = backing_.current();
    if (!root) return status::recovery_required;
    if (root->snapshot_bytes) return status::exists;
    if (mode & ~0777u) return status::invalid;
    pending_ = {};
    pending_.owner = owner;
    pending_.mode = mode;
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
                erase_file(pending_, static_cast<u32>(slot));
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
    if (!valid_name(name) || (mode & ~0777u)) return status::invalid;
    if (!directory_access(who, 3)) return status::denied;
    if (find_name(current_, name) >= 0) return status::exists;
    if (current_.file_count == max_files) return status::no_space;
    const u64 next = backing_.current()->next_object_id;
    if (next == maximum) return status::exhausted;
    pending_ = current_;
    auto& file = pending_.files[pending_.file_count++];
    file = {};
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
        const i32 page = find_page(current_, id, position / block_bytes);
        if (page < 0) __builtin_memset(output + done, 0, bytes);
        else __builtin_memcpy(output + done, current_.pages[page].bytes + within, bytes);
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
    if (last - first >= max_file_pages) return status::no_space;
    u32 needed = 0;
    for (u64 page = first; page <= last; ++page) if (find_page(current_, id, page) < 0) ++needed;
    if (needed > max_file_pages - current_.page_count) return status::no_space;
    pending_ = current_;
    for (u32 done = 0; done < length;) {
        const u64 position = offset + done, index = position / block_bytes;
        const u32 within = static_cast<u32>(position % block_bytes);
        const u32 bytes = length - done < block_bytes - within ? length - done : block_bytes - within;
        i32 page = find_page(pending_, id, index);
        if (page < 0) {
            page = static_cast<i32>(pending_.page_count++);
            pending_.pages[page] = {};
            pending_.pages[page].object_id = id;
            pending_.pages[page].index = index;
        }
        __builtin_memcpy(pending_.pages[page].bytes + within, data + done, bytes);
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
    pending_ = current_;
    for (u32 i = 0; i < pending_.page_count;) {
        auto& page = pending_.pages[i];
        if (page.object_id != id) { ++i; continue; }
        if (!size || page.index > (size - 1) / block_bytes) {
            page = pending_.pages[--pending_.page_count];
            pending_.pages[pending_.page_count] = {};
            continue;
        }
        if (page.index == size / block_bytes && size % block_bytes)
            __builtin_memset(page.bytes + size % block_bytes, 0, block_bytes - size % block_bytes);
        ++i;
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
void file_store::erase_file(catalog& state, u32 slot) {
    const u64 id = state.files[slot].object_id;
    state.files[slot] = state.files[--state.file_count];
    state.files[state.file_count] = {};
    for (u32 i = 0; i < state.page_count;) {
        if (state.pages[i].object_id != id) { ++i; continue; }
        state.pages[i] = state.pages[--state.page_count];
        state.pages[state.page_count] = {};
    }
}
void file_store::detach_file(catalog& state, u32 slot) {
    if (reference_count(state.files[slot].object_id)) set_name(state.files[slot], "");
    else erase_file(state, slot);
}
status file_store::rename(const char* before, const char* after, principal who, bool replace, u64 transaction_id) {
    if (!live()) return status::recovery_required;
    if (!valid_name(before) || !valid_name(after)) return status::invalid;
    if (!directory_access(who, 3)) return status::denied;
    const i32 source = find_name(current_, before), target = find_name(current_, after);
    if (source < 0) return status::not_found;
    if (source == target) return status::ok;
    if (target >= 0 && !replace) return status::exists;
    const u64 id = current_.files[source].object_id;
    pending_ = current_;
    if (target >= 0) detach_file(pending_, static_cast<u32>(target));
    set_name(pending_.files[find_id(pending_, id)], after);
    return publish(transaction_id, backing_.current()->next_object_id);
}
status file_store::unlink(const char* name, principal who, u64 transaction_id) {
    if (!live()) return status::recovery_required;
    if (!valid_name(name)) return status::invalid;
    if (!directory_access(who, 3)) return status::denied;
    const i32 slot = find_name(current_, name);
    if (slot < 0) return status::not_found;
    pending_ = current_;
    detach_file(pending_, static_cast<u32>(slot));
    return publish(transaction_id, backing_.current()->next_object_id);
}
}
