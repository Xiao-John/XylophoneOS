// SPDX-License-Identifier: MIT AND Apache-2.0
// Historical MIT base; XOS changes from 2026-10-24 are Apache-2.0.
#include <xos/memory.hpp>

namespace xos {
namespace {
// Dense metadata indexes usable RAM only: a high firmware bank does not
// require an array covering the hole below it. No allocator is needed to boot
// the allocator; one suitable RAM extent owns its metadata permanently.
struct bank { u64 begin; u32 pages, index; };
bank banks[max_memory_regions];
u32 bank_count;
memory_region firmware_map[max_memory_regions];
u32 firmware_count;
u64* used_bitmap;
u64* allocated_bitmap;
u32* user_references;
u32 unique_user_pages, total_user_references;
u32 managed_pages, free_page_count, allocated_page_count;
u32 next_alloc_hint;
u64 usable_bytes, managed_high, first_allocatable, metadata_begin, metadata_bytes;
i64 self_test_allocations = -1;
constexpr u32 invalid_index = ~u32{0};

u64 align_up(u64 value) { return (value + page_size - 1) & ~(page_size - 1); }
bool bit_test(const u64* map, u32 index) { return map[index / 64] & (u64{1} << (index % 64)); }
void bit_set(u64* map, u32 index) { map[index / 64] |= u64{1} << (index % 64); }
void bit_clear(u64* map, u32 index) { map[index / 64] &= ~(u64{1} << (index % 64)); }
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
void reserve(u64 begin, u64 end) {
    for (u32 i = 0; i < bank_count; ++i) {
        const auto& b = banks[i];
        const u64 lo = begin > b.begin ? begin : b.begin;
        const u64 bank_end = b.begin + u64{b.pages} * page_size;
        const u64 hi = end < bank_end ? end : bank_end;
        if (lo >= hi) continue;
        for (u32 p = b.index + static_cast<u32>((lo - b.begin) / page_size);
             p < b.index + static_cast<u32>((hi - b.begin) / page_size); ++p) bit_set(used_bitmap, p);
    }
}
bool intersects(u64 a, u64 end, u64 b, u64 other_end) { return a < other_end && b < end; }
void zero_pages(u64 physical, u32 count) {
    auto* words = static_cast<volatile u64*>(physical_pointer(physical));
    for (u64 i = 0; i < u64{count} * page_size / sizeof(u64); ++i) words[i] = 0;
}
bool allocation_budget(u32 count) {
    return self_test_allocations < 0 || u64(self_test_allocations) >= count;
}
void claim(u32 index, u32 count, bool user_pages) {
    for (u32 i = 0; i < count; ++i) {
        bit_set(used_bitmap, index + i); bit_set(allocated_bitmap, index + i);
        user_references[index + i] = user_pages ? 1 : 0;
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
        u64 end = b.begin + u64{b.pages} * page_size;
        if (end > limit) end = limit;
        u64 address = (b.begin + alignment - 1) & ~(alignment - 1);
        while (address < end && bytes <= end - address) {
            const u32 index = b.index + static_cast<u32>((address - b.begin) / page_size);
            u32 available = 0;
            while (available < count && !bit_test(used_bitmap, index + available)) ++available;
            if (available == count) {
                claim(index, count, user_pages); zero_pages(address, count);
                *physical = address; return memory_result::none;
            }
            // Skip the first occupied page, rather than repeatedly scanning
            // every prefix of a large partially available run.
            address = (address + u64{available + 1} * page_size + alignment - 1) & ~(alignment - 1);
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
    used_bitmap = nullptr; allocated_bitmap = nullptr; user_references = nullptr;
    unique_user_pages = 0; total_user_references = 0;
    managed_pages = 0; free_page_count = 0; allocated_page_count = 0; next_alloc_hint = 0;
    usable_bytes = 0; managed_high = 0; first_allocatable = 0; metadata_begin = 0; metadata_bytes = 0;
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
    const u64 bitmap_bytes = u64{(managed_pages + 63) / 64} * sizeof(u64);
    metadata_bytes = align_up(2 * bitmap_bytes + u64{managed_pages} * sizeof(u32));
    const u64 kernel_first = info.kernel_start & ~(page_size - 1);
    const u64 kernel_last = align_up(info.kernel_end);
    u64 payload_first = 0, payload_last = 0;
    if (info.reserved) {
        const auto& payload = *reinterpret_cast<const boot_payload_descriptor*>(info.reserved);
        payload_first = payload.address & ~(page_size - 1);
        payload_last = align_up(payload.address + payload.size);
    }
    for (u32 i = 0; i < bank_count && !metadata_begin; ++i) {
        u64 candidate = banks[i].begin;
        const u64 end = candidate + u64{banks[i].pages} * page_size;
        while (candidate < end && metadata_bytes <= end - candidate) {
            if (intersects(candidate, candidate + metadata_bytes, kernel_first, kernel_last)) {
                candidate = kernel_last; continue;
            }
            if (intersects(candidate, candidate + metadata_bytes, payload_first, payload_last)) {
                candidate = payload_last; continue;
            }
            metadata_begin = candidate; break;
        }
    }
    if (!metadata_begin) { bank_count = 0; managed_pages = 0; metadata_bytes = 0; return; }
    used_bitmap = static_cast<u64*>(physical_pointer(metadata_begin));
    allocated_bitmap = reinterpret_cast<u64*>(reinterpret_cast<u8*>(used_bitmap) + bitmap_bytes);
    user_references = reinterpret_cast<u32*>(reinterpret_cast<u8*>(allocated_bitmap) + bitmap_bytes);
    zero_pages(metadata_begin, static_cast<u32>(metadata_bytes / page_size));
    reserve(kernel_first, kernel_last); reserve(payload_first, payload_last);
    reserve(metadata_begin, metadata_begin + metadata_bytes);
    for (u32 page = 0; page < managed_pages; ++page) if (!bit_test(used_bitmap, page)) ++free_page_count;
    first_allocatable = banks[0].begin;
    managed_high = banks[bank_count - 1].begin + u64{banks[bank_count - 1].pages} * page_size;
}

memory_stats memory_status() {
    return {usable_bytes, u64{managed_pages} * page_size, first_allocatable, managed_high,
            managed_pages, free_page_count, allocated_page_count,
            managed_pages - free_page_count - allocated_page_count, metadata_bytes,
            supported_physical_address_limit()};
}
memory_result allocate_page(u64* physical) {
    return allocate_page_in_range(0, supported_physical_address_limit(), physical);
}
memory_result allocate_page_in_range(u64 minimum, u64 limit, u64* physical) {
    if (!physical || minimum % page_size || limit % page_size || minimum >= limit ||
        limit > supported_physical_address_limit()) return memory_result::invalid;
    if (!free_page_count || !allocation_budget(1)) return memory_result::out_of_memory;
    for (u32 offset = 0; offset < managed_pages; ++offset) {
        const u32 page = (next_alloc_hint + offset) % managed_pages;
        if (bit_test(used_bitmap, page)) continue;
        const u64 address = page_address(page);
        if (address < minimum || address >= limit) continue;
        claim(page, 1, false); next_alloc_hint = (page + 1) % managed_pages;
        zero_pages(address, 1); *physical = address; return memory_result::none;
    }
    return memory_result::out_of_memory;
}
memory_result release_page(u64 physical) {
    const u32 index = page_index(physical);
    if (index == invalid_index || !bit_test(allocated_bitmap, index) || user_references[index])
        return memory_result::invalid;
    bit_clear(allocated_bitmap, index); bit_clear(used_bitmap, index);
    ++free_page_count; --allocated_page_count;
    if (index < next_alloc_hint) next_alloc_hint = index;
    return memory_result::none;
}
memory_result allocate_kernel_pages(u32 count, u64* physical) {
    return contiguous(count, page_size, supported_physical_address_limit(), false, physical);
}
memory_result release_kernel_pages(u64 physical, u32 count) {
    if (!count || count > managed_pages || u64{count} * page_size > max_managed_phys ||
        physical > max_managed_phys - u64{count} * page_size) return memory_result::invalid;
    for (u32 i = 0; i < count; ++i) {
        const u32 index = page_index(physical + u64{i} * page_size);
        if (index == invalid_index || !bit_test(allocated_bitmap, index) || user_references[index])
            return memory_result::invalid;
    }
    for (u32 i = 0; i < count; ++i) (void)release_page(physical + u64{i} * page_size);
    return memory_result::none;
}
void memory_self_test_fail_after(i64 count) { self_test_allocations = count; }
i64 memory_self_test_remaining() { return self_test_allocations; }
memory_result allocate_user_page(u64* physical) {
    if (total_user_references == ~u32{0}) return memory_result::out_of_memory;
    const auto result = allocate_page(physical);
    if (result != memory_result::none) return result;
    user_references[page_index(*physical)] = 1;
    ++unique_user_pages; ++total_user_references;
    return memory_result::none;
}
u32 user_page_references(u64 physical) {
    const u32 index = page_index(physical);
    return index == invalid_index ? 0 : user_references[index];
}
memory_result allocate_contiguous_user_pages(u32 count, u64 alignment, u64* physical) {
    return contiguous(count, alignment, dma32_physical_limit, true, physical);
}
memory_result retain_user_page(u64 physical) {
    const auto references = user_page_references(physical);
    if (!references || references == ~u32{0} || total_user_references == ~u32{0}) return memory_result::invalid;
    ++user_references[page_index(physical)]; ++total_user_references;
    return memory_result::none;
}
memory_result release_user_page(u64 physical) {
    const auto references = user_page_references(physical);
    if (!references) return memory_result::invalid;
    --user_references[page_index(physical)]; --total_user_references;
    if (references != 1) return memory_result::none;
    --unique_user_pages; return release_page(physical);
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
