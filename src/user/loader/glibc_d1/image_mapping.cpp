// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "image_mapping.hpp"
#include "../../../ports/glibc/sysdeps/xos/xos_image_mapping.h"
#include <xos/vm_abi.hpp>

namespace xos::glibc_d1 {
static_assert(mapped_image_max_loads == XOS_IMAGE_MAX_LOADS);
static_assert(process_max_pages == XOS_IMAGE_MAX_PAGES);
static_assert(vm_page_size == XOS_VM_PAGE && vm_arena_begin == XOS_VM_BEGIN && vm_arena_end == XOS_VM_END);
static_assert(static_cast<u32>(vm_operation::reserve) == XOS_VM_RESERVE);
static_assert(static_cast<u32>(vm_operation::commit) == XOS_VM_COMMIT);
static_assert(static_cast<u32>(vm_operation::protect) == XOS_VM_PROTECT);
static_assert(static_cast<u32>(vm_operation::decommit) == XOS_VM_DECOMMIT);
static_assert(vm_error_resources == XOS_VM_RESOURCES);
static_assert(static_cast<u32>(vm_operation::unmap) == XOS_VM_UNMAP);
static_assert(static_cast<u32>(vm_operation::demand_zero) == XOS_VM_DEMAND_ZERO);
static_assert(vm_error_invalid == XOS_VM_INVALID);
static_assert(vm_exact_nonreplace == XOS_VM_EXACT);
static_assert(map_read == 4 && map_write == 2 && map_execute == 1);

namespace {
void copy_loads(const mapped_image& layout, xos_image_segment (&loads)[mapped_image_max_loads]) {
    for (u32 i = 0; i < layout.load_count; ++i) {
        const auto& p = layout.loads[i];
        loads[i] = {p.offset, p.address, p.file_bytes, p.memory_bytes, p.permissions};
    }
}

i64 release_span(u64& start, u64& bytes) {
    xos_image_allocation range{start, bytes};
    const i64 result = xos_image_release(&range);
    if (!result) start = bytes = 0;
    return result;
}

i64 reserve_span(u64 address, u64 length, u64& start, u64& bytes) {
    const i64 selected = xos_image_vm(XOS_VM_RESERVE, XOS_VM_EXACT, address, length, vm_page_size, 0);
    if (selected < 0) return selected;
    start = static_cast<u64>(selected);
    bytes = length;
    return start == address ? 0 : vm_error_address;
}

const elf::segment* containing_load(const mapped_image& layout, const file_slice& slice) {
    if (!layout.loads || layout.load_count > mapped_image_max_loads || !slice.bytes ||
        (slice.address | slice.file_offset | slice.bytes) % vm_page_size) return nullptr;
    for (u32 index = 0; index < layout.load_count; ++index) {
        const auto& load = layout.loads[index];
        if (load.permissions != map_read || slice.address < load.address ||
            slice.file_offset < load.offset) continue;
        const u64 displacement = slice.address - load.address;
        if (displacement != slice.file_offset - load.offset || displacement >= load.file_bytes ||
            slice.bytes >= load.file_bytes - displacement) continue;
        // Leave both LOAD boundary pages with file bytes under the eager semantics.
        if (slice.address == xos_image_page_start(load.address)) continue;
        return &load;
    }
    return nullptr;
}

image_map_result rollback(image_map_error error, i64 cause, image_allocation& allocation) {
    return {error, cause, release_image(allocation)};
}
}

bool valid_file_slice(const mapped_image& layout, const file_slice& slice) {
    return containing_load(layout, slice) != nullptr;
}

image_map_result map_verified_image(const mapped_image& layout, u64 file_size,
                                    elf::read_exact_fn read, void* context,
                                    image_map_budget budget, image_allocation& allocation) {
    if (layout.loads == nullptr || layout.load_count > mapped_image_max_loads ||
        allocation.tail_start || allocation.tail_bytes) return {image_map_error::layout, 0, 0};
    xos_image_segment loads[mapped_image_max_loads];
    copy_loads(layout, loads);
    const xos_image_mapping mapping{layout.bias, layout.entry, file_size, budget.reservation_bytes,
                                    budget.committed_bytes, loads, layout.load_count, true};
    xos_image_allocation range{allocation.start, allocation.bytes};
    const auto result = xos_image_map(&mapping, read, context, &range);
    if (result.error == xos_image_map_ok) { allocation = {range.start, range.bytes}; }
    return {static_cast<image_map_error>(result.error), result.vm_error, result.rollback_error};
}

image_map_result map_verified_split_image(const mapped_image& layout, u64 file_size,
    elf::read_exact_fn read, void* context, image_map_budget budget,
    const file_slice& slice, image_allocation& allocation) {
    const auto* selected = containing_load(layout, slice);
    if (!selected || !read || allocation.start || allocation.bytes ||
        allocation.tail_start || allocation.tail_bytes) return {image_map_error::layout, 0, 0};
    xos_image_segment loads[mapped_image_max_loads];
    copy_loads(layout, loads);
    const xos_image_mapping mapping{layout.bias, layout.entry, file_size, budget.reservation_bytes,
                                    budget.committed_bytes, loads, layout.load_count, true};
    xos_image_allocation full{};
    const auto planned = xos_image_plan(&mapping, &full);
    if (planned != xos_image_map_ok) return {static_cast<image_map_error>(planned), 0, 0};
    const u64 begin = layout.bias + slice.address;
    const u64 end = begin + slice.bytes;
    const u64 finish = full.start + full.bytes;
    if (full.start >= begin || end >= finish) return {image_map_error::layout, 0, 0};

    i64 result = reserve_span(full.start, begin - full.start, allocation.start, allocation.bytes);
    if (!result) result = reserve_span(end, finish - end, allocation.tail_start, allocation.tail_bytes);
    if (result) return rollback(image_map_error::reserve, result, allocation);

    for (u32 i = 0; i < layout.load_count; ++i) {
        const auto& load = loads[i];
        const u64 start_page = layout.bias + xos_image_page_start(load.address);
        const u64 end_page = layout.bias + xos_image_page_end(load.address + load.memory_bytes);
        if (&layout.loads[i] == selected) {
            result = xos_image_change_range(XOS_VM_COMMIT, start_page, begin, 3);
            if (!result) result = xos_image_change_range(XOS_VM_COMMIT, end, end_page, 3);
            if (result) return rollback(image_map_error::commit, result, allocation);
            const u32 prefix = static_cast<u32>(slice.address - load.address);
            const u32 suffix = static_cast<u32>(load.file_bytes - prefix - slice.bytes);
            if (!read(context, load.offset, reinterpret_cast<u8*>(layout.bias + load.address), prefix) ||
                !read(context, slice.file_offset + slice.bytes, reinterpret_cast<u8*>(end), suffix))
                return rollback(image_map_error::read, 0, allocation);
        } else {
            result = xos_image_commit_load(&mapping, &load);
            if (result) return rollback(image_map_error::commit, result, allocation);
            if (load.file_bytes && !read(context, load.offset, reinterpret_cast<u8*>(layout.bias + load.address),
                                          static_cast<u32>(load.file_bytes)))
                return rollback(image_map_error::read, 0, allocation);
        }
    }
    for (u32 i = 0; i < layout.load_count; ++i) {
        const auto& load = loads[i];
        const u32 access = xos_image_protection(load.permissions);
        if (access == 3) continue;
        const u64 start_page = layout.bias + xos_image_page_start(load.address);
        const u64 end_page = layout.bias + xos_image_page_end(load.address + load.memory_bytes);
        if (&layout.loads[i] == selected) {
            result = xos_image_change_range(XOS_VM_PROTECT, start_page, begin, access);
            if (!result) result = xos_image_change_range(XOS_VM_PROTECT, end, end_page, access);
        } else {
            result = xos_image_change_range(XOS_VM_PROTECT, start_page, end_page, access);
        }
        if (result) return rollback(image_map_error::protect, result, allocation);
    }
    return {};
}

i64 release_image(image_allocation& allocation) {
    const i64 tail = release_span(allocation.tail_start, allocation.tail_bytes);
    const i64 head = release_span(allocation.start, allocation.bytes);
    return tail ? tail : head;
}
}
