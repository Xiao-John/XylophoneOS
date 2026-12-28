// SPDX-License-Identifier: MIT AND LicenseRef-MITNC-1.0
// Historical MIT base and pre-migration Apache-2.0 grants are retained.
#pragma once
#include <xos/boot_info.hpp>

namespace xos {
inline constexpr u64 page_size = 4096;
// Current physical-address budget, not a firmware capacity claim. RAM above
// this exclusive limit is reported but not managed by this kernel profile.
inline constexpr u64 max_managed_phys = 64ull * 1024 * 1024 * 1024;
inline constexpr u64 dma32_physical_limit = 1ull << 32;
// Firmware and CPU limits are intersected with the profile budget at boot.
u64 supported_physical_address_limit();
// Only use these conversions for known RAM/kernel-owned pointers, never MMIO
// or arbitrary user pointers. Physical numbers are not C++ pointers.
void* physical_pointer(u64 physical);
u64 physical_address(const void* pointer);
// True on ANY overlap with firmware RAM (including ACPI/bad RAM); device
// apertures must reject partial overlap as well as wholly RAM-backed ranges.
bool physical_range_overlaps_ram(u64 physical, u64 bytes);

enum class memory_result : u8 {
    none,
    invalid,
    out_of_memory,
    already_mapped,
    not_mapped,
};

struct memory_stats {
    u64 usable_bytes;
    u64 managed_bytes;
    u64 low_address;
    u64 high_address;
    u32 total_pages;
    u32 free_pages;
    u32 allocated_pages;
    u32 reserved_pages;
    u64 metadata_bytes;
    u64 supported_limit;
};

struct page_permissions {
    bool writable;
    bool executable;
    bool user;
};

// Physical pages are 4 KiB and accessible through physical_pointer after
// paging_init. Allocations are zeroed; released pages are not scrubbed.
void memory_init(const boot_info& info, const memory_region* regions);
memory_stats memory_status();
memory_result allocate_page(u64* physical);
// Physical placement constraints are exclusive bounds, not virtual addresses.
memory_result allocate_page_in_range(u64 minimum, u64 limit, u64* physical);
memory_result release_page(u64 physical);
// Kernel metadata blocks: contiguous RAM with no user-page references. A
// failed allocation/release leaves the entire block and counters unchanged.
memory_result lend_free_extent(u64* physical);
memory_result allocate_kernel_pages(u32 count, u64* physical);
memory_result release_kernel_pages(u64 physical, u32 count);
// User data-page references are separate from page-table/kernel allocations.
memory_result allocate_user_page(u64* physical);
// Existing device ABI is DMA32; each successful block lies wholly below 4 GiB.
memory_result allocate_contiguous_user_pages(u32 count, u64 alignment, u64* physical);
memory_result retain_user_page(u64 physical);
memory_result release_user_page(u64 physical);
u32 user_page_references(u64 physical);
struct user_page_stats { u32 unique_pages; u32 references; };
user_page_stats user_pages_status();

// Current kernel address space only. Intermediate tables are allocated on
// demand; generic unmap_page frees neither tables nor physical RAM.
memory_result map_page(u64 virtual_address, u64 physical, page_permissions permissions);
memory_result unmap_page(u64 virtual_address);
memory_result query_page(u64 virtual_address, u64* physical, page_permissions* permissions);
memory_result query_logical_write_in(u64 address_space, u64 virtual_address, bool* result);

// The mapping token is architecture-private. Inspect/stage do not publish;
// all tokens must still match before the first publication in a write set.
struct user_write_page { u64 address, mapping, replacement; };
// Internal identity-bound ownership for a batch prepared before side effects.
// Admission fails if another CPU may execute the root. A live lease prevents
// foreign CPU entry/mutation until the owner has published or rolled back.
struct local_vm_update { u64 root = 0, identity = 0, generation = 0; u32 cpu = 0; };
memory_result begin_local_vm_update(u64 space, local_vm_update& update);
bool end_local_vm_update(local_vm_update& update);
memory_result inspect_user_write_in(u64 space, u64 address, user_write_page& page);
memory_result stage_user_write(user_write_page& page);
bool user_write_unchanged_in(u64 space, const user_write_page& page);
void publish_user_write_in(u64 space, user_write_page& page);

memory_result map_device_page(u64 virtual_address, u64 physical);
// Separate kernel-only PCI UC aperture; not an extension of the VBE mapping.
memory_result map_pci_device_page(u64 virtual_address, u64 physical);
// Renewable PCI observers also release their empty shared leaf table. Callers
// serialize mapping changes; enclosing shared kernel directories remain live.
memory_result unmap_pci_device_page(u64 virtual_address);
memory_result map_device_page_in(u64 space, u64 address, u64 physical, bool writable);

// Kernel boot self-check only; -1 disables deterministic allocation failure.
void memory_self_test_fail_after(i64 count);
i64 memory_self_test_remaining();
bool memory_self_check();
const char* memory_result_name(memory_result result);

// E03 address spaces: a new PML4 shares bootstrap and supervisor RAM mappings and
// starts with an empty user half. map_page_in does not require the space to be
// active; it is used to populate a task before its first switch.
memory_result map_page_in(u64 address_space, u64 virtual_address, u64 physical,
                          page_permissions permissions);
memory_result unmap_page_in(u64 address_space, u64 virtual_address, u64* physical);
memory_result query_page_in(u64 address_space, u64 virtual_address, u64* physical,
                            page_permissions* permissions);
// VM2 internal page-table primitives. A hidden committed page owns its user
// page reference but has no present user mapping. Callers own serialization.
enum class vm_page_protection : u8 { none = 0, read = 1, read_write = 3, read_execute = 5 };
// Optional sample captures free pages at an allocator failure before page-table rollback.
memory_result vm_prepare_page_in(u64 space, u64 address, u32* free_pages_on_failure = nullptr);
// Check a zero leaf, optionally requiring the entire ordinary user table path.
bool vm_empty_user_leaf_in(u64 space, u64 address, bool require_tables);
memory_result vm_lookup_page_in(u64 space, u64 address, u64* physical, vm_page_protection* protection);
memory_result vm_install_page_in(u64 space, u64 address, u64 physical, vm_page_protection protection);
memory_result vm_protect_page_in(u64 space, u64 address, vm_page_protection protection);
// Only for a shared target view after the caller verifies its VMA, ownership
// and permission ceiling. An RW view writes the existing backing directly.
memory_result vm_protect_shared_page_in(u64 space, u64 address, vm_page_protection protection);
memory_result vm_remove_page_in(u64 space, u64 address, u64* physical);
// Revoke and ACK a leaf while retaining its empty page tables. The caller
// keeps the data reference until a larger transaction commits or restores it.
memory_result vm_detach_page_in(u64 space, u64 address, u64* physical);
// Prunes empty user tables across all VMA arenas; never the shared kernel map.
void vm_prune_empty_page_tables_in(u64 space, u64 address);
// Advance over one sparse page-table entry; found is a committed page.
memory_result vm_scan_page_in(u64 space, u64* cursor, u64 end, bool* found);
// Eager-copy the canonical lower user address map into an empty
// constructed address space, preserving effective user/RW/X permissions.
// Enumerates present page tables rather than probing every possible VA. On
// failure, copied_pages counts the pages already owned by destination; the
// constructor must destroy that whole unstarted space to roll back.
memory_result copy_user_pages_in(u64 source, u64 destination, u32 page_limit,
                                 u32* copied_pages);
memory_result copy_user_pages_batch(u64 source, u64 destination, u32 page_limit,
                                    u32* copied_pages, u64* cursor, u32 budget);
// An execution-domain page view retains each resident user page with its
// effective permissions. The two page tables release references independently.
memory_result view_user_pages_batch(u64 source, u64 destination, u32 page_limit,
                                    u32* mapped_pages, u64* cursor, u32 budget);
memory_result release_user_pages_batch(u64 space, u64* cursor, u32* released_pages, u32 budget);
}

namespace xos::arch {
u64 create_address_space();
// Actual CR3 flush and lifetime publication are one serialized transition.
// A retiring/quarantined root cannot be entered again.
bool activate_address_space(u64 address_space);
// Nonblocking retirement: false retains all pages and the owning CR3. Retries
// keep the first absolute monotonic deadline and can reconcile late ACKs.
bool address_space_reclaim_ready(u64 address_space, u64 now, u64 deadline);
// Requires prior successful retirement for runnable roots. Never-run roots
// retire immediately; an unsafe direct teardown is a kernel invariant failure.
u64 destroy_address_space(u64 address_space);
void paging_init(const boot_info& info, const memory_region* regions);
}
