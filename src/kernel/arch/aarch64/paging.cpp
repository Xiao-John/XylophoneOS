// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/cow_pages.hpp>
#include <xos/platform.hpp>
#include <xos/resource_capacity.h>
#include "../../core/cow_snapshot.hpp"
#include "../../core/tlb_rendezvous.hpp"
#include "bootstrap.hpp"
#include "cpu.hpp"
#include "translation.hpp"

namespace xos {
namespace {
using namespace arch::translation;
using result = memory_result;
using protection = vm_page_protection;
constexpr u64 logical_write = 1ull << 55, hidden = 1ull << 56, private_copy = 1ull << 57;
constexpr u64 first_user = 0x40000000, end_user = 1ull << 47;
constexpr u32 shifts[] = {39, 30, 21};
constinit tlb::registry<XOS_PROCESS_CAPACITY, arch::cpu_capacity> spaces;

u64 active_root() {
    u64 root;
    asm volatile("mrs %0, ttbr0_el1" : "=r"(root));
    return root & address_mask;
}
bool location(u64 root, u64 va) {
    return root && root < max_managed_phys && !(root % page_size) &&
           va >= first_user && va < end_user && !(va % page_size);
}
bool arena(u64 root, u64 va) {
    return location(root, va) && (va < 0x80000000 ||
           (va >= 0x100000000000ull && va < 0x200000000000ull));
}
bool mutable_root(u64 root) {
    return root == arch::kernel_address_space() ||
        spaces.may_mutate(root, arch::current_cpu_id()) == tlb::result::complete;
}
table& entries(u64 entry) { return *static_cast<table*>(physical_pointer(entry & address_mask)); }

// Walk only private TTBR0 tables. The upper map never enters a user walk.
u64* lookup(u64 root, u64 va) {
    if (!location(root, va)) return nullptr;
    for (u32 shift : shifts) {
        root = entries(root).slots[index(va, shift)];
        if ((root & descriptor) != descriptor) return nullptr;
    }
    return &entries(root).slots[index(va, 12)];
}
void replace(u64& entry, u64 value, u64 va) {
    // Break before make. Inner-shareable TLBI completes before backing or
    // table pages can be recycled. All user spaces currently use ASID zero.
    if (entry) {
        __atomic_store_n(&entry, u64{0}, __ATOMIC_RELEASE);
        invalidate(va);
    }
    if (value) {
        if ((value & (valid | user | uxn)) == (valid | user)) sync_code(value & address_mask);
        __atomic_store_n(&entry, value, __ATOMIC_RELEASE);
        asm volatile("dsb ishst\n isb" ::: "memory");
    }
}

void prune(u64 root, u64 va) {
    if (!location(root, va) || !mutable_root(root)) return;
    u64* parents[3]{};
    u32 depth = 0;
    for (u32 shift : shifts) {
        auto* parent = &entries(root).slots[index(va, shift)];
        if ((*parent & descriptor) != descriptor) break;
        parents[depth++] = parent;
        root = *parent;
    }
    while (depth) {
        u64& parent = *parents[--depth];
        for (u64 child : entries(parent).slots) if (child) return;
        const u64 page = parent & address_mask;
        replace(parent, 0, va);
        if (release_page(page) != result::none) arch::halt();
    }
}

result prepare(u64 root, u64 va, u32* free_on_failure = nullptr) {
    if (!location(root, va)) return result::invalid;
    if (!mutable_root(root)) return result::out_of_memory;
    u64 current = root;
    for (u32 shift : shifts) {
        u64& slot = entries(current).slots[index(va, shift)];
        if (!slot) {
            u64 page = 0;
            const auto status = allocate_page(&page);
            if (status != result::none) {
                if (free_on_failure) *free_on_failure = memory_status().free_pages;
                prune(root, va);
                return status;
            }
            __atomic_store_n(&slot, page | descriptor, __ATOMIC_RELEASE);
        }
        if ((slot & descriptor) != descriptor) return result::invalid;
        current = slot;
    }
    return result::none;
}
bool valid_protection(protection value) {
    return value == protection::none || value == protection::read ||
           value == protection::read_write || value == protection::read_execute;
}
u64 mapping(u64 physical, protection value) {
    if (value == protection::none) return physical | user | hidden | pxn | uxn | read_only;
    return physical | normal | user | pxn |
        (value == protection::read_write ? logical_write : read_only) |
        (value == protection::read_execute ? 0 : uxn);
}
bool user_data(u64 entry) {
    return (entry & user) && !(entry & (1ull << 2)) && (entry & (valid | hidden)) &&
        user_page_references(entry & address_mask);
}
void copy_page(u64 destination, u64 source) {
    auto* to = static_cast<u64*>(physical_pointer(destination));
    const auto* from = static_cast<const u64*>(physical_pointer(source));
    for (u32 i = 0; i < page_size / sizeof(u64); ++i) to[i] = from[i];
}

// A missing parent skips its entire subtree in one unit of work. Data leaves
// advance exactly one page, including hidden PROT_NONE backing.
result scan(u64 root, u64& cursor, u64 end, u64*& leaf) {
    leaf = nullptr;
    const u64 va = cursor;
    for (u32 shift : shifts) {
        root = entries(root).slots[index(va, shift)];
        if (!root) {
            const u64 next = (va | ((1ull << shift) - 1)) + 1;
            cursor = next < end ? next : end;
            return result::none;
        }
        if ((root & descriptor) != descriptor) return result::invalid;
    }
    auto* slot = &entries(root).slots[index(va, 12)];
    if (*slot) leaf = slot;
    cursor += page_size;
    return result::none;
}
template<class operation>
result batch(u64 root, u64* cursor, u32 budget, operation action) {
    if (!cursor || !budget || !location(root, *cursor == end_user ? end_user - page_size : *cursor))
        return result::invalid;
    while (*cursor < end_user && budget--) {
        u64 next = *cursor;
        u64* leaf = nullptr;
        const auto status = scan(root, next, end_user, leaf);
        if (status != result::none) return status;
        if (leaf) {
            const auto worked = action(*cursor, *leaf);
            if (worked != result::none) return worked;
        }
        *cursor = next;
    }
    return result::none;
}

u64 release_tables(u64 root, u32 level) {
    u64 freed = 0;
    for (u64 slot : entries(root).slots) {
        if (!slot) continue;
        if (level < 3) {
            if ((slot & descriptor) != descriptor) arch::halt();
            freed += release_tables(slot & address_mask, level + 1);
        } else if (user_data(slot)) {
            if (release_user_page(slot & address_mask) != result::none) arch::halt();
            ++freed;
        } else if (!(slot & (1ull << 2))) arch::halt(); // MMIO owns no RAM
    }
    if (release_page(root) != result::none) arch::halt();
    return freed + 1;
}
} // namespace

memory_result begin_local_vm_update(u64 space, local_vm_update& update) {
    if (update.root) return result::invalid;
    tlb::ticket ticket{};
    if (spaces.begin_local(space, arch::current_cpu_id(), ticket, arch::park_vm_peers) != tlb::result::complete) return result::out_of_memory;
    update = {space, ticket.identity, ticket.generation, arch::current_cpu_id()};
    return result::none;
}
bool end_local_vm_update(local_vm_update& update) {
    if (!update.root) return true;
    if (spaces.end_local({update.root, update.identity, update.generation}, update.cpu)
        != tlb::result::complete) return false;
    update = {};
    return true;
}

memory_result map_page_in(u64 root, u64 va, u64 physical, page_permissions perm) {
    if (!location(root, va) || physical >= max_managed_phys || physical % page_size ||
        (perm.writable && perm.executable) || (perm.user && !user_page_references(physical)) ||
        (perm.user == (root == arch::kernel_address_space()))) return result::invalid;
    const auto status = prepare(root, va);
    if (status != result::none) return status;
    auto* slot = lookup(root, va);
    if (!slot) return result::invalid;
    if (*slot) return result::already_mapped;
    const auto prot = perm.writable ? protection::read_write :
        perm.executable ? protection::read_execute : protection::read;
    replace(*slot, perm.user ? mapping(physical, prot) :
        physical | (perm.writable ? rw : perm.executable ? rx : ro), va);
    return result::none;
}
memory_result map_page(u64 va, u64 physical, page_permissions perm) {
    return map_page_in(active_root(), va, physical, perm);
}
memory_result map_device_page_in(u64 root, u64 va, u64 physical, bool writable) {
    if (root == arch::kernel_address_space() || !location(root, va) || !physical ||
        physical % page_size || physical >= max_managed_phys ||
        physical_range_overlaps_ram(physical, page_size)) return result::invalid;
    const auto status = prepare(root, va);
    if (status != result::none) return status;
    auto* slot = lookup(root, va);
    if (!slot) return result::invalid;
    if (*slot) return result::already_mapped;
    replace(*slot, physical | device | user | (writable ? logical_write : read_only), va);
    return result::none;
}
memory_result unmap_page_in(u64 root, u64 va, u64* physical) {
    if (!location(root, va)) return result::invalid;
    auto* slot = lookup(root, va);
    if (!slot || !(*slot & valid)) return result::not_mapped;
    if (!mutable_root(root)) return result::out_of_memory;
    if (physical) *physical = *slot & address_mask;
    replace(*slot, 0, va);
    prune(root, va);
    return result::none;
}
memory_result unmap_page(u64 va) { return unmap_page_in(active_root(), va, nullptr); }
memory_result query_page_in(u64 root, u64 va, u64* physical, page_permissions* perm) {
    if (!location(root, va) || !physical || !perm) return result::invalid;
    const auto* slot = lookup(root, va);
    if (!slot || !(*slot & valid)) return result::not_mapped;
    *physical = *slot & address_mask;
    perm->writable = !(*slot & read_only);
    perm->user = (*slot & user) != 0;
    perm->executable = !(*slot & (perm->user ? uxn : pxn));
    return result::none;
}
memory_result query_page(u64 va, u64* physical, page_permissions* perm) {
    return query_page_in(active_root(), va, physical, perm);
}
memory_result query_logical_write_in(u64 root, u64 va, bool* output) {
    if (!location(root, va) || !output) return result::invalid;
    const auto* slot = lookup(root, va);
    if (!slot || !(*slot & valid)) return result::not_mapped;
    *output = (*slot & logical_write) != 0;
    return result::none;
}

memory_result vm_prepare_page_in(u64 root, u64 va, u32* free_on_failure) {
    return arena(root, va) ? prepare(root, va, free_on_failure) : result::invalid;
}
bool vm_empty_user_leaf_in(u64 root, u64 va, bool require_tables) {
    if (!arena(root, va)) return false;
    auto* slot = lookup(root, va);
    return slot ? !*slot : !require_tables;
}
void vm_prune_empty_page_tables_in(u64 root, u64 va) { prune(root, va); }
memory_result vm_lookup_page_in(u64 root, u64 va, u64* physical, protection* prot) {
    if (!arena(root, va) || !physical || !prot) return result::invalid;
    auto* slot = lookup(root, va);
    if (!slot || !*slot) return result::not_mapped;
    if (!user_data(*slot)) return result::invalid;
    *physical = *slot & address_mask;
    *prot = (*slot & hidden) ? protection::none : (*slot & logical_write) ? protection::read_write :
            (*slot & uxn) ? protection::read : protection::read_execute;
    return result::none;
}
memory_result vm_install_page_in(u64 root, u64 va, u64 physical, protection prot) {
    if (!arena(root, va) || !valid_protection(prot) || !user_page_references(physical))
        return result::invalid;
    if (!mutable_root(root)) return result::out_of_memory;
    auto* slot = lookup(root, va);
    if (!slot) return result::not_mapped;
    if (*slot) return result::already_mapped;
    replace(*slot, mapping(physical, prot), va);
    return result::none;
}
namespace {
result protect(u64 root, u64 va, protection prot, bool shared) {
    if (!valid_protection(prot)) return result::invalid;
    u64 physical = 0;
    protection old{};
    auto status = vm_lookup_page_in(root, va, &physical, &old);
    if (status != result::none) return status;
    if (!mutable_root(root)) return result::out_of_memory;
    auto* slot = lookup(root, va);
    if (shared && (prot == protection::read_execute || !(*slot & uxn) || (*slot & private_copy)))
        return result::invalid;
    u64 value = mapping(physical, prot);
    if (!shared && prot == protection::read_write && user_page_references(physical) > 1)
        value |= read_only | private_copy;
    replace(*slot, value, va);
    return result::none;
}
}
memory_result vm_protect_page_in(u64 root, u64 va, protection prot) {
    return protect(root, va, prot, false);
}
memory_result vm_protect_shared_page_in(u64 root, u64 va, protection prot) {
    return protect(root, va, prot, true);
}
memory_result vm_detach_page_in(u64 root, u64 va, u64* physical) {
    u64 backing = 0;
    protection old{};
    const auto status = vm_lookup_page_in(root, va, &backing, &old);
    if (status != result::none) return status;
    if (!mutable_root(root)) return result::out_of_memory;
    replace(*lookup(root, va), 0, va);
    if (physical) *physical = backing;
    return result::none;
}
memory_result vm_remove_page_in(u64 root, u64 va, u64* physical) {
    const auto status = vm_detach_page_in(root, va, physical);
    if (status == result::none) prune(root, va);
    return status;
}
memory_result vm_scan_page_in(u64 root, u64* cursor, u64 end, bool* found) {
    if (!cursor || !found || !arena(root, *cursor) || end <= *cursor ||
        end > 0x200000000000ull || end % page_size) return result::invalid;
    u64* leaf = nullptr;
    const auto status = scan(root, *cursor, end, leaf);
    *found = leaf != nullptr;
    return leaf && !user_data(*leaf) ? result::invalid : status;
}

memory_result inspect_user_write_in(u64 root, u64 va, user_write_page& page) {
    page = {};
    auto* slot = lookup(root, va);
    if (!slot || (*slot & (valid | user)) != (valid | user)) return result::not_mapped;
    if (!(*slot & read_only)) return result::none;
    if (!user_data(*slot) || (*slot & (private_copy | logical_write | uxn)) !=
        (private_copy | logical_write | uxn)) return result::invalid;
    page = {va, *slot, 0};
    return result::none;
}
memory_result stage_user_write(user_write_page& page) {
    const auto physical = page.mapping & address_mask;
    if (!user_page_references(physical)) return result::invalid;
    if (user_page_references(physical) == 1) return result::none;
    const auto status = allocate_user_page(&page.replacement);
    if (status == result::none) copy_page(page.replacement, physical);
    return status;
}
bool user_write_unchanged_in(u64 root, const user_write_page& page) {
    auto* slot = lookup(root, page.address);
    return slot && *slot == page.mapping;
}
void publish_user_write_in(u64 root, user_write_page& page) {
    if (!mutable_root(root) || !user_write_unchanged_in(root, page)) arch::halt();
    const u64 old = page.mapping & address_mask;
    replace(*lookup(root, page.address), mapping(page.replacement ? page.replacement : old,
            protection::read_write), page.address);
    if (page.replacement && release_user_page(old) != result::none) arch::halt();
    page.replacement = 0;
}

memory_result copy_user_pages_batch(u64 source, u64 destination, u32 limit,
                                    u32* count, u64* cursor, u32 budget) {
    if (!count || source == destination || !location(destination, first_user)) return result::invalid;
    return batch(source, cursor, budget, [&](u64 va, u64 leaf) {
        if (!user_data(leaf)) return result::invalid;
        if (*count >= limit) return result::out_of_memory;
        u64 physical = 0;
        auto status = allocate_user_page(&physical);
        if (status != result::none) return status;
        copy_page(physical, leaf & address_mask);
        status = prepare(destination, va);
        if (status == result::none) {
            auto* slot = lookup(destination, va);
            if (*slot) status = result::already_mapped;
            else {
                u64 value = (leaf & ~(address_mask | private_copy)) | physical;
                if (leaf & logical_write) value &= ~read_only;
                replace(*slot, value, va);
                ++*count;
            }
        }
        if (status != result::none) (void)release_user_page(physical);
        return status;
    });
}
memory_result copy_user_pages_in(u64 source, u64 destination, u32 limit, u32* copied) {
    if (!copied) return result::invalid;
    *copied = 0;
    u64 cursor = first_user;
    while (cursor < end_user) {
        const auto status = copy_user_pages_batch(source, destination, limit, copied, &cursor, 512);
        if (status != result::none) return status;
    }
    return result::none;
}
memory_result release_user_pages_batch(u64 root, u64* cursor, u32* released, u32 budget) {
    if (!released || !mutable_root(root)) return result::invalid;
    return batch(root, cursor, budget, [&](u64 va, u64& leaf) {
        if (!user_data(leaf)) return result::invalid;
        const u64 physical = leaf & address_mask;
        replace(leaf, 0, va);
        if (release_user_page(physical) != result::none) arch::halt();
        ++*released;
        prune(root, va);
        return result::none;
    });
}

namespace arch {
memory_result cow1_stage_page(u64 source, u64 destination, u64 va, i64* fail_retain) {
    if (!location(source, va) || !location(destination, va) || source == destination)
        return result::invalid;
    auto* from = lookup(source, va);
    if (!from || !*from) return result::not_mapped;
    const u64 value = *from, physical = value & address_mask;
    if (!user_data(value)) return result::invalid;
    const auto action = cow::classify_snapshot({bool(value & valid), bool(value & hidden),
        bool(value & user), true, true, !(value & read_only), bool(value & logical_write),
        !(value & uxn), bool(value & private_copy), user_page_references(physical)});
    if (action == cow::snapshot_action::invalid) return result::invalid;
    const auto status = prepare(destination, va);
    if (status != result::none) return status;
    auto* slot = lookup(destination, va);
    if (*slot) return result::already_mapped;
    if (fail_retain && !*fail_retain) return result::out_of_memory;
    const auto retained = retain_user_page(physical);
    if (retained != result::none) return retained;
    if (fail_retain && *fail_retain > 0) --*fail_retain;
    replace(*slot, action == cow::snapshot_action::writable_cow ?
        value | read_only | private_copy : value, va);
    return result::none;
}
memory_result cow1_publish_page(u64 source, u64 destination, u64 va) {
    auto* parent = lookup(source, va);
    auto* child = lookup(destination, va);
    if (!parent || !child || !user_data(*parent) || !user_data(*child) || source == destination ||
        !mutable_root(source) || user_page_references(*parent & address_mask) < 2) return result::invalid;
    const u64 desired = *parent & logical_write ? *parent | private_copy | read_only : *parent;
    if (*child != desired) return result::invalid;
    if (*parent != desired) replace(*parent, desired, va);
    return result::none;
}
memory_result cow1_install_shared_page(u64 root, u64 va, u64 physical) {
    auto* slot = lookup(root, va);
    if (!slot || !mutable_root(root) || user_page_references(physical) < 2) return result::invalid;
    if (*slot) return result::already_mapped;
    replace(*slot, mapping(physical, protection::read_write) | private_copy | read_only, va);
    return result::none;
}
memory_result cow1_resolve_page(u64 root, u64 va) {
    user_write_page page{};
    const auto inspected = inspect_user_write_in(root, va, page);
    if (inspected != result::none || !page.mapping || !mutable_root(root)) return result::invalid;
    const auto status = stage_user_write(page);
    if (status == result::none) publish_user_write_in(root, page);
    return status;
}
memory_result cow1_stage_batch(u64 source, u64 destination, u32 limit,
                               u32* staged, u64* cursor, u32 budget, i64* fail_retain) {
    if (!staged || source == destination || !location(destination, first_user)) return result::invalid;
    return batch(source, cursor, budget, [&](u64 va, u64) {
        if (*staged >= limit) return result::out_of_memory;
        const auto status = cow1_stage_page(source, destination, va, fail_retain);
        if (status == result::none) ++*staged;
        return status;
    });
}
memory_result cow1_publish_batch(u64 source, u64 destination, u64* cursor, u32 budget) {
    if (source == destination || !location(destination, first_user)) return result::invalid;
    return batch(source, cursor, budget, [&](u64 va, u64) {
        return cow1_publish_page(source, destination, va);
    });
}

u64 create_address_space() {
    u64 page = 0;
    if (allocate_page(&page) != result::none) return 0;
    if (spaces.create(page) == tlb::result::complete) return page;
    (void)release_page(page);
    return 0;
}
bool paging_register_cpu(u32 cpu) { return spaces.add_cpu(cpu, 1) == tlb::result::complete; }
bool activate_address_space(u64 root) {
    if (!root || root % page_size || root >= max_managed_phys) return false;
    return spaces.switch_space(current_cpu_id(), 1, root == kernel_address_space() ? 0 : root, [root]() {
        asm volatile("dsb ishst\n msr ttbr0_el1, %0\n isb\n tlbi vmalle1\n dsb ish\n isb"
                     :: "r"(root) : "memory");
        return true;
    }) == tlb::result::complete;
}
bool address_space_reclaim_ready(u64 root, u64 now, u64 deadline) {
    tlb::snapshot retirement{};
    return root && root != active_root() &&
        spaces.begin(root, now, deadline, retirement) == tlb::result::complete;
}
u64 destroy_address_space(u64 root) {
    tlb::snapshot retirement{};
    if (root == active_root() || spaces.begin(root, 0, ~u64{0}, retirement) != tlb::result::complete ||
        spaces.claim(retirement.request) != tlb::result::complete) halt();
    const u64 freed = release_tables(root, 0);
    if (spaces.finish(retirement.request) != tlb::result::complete) halt();
    return freed;
}
} // namespace arch
} // namespace xos
