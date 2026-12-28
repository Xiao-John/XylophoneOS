// SPDX-License-Identifier: MIT AND LicenseRef-MITNC-1.0
// Historical MIT base and pre-migration Apache-2.0 grants are retained.
#include <xos/memory.hpp>

namespace xos {
namespace {
// Dense metadata indexes usable RAM only: a high firmware bank does not
// require an array covering the hole below it. The logical byte layout can
// span multiple RAM extents planned before the allocator publishes pages.
struct bank { u64 begin; u32 pages, index; };
struct physical_range { u64 begin, end; };
struct metadata_extent { u64 physical, bytes; };
constexpr u32 metadata_extent_capacity = max_memory_regions + 3;
constexpr u64 used_bitmap = 0;
metadata_extent metadata_extents[metadata_extent_capacity];
u32 metadata_extent_count;
u64 bitmap_bytes;
bank banks[max_memory_regions];
u32 bank_count;
memory_region firmware_map[max_memory_regions];
u32 firmware_count;
u32 unique_user_pages, total_user_references;
u32 managed_pages, free_page_count, allocated_page_count;
u32 next_alloc_hint;
// One hint per physical MiB. A final user release means at least one page
// was backed. A cold hole in a sparse VM may have no host backing at all.
u64 released_user[(max_managed_phys >> 20) / 64];
u32 released_words;
u64 cold_ceiling;
void note_release(u64 physical, bool user) {
    const u32 slot = static_cast<u32>(physical >> 20);
    const u64 end = u64{slot + 1} << 20;
    if (end > cold_ceiling) cold_ceiling = end;
    if (!user) return;
    released_user[slot / 64] |= u64{1} << (slot % 64);
    if (released_words <= slot / 64) released_words = slot / 64 + 1;
}
u64 usable_bytes, managed_high, first_allocatable, metadata_bytes;
i64 self_test_allocations = -1;
constexpr u32 invalid_index = ~u32{0};

u64 align_up(u64 value) { return (value + page_size - 1) & ~(page_size - 1); }
template<class cell>
cell& metadata_at(u64 offset) {
    for (u32 i = 0; i < metadata_extent_count; ++i) {
        const auto& extent = metadata_extents[i];
        if (offset < extent.bytes) {
            auto* begin = static_cast<u8*>(physical_pointer(extent.physical));
            return *reinterpret_cast<cell*>(begin + offset);
        }
        offset -= extent.bytes;
    }
    // Reaching this point would violate the dense index and layout invariant.
    __builtin_trap();
}
u64& bitmap_word(u64 begin, u32 index) {
    return metadata_at<u64>(begin + u64{index / 64} * sizeof(u64));
}
bool bit_test(u64 begin, u32 index) { return bitmap_word(begin, index) & (u64{1} << (index % 64)); }
bool bit_set(u64 begin, u32 index) {
    auto& word = bitmap_word(begin, index);
    const u64 mask = u64{1} << (index % 64);
    const bool changed = !(word & mask);
    word |= mask;
    return changed;
}
void bit_clear(u64 begin, u32 index) { bitmap_word(begin, index) &= ~(u64{1} << (index % 64)); }
u32& user_reference(u32 index) {
    return metadata_at<u32>(2 * bitmap_bytes + u64{index} * sizeof(u32));
}
u32 page_index(u64 physical) {
    if (physical % page_size) return invalid_index;
    for (u32 i = 0; i < bank_count; ++i) {
        const auto& b = banks[i];
        if (physical >= b.begin && physical - b.begin < u64{b.pages} * page_size)
            return b.index + static_cast<u32>((physical - b.begin) / page_size);
    }
    return invalid_index;
}
u64 page_address(u32 index) {
    for (u32 i = 0; i < bank_count; ++i) {
        const auto& b = banks[i];
        if (index >= b.index && index - b.index < b.pages)
            return b.begin + u64{index - b.index} * page_size;
    }
    return 0;
}
// For aligned bounds, a physical half-open range maps to a dense half-open
// range. Bounds in the same firmware hole map to the same index.
u32 first_page_at_or_above(u64 address) {
    if (address <= first_allocatable) return 0;
    if (address >= managed_high) return managed_pages;
    for (u32 i = 0; i < bank_count; ++i) {
        const auto& b = banks[i];
        if (address <= b.begin) return b.index;
        if (address - b.begin < u64{b.pages} * page_size)
            return b.index + static_cast<u32>((address - b.begin) / page_size);
    }
    return managed_pages;
}
u32 find_page_by_usage(u32 begin, u32 end, bool used) {
    for (u32 index = begin; index < end; index = (index | 63u) + 1) {
        const u64 word = bitmap_word(used_bitmap, index);
        const u64 matches = (used ? word : ~word) & (~u64{0} << (index % 64));
        if (!matches) continue;
        const u32 page = (index & ~63u) + static_cast<u32>(__builtin_ctzll(matches));
        return page < end ? page : invalid_index;
    }
    return invalid_index;
}
void reserve(u64 begin, u64 end) {
    for (u32 i = 0; i < bank_count; ++i) {
        const auto& b = banks[i];
        const u64 lo = begin > b.begin ? begin : b.begin;
        const u64 bank_end = b.begin + u64{b.pages} * page_size;
        const u64 hi = end < bank_end ? end : bank_end;
        if (lo >= hi) continue;
        const u32 after = b.index + static_cast<u32>((hi - b.begin) / page_size);
        for (u32 p = b.index + static_cast<u32>((lo - b.begin) / page_size); p < after; ++p) {
            if (bit_set(used_bitmap, p)) --free_page_count;
        }
    }
}
bool intersects(u64 a, u64 end, u64 b, u64 other_end) { return a < other_end && b < end; }
void zero_pages(u64 physical, u32 count) {
    auto* words = static_cast<volatile u64*>(physical_pointer(physical));
    for (u64 i = 0; i < u64{count} * page_size / sizeof(u64); ++i) words[i] = 0;
}
bool take_metadata_range(u64 begin, u64 end, u64& remaining, bool allow_split) {
    if (begin >= end || (!allow_split && end - begin < remaining)) return true;
    if (metadata_extent_count == metadata_extent_capacity) return false;
    const u64 bytes = end - begin < remaining ? end - begin : remaining;
    metadata_extents[metadata_extent_count++] = {begin, bytes};
    remaining -= bytes;
    return true;
}

bool plan_metadata(const physical_range (&boot_ranges)[2], physical_range search,
                   bool allow_split, u64& remaining) {
    for (u32 i = 0; i < bank_count && remaining; ++i) {
        const auto& b = banks[i];
        u64 cursor = b.begin > search.begin ? b.begin : search.begin;
        const u64 bank_end = b.begin + u64{b.pages} * page_size;
        const u64 end = bank_end < search.end ? bank_end : search.end;
        if (cursor >= end) continue;
        for (const auto& range : boot_ranges) {
            if (range.begin >= range.end || range.end <= cursor) continue;
            if (range.begin >= end) break;
            if (!take_metadata_range(cursor, range.begin, remaining, allow_split)) return false;
            if (!remaining) return true;
            cursor = range.end < end ? range.end : end;
        }
        if (!take_metadata_range(cursor, end, remaining, allow_split)) return false;
    }
    return true;
}
bool allocation_budget(u32 count) {
    return self_test_allocations < 0 || u64(self_test_allocations) >= count;
}
void claim(u32 index, u32 count, bool user_pages) {
    for (u32 i = 0; i < count; ++i) {
        bit_set(used_bitmap, index + i); bit_set(bitmap_bytes, index + i);
        user_reference(index + i) = user_pages ? 1 : 0;
    }
    free_page_count -= count; allocated_page_count += count;
    if (user_pages) { unique_user_pages += count; total_user_references += count; }
    if (self_test_allocations > 0) self_test_allocations -= count;
}
memory_result contiguous(u32 count, u64 alignment, u64 limit, bool user_pages, u64* physical) {
    if (!physical || !count || alignment < page_size || alignment > max_managed_phys ||
        (alignment & (alignment - 1))) return memory_result::invalid;
    if (count > free_page_count || !allocation_budget(count) ||
        (user_pages && total_user_references > ~u32{0} - count)) return memory_result::out_of_memory;
    const u64 bytes = u64{count} * page_size;
    for (u32 i = 0; i < bank_count; ++i) {
        const auto& b = banks[i];
        if (b.begin >= limit) break;
        u64 end = b.begin + u64{b.pages} * page_size;
        if (end > limit) end = limit;
        u64 address = (b.begin + alignment - 1) & ~(alignment - 1);
        while (address < end && bytes <= end - address) {
            const u32 index = b.index + static_cast<u32>((address - b.begin) / page_size);
            const u32 occupied = find_page_by_usage(index, index + count, true);
            if (occupied == invalid_index) {
                claim(index, count, user_pages); zero_pages(address, count);
                *physical = address; return memory_result::none;
            }
            // Starts through the occupied page cannot fit. Skip the full run
            // of occupied pages and stop looking where a block cannot fit.
            const u32 past_last_start = b.index + static_cast<u32>((end - b.begin) / page_size) - count + 1;
            const u32 next = find_page_by_usage(occupied + 1, past_last_start, false);
            if (next == invalid_index) break;
            const u64 next_address = b.begin + u64{next - b.index} * page_size;
            address = (next_address + alignment - 1) & ~(alignment - 1);
        }
    }
    return memory_result::out_of_memory;
}
}

bool physical_range_overlaps_ram(u64 physical, u64 bytes) {
    if (!bytes || bytes > ~u64{0} - physical) return true;
    for (u32 i = 0; i < firmware_count; ++i) {
        const auto& region = firmware_map[i];
        if (region.kind != memory_kind::reserved &&
            intersects(physical, physical + bytes, region.base, region.base + region.length)) return true;
    }
    return false;
}

void memory_init(const boot_info& info, const memory_region* regions) {
    bank_count = 0; firmware_count = 0;
    for (auto& word : released_user) word = 0;
    released_words = 0;
    cold_ceiling = max_managed_phys;
    metadata_extent_count = 0; bitmap_bytes = 0;
    unique_user_pages = 0; total_user_references = 0;
    managed_pages = 0; free_page_count = 0; allocated_page_count = 0; next_alloc_hint = 0;
    usable_bytes = 0; managed_high = 0; first_allocatable = 0; metadata_bytes = 0;
    self_test_allocations = -1;
    const u64 limit = supported_physical_address_limit();
    if (!regions || !info.region_count || info.region_count > max_memory_regions ||
        !limit || limit > max_managed_phys || info.reserved_low_end >= limit) return;
    for (u32 i = 0; i < info.region_count; ++i) {
        const auto& region = regions[i];
        if (!region.length || region.length > ~u64{0} - region.base) return;
        for (u32 j = 0; j < i; ++j)
            if (intersects(region.base, region.base + region.length,
                           regions[j].base, regions[j].base + regions[j].length)) return;
        firmware_map[firmware_count++] = region;
    }
    const u64 low = align_up(info.reserved_low_end);
    for (u32 i = 0; i < info.region_count; ++i) {
        const auto& region = regions[i];
        if (region.kind != memory_kind::usable) continue;
        usable_bytes = region.length > ~u64{0} - usable_bytes ? ~u64{0} : usable_bytes + region.length;
        u64 end = region.base + region.length;
        if (end > limit) end = limit;
        end &= ~(page_size - 1);
        u64 begin = region.base > low ? region.base : low;
        if (begin >= end) continue;
        begin = align_up(begin);
        if (begin >= end) continue;
        // Sort independent of firmware order; indexes are assigned below.
        u32 position = bank_count;
        while (position && banks[position - 1].begin > begin) {
            banks[position] = banks[position - 1]; --position;
        }
        banks[position] = {begin, static_cast<u32>((end - begin) / page_size), 0};
        ++bank_count;
    }
    if (!bank_count) return;
    for (u32 i = 0; i < bank_count; ++i) {
        banks[i].index = managed_pages; managed_pages += banks[i].pages;
    }
    bitmap_bytes = u64{(managed_pages + 63) / 64} * sizeof(u64);
    metadata_bytes = align_up(2 * bitmap_bytes + u64{managed_pages} * sizeof(u32));
    physical_range kernel{info.kernel_start & ~(page_size - 1), align_up(info.kernel_end)};
    physical_range payload{};
    if (info.reserved) {
        const auto& descriptor = *reinterpret_cast<const boot_payload_descriptor*>(info.reserved);
        payload = {descriptor.address & ~(page_size - 1), align_up(descriptor.address + descriptor.size)};
    }
    const bool payload_first = payload.begin < kernel.begin;
    const physical_range boot_ranges[2] = {
        payload_first ? payload : kernel, payload_first ? kernel : payload,
    };
    // Preserve the previous one-extent choice where it fits. The split plan
    // prefers RAM above DMA32. Two boot reservations and the DMA32 boundary
    // can split the original banks into at most three additional extents.
    u64 remaining = metadata_bytes;
    if (!plan_metadata(boot_ranges, {0, limit}, false, remaining) || remaining) {
        const u64 low_limit = limit < dma32_physical_limit ? limit : dma32_physical_limit;
        metadata_extent_count = 0;
        remaining = metadata_bytes;
        if (!plan_metadata(boot_ranges, {low_limit, limit}, true, remaining) ||
            !plan_metadata(boot_ranges, {0, low_limit}, true, remaining) || remaining) {
            bank_count = 0;
            managed_pages = 0;
            metadata_extent_count = 0;
            metadata_bytes = 0;
            return;
        }
    }
    for (u32 i = 0; i < metadata_extent_count; ++i) {
        const auto& extent = metadata_extents[i];
        zero_pages(extent.physical, static_cast<u32>(extent.bytes / page_size));
    }
    // Charge each zero-to-one transition once, even for overlapping boot ranges.
    free_page_count = managed_pages;
    reserve(kernel.begin, kernel.end);
    reserve(payload.begin, payload.end);
    for (u32 i = 0; i < metadata_extent_count; ++i) {
        const auto& extent = metadata_extents[i];
        reserve(extent.physical, extent.physical + extent.bytes);
    }
    first_allocatable = banks[0].begin;
    managed_high = banks[bank_count - 1].begin + u64{banks[bank_count - 1].pages} * page_size;
}

memory_stats memory_status() {
    return {usable_bytes, u64{managed_pages} * page_size, first_allocatable, managed_high,
            managed_pages, free_page_count, allocated_page_count,
            managed_pages - free_page_count - allocated_page_count, metadata_bytes,
            supported_physical_address_limit()};
}

namespace {
memory_result allocate_single(u64 minimum, u64 limit, bool user_page, u64* physical) {
    if (!physical || minimum % page_size || limit % page_size || minimum >= limit ||
        limit > supported_physical_address_limit()) return memory_result::invalid;
    if (!free_page_count || !allocation_budget(1)) return memory_result::out_of_memory;
    const u32 begin = first_page_at_or_above(minimum);
    const u32 end = first_page_at_or_above(limit);
    // Preserve the rotation from the current hint, restricted to this range.
    u32 start = next_alloc_hint;
    if (start < begin) start = begin;
    if (start > end) start = end;
    u32 page = find_page_by_usage(start, end, false);
    if (page == invalid_index) page = find_page_by_usage(begin, start, false);
    if (page == invalid_index) return memory_result::out_of_memory;
    const u64 address = page_address(page);
    claim(page, 1, user_page);
    next_alloc_hint = (page + 1) % managed_pages;
    zero_pages(address, 1);
    *physical = address;
    return memory_result::none;
}
// The caller has checked allocation and removed any final user reference.
void release_claim(u32 index) {
    bit_clear(bitmap_bytes, index); bit_clear(used_bitmap, index);
    ++free_page_count; --allocated_page_count;
    if (index < next_alloc_hint) next_alloc_hint = index;
}
}

memory_result allocate_page(u64* physical) {
    return allocate_single(0, supported_physical_address_limit(), false, physical);
}
memory_result allocate_page_in_range(u64 minimum, u64 limit, u64* physical) {
    return allocate_single(minimum, limit, false, physical);
}
memory_result release_page(u64 physical) {
    const u32 index = page_index(physical);
    if (index == invalid_index || !bit_test(bitmap_bytes, index) || user_reference(index))
        return memory_result::invalid;
    release_claim(index);
    note_release(physical, false);
    return memory_result::none;
}
// Reserve a whole aligned MiB without touching its
// contents. Ordinary allocation zeroes frames before their next use.
memory_result lend_free_extent(u64* physical) {
    constexpr u32 pages = 256;
    constexpr u64 bytes = pages * page_size;
    if (!physical || free_page_count < 32768 + pages || !allocation_budget(pages))
        return memory_result::out_of_memory;
    // Hints never confer ownership. Recheck the complete physical range,
    // including holes and any pages reallocated since the last release.
    while (released_words) {
        auto& word = released_user[released_words - 1];
        if (!word) { --released_words; continue; }
        const u32 bit = 63u - static_cast<u32>(__builtin_clzll(word));
        word &= ~(u64{1} << bit);
        const u64 base = u64{(released_words - 1) * 64 + bit} * bytes;
        const u32 index = page_index(base);
        if (index == invalid_index || page_index(base + bytes - page_size) != index + pages - 1 ||
            find_page_by_usage(index, index + pages, true) != invalid_index) continue;
        claim(index, pages, false);
        *physical = base;
        return memory_result::none;
    }
    const u64 ceiling = cold_ceiling;
    for (u32 i = bank_count; i; --i) {
        const auto& b = banks[i - 1];
        const u64 end = b.begin + u64{b.pages} * page_size;
        u64 cursor = (end < ceiling ? end : ceiling) & ~(bytes - 1);
        while (cursor >= b.begin + bytes) {
            cursor -= bytes;
            const u32 index = b.index + static_cast<u32>((cursor - b.begin) / page_size);
            if (find_page_by_usage(index, index + pages, true) != invalid_index) continue;
            claim(index, pages, false);
            cold_ceiling = cursor;
            *physical = cursor;
            return memory_result::none;
        }
    }
    return memory_result::out_of_memory;
}

memory_result allocate_kernel_pages(u32 count, u64* physical) {
    return contiguous(count, page_size, supported_physical_address_limit(), false, physical);
}
memory_result release_kernel_pages(u64 physical, u32 count) {
    if (!count || count > managed_pages || u64{count} * page_size > max_managed_phys ||
        physical > max_managed_phys - u64{count} * page_size) return memory_result::invalid;
    for (u32 i = 0; i < count; ++i) {
        const u32 index = page_index(physical + u64{i} * page_size);
        if (index == invalid_index || !bit_test(bitmap_bytes, index) || user_reference(index))
            return memory_result::invalid;
    }
    for (u32 i = 0; i < count; ++i) (void)release_page(physical + u64{i} * page_size);
    return memory_result::none;
}
void memory_self_test_fail_after(i64 count) { self_test_allocations = count; }
i64 memory_self_test_remaining() { return self_test_allocations; }
memory_result allocate_user_page(u64* physical) {
    if (total_user_references == ~u32{0}) return memory_result::out_of_memory;
    return allocate_single(0, supported_physical_address_limit(), true, physical);
}
u32 user_page_references(u64 physical) {
    const u32 index = page_index(physical);
    return index == invalid_index ? 0 : user_reference(index);
}
memory_result allocate_contiguous_user_pages(u32 count, u64 alignment, u64* physical) {
    return contiguous(count, alignment, dma32_physical_limit, true, physical);
}
memory_result retain_user_page(u64 physical) {
    const u32 index = page_index(physical);
    if (index == invalid_index) return memory_result::invalid;
    auto& references = user_reference(index);
    if (!references || references == ~u32{0} || total_user_references == ~u32{0}) return memory_result::invalid;
    ++references; ++total_user_references;
    return memory_result::none;
}
memory_result release_user_page(u64 physical) {
    const u32 index = page_index(physical);
    if (index == invalid_index) return memory_result::invalid;
    auto& references = user_reference(index);
    if (!references || (references == 1 && !bit_test(bitmap_bytes, index))) return memory_result::invalid;
    --references; --total_user_references;
    if (!references) {
        --unique_user_pages;
        note_release(physical, true);
        release_claim(index);
    }
    return memory_result::none;
}
user_page_stats user_pages_status() { return {unique_user_pages, total_user_references}; }
const char* memory_result_name(memory_result result) {
    switch (result) {
    case memory_result::none: return "ok";
    case memory_result::invalid: return "invalid";
    case memory_result::out_of_memory: return "out_of_memory";
    case memory_result::already_mapped: return "already_mapped";
    case memory_result::not_mapped: return "not_mapped";
    }
    return "unknown";
}
}
