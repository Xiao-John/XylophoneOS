// SPDX-License-Identifier: MIT AND LicenseRef-MITNC-1.0
// Historical MIT base and pre-migration Apache-2.0 grants are retained.
#include <xos/memory.hpp>
#include "build_info.hpp"
#include "../../core/cow_snapshot.hpp"
#include "../../core/tlb_rendezvous.hpp"
#include <xos/resource_capacity.h>
#include "cow1_probe.hpp"
#include <xos/platform.hpp>
#include "direct_map.hpp"
#include "smp.hpp"

namespace xos {
namespace {
constexpr u64 present = 1ull << 0;
constexpr u64 writable = 1ull << 1;
constexpr u64 user = 1ull << 2;
constexpr u64 huge = 1ull << 7;
// Software-owned logical write intent; independent of hardware RW.
constexpr u64 logical_writable = 1ull << 9;
constexpr u64 vm_hidden = 1ull << 10;
constexpr u64 cow_private = 1ull << 11;
constexpr u64 no_execute = 1ull << 63;
constexpr u64 address_mask = 0x000ffffffffff000ull;
arch::direct_map_tables ram_tables;
bool ram_map_ready;
// Every allocated user root has a non-reused identity, including building
// images. Bootstrap is independently retained and never reclaimed here.
constinit tlb::registry<XOS_PROCESS_CAPACITY> tlb_spaces;
u64 bootstrap_address_space;

void write_cr3(u64 space) {
    __asm__ volatile("mov %0, %%cr3" : : "r"(space) : "memory");
}

u64 read_cr3() {
    u64 value;
    __asm__ volatile("mov %%cr3, %0" : "=r"(value));
    return value;
}

void flush_tlb() {
    __asm__ volatile("mov %%cr3, %%rax\n\tmov %%rax, %%cr3" : : : "rax", "memory");
}

u64* table(u64 entry) {
    const u64 physical = entry & address_mask;
    // Loader-owned low page tables remain accessible even if firmware reserves
    // their page; all allocator-owned tables use the RAM direct map.
    if (!ram_map_ready || physical < 0x100000) return reinterpret_cast<u64*>(physical);
    return static_cast<u64*>(physical_pointer(physical));
}

u64 index_of(u64 address, u32 shift) {
    return (address >> shift) & 0x1ff;
}

u64* ensure_table(u64* parent, u64 index, bool user_mapping, memory_result* result,
                  u32* free_pages_on_failure = nullptr) {
    if ((parent[index] & present) != 0) {
        if ((parent[index] & huge) != 0) {
            *result = memory_result::invalid;
            return nullptr;
        }
        return table(parent[index]);
    }
    u64 physical = 0;
    *result = allocate_page(&physical);
    if (*result != memory_result::none) {
        if (free_pages_on_failure) *free_pages_on_failure = memory_status().free_pages;
        return nullptr;
    }
    // allocate_page zeroes the child before its parent becomes reachable.
    // x86-64 caches no translation/paging-structure information from P=0
    // entries; a fresh link needs release publication, not a remote flush.
    __atomic_store_n(&parent[index], physical | present | writable | (user_mapping ? user : 0),
                     __ATOMIC_RELEASE);
    return table(physical);
}

void invalidate(u64 virtual_address) {
    __asm__ volatile("invlpg (%0)" : : "r"(virtual_address) : "memory");
}

bool mutation_allowed(u64 space) {
    if (!bootstrap_address_space || space == bootstrap_address_space) return arch::online_cpu_count() == 1;
    return tlb_spaces.may_mutate(space, arch::current_cpu_id()) == tlb::result::complete;
}

bool replace_mapping(u64 space, u64 address, u64& entry, u64 replacement) {
    const u64 previous = entry;
    if (previous == replacement) return true;
    tlb::snapshot change{};
    const bool bootstrap = !bootstrap_address_space || space == bootstrap_address_space;
    if (!bootstrap && tlb_spaces.invalidate(space, change, arch::current_cpu_id()) != tlb::result::complete) return false;
    // Break before make: no CPU may cache replacement rights or backing until
    // every old translation is acknowledged. On timeout, restoring previous
    // therefore leaves only the original translation or a nonpresent fault.
    // Faults caught in this window wait at the kernel gate and recheck current
    // effective rights in user_fault before deciding whether to terminate.
    __atomic_store_n(&entry, u64{0}, __ATOMIC_RELEASE);
    // The bootstrap kernel mappings are immutable after AP admission. Fresh
    // user roots are tracked even before first execution (an empty target set).
    const bool complete = bootstrap ? (arch::online_cpu_count() == 1) :
        arch::synchronize_tlb(change.request, change.targets, 10000000);
    if (complete) {
        // x86-64 does not cache P=0 entries (Intel SDM vol.3A 4.10.4.3).
        // All earlier positive entries are gone, so this final publication
        // cannot fail and requires no second shootdown. The caller may now
        // release the old backing; the new backing was never exposed early.
        __atomic_store_n(&entry, replacement, __ATOMIC_RELEASE);
        if (bootstrap || read_cr3() == space) invalidate(address);
        return true;
    }
    // The caller still owns every old/new page. Restore the old mapping and
    // keep its backing reachable; late ACKs cannot authorize another ticket.
    __atomic_store_n(&entry, previous, __ATOMIC_RELEASE);
    if (read_cr3() == space) invalidate(address);
    return false;
}
}

memory_result begin_local_vm_update(u64 space, local_vm_update& update) {
    if (update.root) return memory_result::invalid;
    tlb::ticket request{};
    const u32 cpu = arch::current_cpu_id();
    if (tlb_spaces.begin_local(space, cpu, request) != tlb::result::complete)
        return memory_result::out_of_memory;
    update = {request.root, request.identity, request.generation, cpu};
    return memory_result::none;
}
bool end_local_vm_update(local_vm_update& update) {
    if (!update.root) return true;
    if (tlb_spaces.end_local({update.root, update.identity, update.generation}, update.cpu) != tlb::result::complete)
        return false;
    update = {};
    return true;
}


u64 supported_physical_address_limit() {
    u32 a = 0x80000000u, b = 0, c = 0, d = 0;
    __asm__ volatile("cpuid" : "+a"(a), "=b"(b), "+c"(c), "=d"(d));
    if (a < 0x80000008u) return u64{1} << 36;
    a = 0x80000008u; c = 0;
    __asm__ volatile("cpuid" : "+a"(a), "=b"(b), "+c"(c), "=d"(d));
    const u32 bits = a & 255;
    if (bits < 32) return 0;
    const u64 cpu_limit = bits >= 36 ? max_managed_phys : u64{1} << bits;
    return cpu_limit < max_managed_phys ? cpu_limit : max_managed_phys;
}
void* physical_pointer(u64 physical) {
    return reinterpret_cast<void*>(arch::ram_direct_base + physical);
}
u64 physical_address(const void* pointer) {
    const u64 value = reinterpret_cast<u64>(pointer);
    return value >= arch::ram_direct_base ? value - arch::ram_direct_base : value;
}

memory_result map_page_in(u64 address_space, u64 virtual_address, u64 physical,
                          page_permissions permissions) {
    if ((address_space % page_size) != 0 || address_space >= max_managed_phys ||
        (virtual_address % page_size) != 0 || (physical % page_size) != 0 ||
        physical >= max_managed_phys ||
        (permissions.user && (virtual_address < 0x40000000ull ||
                              virtual_address >= (1ull << 47) || user_page_references(physical) == 0))) {
        return memory_result::invalid;
    }
    if (!mutation_allowed(address_space)) return memory_result::out_of_memory;
    u64* pml4 = table(address_space);
    memory_result result = memory_result::none;
    u64* pdpt = ensure_table(pml4, index_of(virtual_address, 39), permissions.user, &result);
    if (pdpt == nullptr) { return result; }
    u64* pd = ensure_table(pdpt, index_of(virtual_address, 30), permissions.user, &result);
    if (pd == nullptr) { return result; }
    u64* pt = ensure_table(pd, index_of(virtual_address, 21), permissions.user, &result);
    if (pt == nullptr) { return result; }
    u64& leaf = pt[index_of(virtual_address, 12)];
    if ((leaf & (present | vm_hidden)) != 0) { return memory_result::already_mapped; }
    leaf = physical | present | (permissions.writable ? (writable | logical_writable) : 0) |
           (permissions.user ? user : 0) | (permissions.executable ? 0 : no_execute);
    invalidate(virtual_address);
    return memory_result::none;
}

memory_result map_device_page(u64 virtual_address, u64 physical) {
    if (virtual_address < 0x30000000ull || virtual_address >= 0x31000000ull ||
        virtual_address % page_size != 0 || physical % page_size != 0 ||
        physical < 0x100000ull || physical >= dma32_physical_limit ||
        physical_range_overlaps_ram(physical, page_size)) {
        return memory_result::invalid;
    }
    u64* pdpt = table(table(read_cr3())[0]);
    u64* pd = table(pdpt[0]);
    memory_result result{};
    u64* pt = ensure_table(pd, index_of(virtual_address, 21), false, &result);
    if (pt == nullptr) { return result; }
    auto& leaf = pt[index_of(virtual_address, 12)];
    if ((leaf & present) != 0) { return memory_result::already_mapped; }
    leaf = physical | present | writable | no_execute | (1ull << 3) | (1ull << 4);
    invalidate(virtual_address);
    return memory_result::none;
}

memory_result map_device_page_in(u64 space, u64 address, u64 physical, bool write) {
    if (!space || space % page_size || space >= max_managed_phys || address % page_size ||
        address < 0x210000000000ull || address >= 0x210010000000ull || physical % page_size ||
        physical < 0x100000ull || physical >= dma32_physical_limit ||
        physical_range_overlaps_ram(physical, page_size)) return memory_result::invalid;
    if (!mutation_allowed(space)) return memory_result::out_of_memory;
    memory_result result{};
    auto* pdpt = ensure_table(table(space), index_of(address, 39), true, &result);
    if (!pdpt) return result;
    auto* pd = ensure_table(pdpt, index_of(address, 30), true, &result);
    if (!pd) return result;
    auto* pt = ensure_table(pd, index_of(address, 21), true, &result);
    if (!pt) return result;
    auto& leaf = pt[index_of(address, 12)];
    if (leaf & (present | vm_hidden)) return memory_result::already_mapped;
    leaf = physical | present | user | no_execute | (1ull << 3) | (1ull << 4) |
           (write ? writable | logical_writable : 0);
    if (read_cr3() == space) invalidate(address);
    return memory_result::none;
}

memory_result map_pci_device_page(u64 virtual_address, u64 physical) {
    if (virtual_address < 0x32000000ull || virtual_address >= 0x33000000ull ||
        virtual_address % page_size != 0 || physical % page_size != 0 ||
        physical < 0x100000ull || physical >= dma32_physical_limit ||
        physical_range_overlaps_ram(physical, page_size)) {
        return memory_result::invalid;
    }
    u64* pdpt = table(table(read_cr3())[0]);
    u64* pd = table(pdpt[0]);
    memory_result result{};
    u64* pt = ensure_table(pd, index_of(virtual_address, 21), false, &result);
    if (pt == nullptr) { return result; }
    auto& leaf = pt[index_of(virtual_address, 12)];
    if ((leaf & present) != 0) { return memory_result::already_mapped; }
    leaf = physical | present | writable | no_execute | (1ull << 3) | (1ull << 4);
    invalidate(virtual_address);
    return memory_result::none;
}

memory_result map_page(u64 virtual_address, u64 physical, page_permissions permissions) {
    return map_page_in(read_cr3(), virtual_address, physical, permissions);
}

memory_result unmap_pci_device_page(u64 virtual_address) {
    if (virtual_address < 0x32000000ull || virtual_address >= 0x33000000ull ||
        virtual_address % page_size) return memory_result::invalid;
    const u64 space = read_cr3();
    const memory_result result = unmap_page_in(space, virtual_address, nullptr);
    if (result != memory_result::none) return result;
    // Every process shares this kernel PD. Reclaim only an empty PCI leaf
    // table, leaving boot mappings and other active observers untouched.
    u64* pdpt = table(table(space)[0]);
    u64* pd = table(pdpt[0]);
    u64& entry = pd[index_of(virtual_address, 21)];
    if ((entry & present) == 0 || (entry & (huge | user))) return memory_result::none;
    u64* pt = table(entry);
    for (u32 index = 0; index < 512; ++index)
        if (pt[index] != 0) return memory_result::none;
    const u64 physical = entry & address_mask;
    entry = 0;
    // Single-core, no PCID: invalidate active paging-structure caches before
    // reuse; switching any other address space also reloads CR3.
    flush_tlb();
    if (release_page(physical) != memory_result::none) arch::halt();
    return memory_result::none;
}

memory_result unmap_page(u64 virtual_address) {
    return unmap_page_in(read_cr3(), virtual_address, nullptr);
}

memory_result unmap_page_in(u64 address_space, u64 virtual_address, u64* physical) {
    if ((address_space % page_size) != 0 || address_space >= max_managed_phys ||
        (virtual_address % page_size) != 0) { return memory_result::invalid; }
    u64* pml4 = table(address_space);
    const u64 pml4_entry = pml4[index_of(virtual_address, 39)];
    if ((pml4_entry & present) == 0 || (pml4_entry & huge) != 0) {
        return memory_result::not_mapped;
    }
    u64* pdpt = table(pml4_entry);
    const u64 pdpt_entry = pdpt[index_of(virtual_address, 30)];
    if ((pdpt_entry & present) == 0 || (pdpt_entry & huge) != 0) {
        return memory_result::not_mapped;
    }
    u64* pd = table(pdpt_entry);
    const u64 pd_entry = pd[index_of(virtual_address, 21)];
    if ((pd_entry & present) == 0) { return memory_result::not_mapped; }
    if ((pd_entry & huge) != 0) { return memory_result::invalid; }
    u64* pt = table(pd_entry);
    u64& leaf = pt[index_of(virtual_address, 12)];
    if ((leaf & present) == 0) { return memory_result::not_mapped; }
    const u64 unmapped = leaf & address_mask;
    if (!replace_mapping(address_space, virtual_address, leaf, 0)) return memory_result::out_of_memory;
    if (physical != nullptr) { *physical = unmapped; }
    // Thread reservations are repeatedly created/aborted in a live process.
    // Return their empty leaf tables too; the shared kernel tables stay intact.
    if (virtual_address >= 0x40000000ull && virtual_address < 0x80000000ull) {
        bool empty = true;
        for (u32 i = 0; i < 512; ++i) {
            if ((pt[i] & present) != 0) { empty = false; break; }
        }
        if (empty) {
            if (replace_mapping(address_space, virtual_address, pd[index_of(virtual_address, 21)], 0))
                (void)release_page(pd_entry & address_mask);
        }
    }
    return memory_result::none;
}

memory_result query_page_in(u64 address_space, u64 virtual_address, u64* physical,
                            page_permissions* permissions) {
    if (address_space == 0 || (address_space % page_size) != 0 ||
        address_space >= max_managed_phys || (virtual_address % page_size) != 0 ||
        physical == nullptr || permissions == nullptr) {
        return memory_result::invalid;
    }
    u64* pml4 = table(address_space);
    const u64 pml4_entry = pml4[index_of(virtual_address, 39)];
    if ((pml4_entry & present) == 0 || (pml4_entry & huge) != 0) {
        return memory_result::not_mapped;
    }
    u64* pdpt = table(pml4_entry);
    const u64 pdpt_entry = pdpt[index_of(virtual_address, 30)];
    if ((pdpt_entry & present) == 0 || (pdpt_entry & huge) != 0) {
        return memory_result::not_mapped;
    }
    u64* pd = table(pdpt_entry);
    const u64 pd_entry = pd[index_of(virtual_address, 21)];
    if ((pd_entry & present) == 0) { return memory_result::not_mapped; }
    if ((pd_entry & huge) != 0) { return memory_result::invalid; }
    const u64 leaf = table(pd_entry)[index_of(virtual_address, 12)];
    if ((leaf & present) == 0) { return memory_result::not_mapped; }
    *physical = leaf & address_mask;
    permissions->writable = (leaf & pd_entry & pdpt_entry & pml4_entry & writable) != 0;
    permissions->executable = ((leaf | pd_entry | pdpt_entry | pml4_entry) & no_execute) == 0;
    permissions->user = (leaf & pd_entry & pdpt_entry & pml4_entry & user) != 0;
    return memory_result::none;
}
memory_result query_logical_write_in(u64 space, u64 address, bool* result) {
    if (!result || !space || space % page_size || space >= max_managed_phys || address % page_size)
        return memory_result::invalid;
    const u64 e4 = table(space)[index_of(address, 39)];
    if (!(e4 & present) || (e4 & huge)) return memory_result::not_mapped;
    const u64 e3 = table(e4)[index_of(address, 30)];
    if (!(e3 & present) || (e3 & huge)) return memory_result::not_mapped;
    const u64 e2 = table(e3)[index_of(address, 21)];
    if (!(e2 & present) || (e2 & huge)) return memory_result::not_mapped;
    const u64 leaf = table(e2)[index_of(address, 12)];
    if (!(leaf & present)) return memory_result::not_mapped;
    *result = (leaf & logical_writable) != 0;
    return memory_result::none;
}
memory_result query_page(u64 virtual_address, u64* physical, page_permissions* permissions) {
    return query_page_in(read_cr3(), virtual_address, physical, permissions);
}

namespace {
constexpr u64 vm_begin = 0x100000000000ull, vm_end = 0x200000000000ull;
bool valid_vm_location(u64 space, u64 address) {
    return space && !(space % page_size) && space < max_managed_phys &&
           !(address % page_size) &&
           ((address >= 0x40000000ull && address < 0x80000000ull) ||
            (address >= vm_begin && address < vm_end));
}
bool empty_table(const u64* entries, const u64* skip = nullptr) {
    for (u32 i = 0; i < 512; ++i)
        if (&entries[i] != skip && entries[i] != 0) return false;
    return true;
}
u64* vm_leaf(u64 space, u64 address, u64** parent = nullptr) {
    const u64 e4=table(space)[index_of(address,39)];
    if ((e4 & (present | user | writable)) != (present | user | writable) || (e4 & huge)) return nullptr;
    const u64 e3=table(e4)[index_of(address,30)];
    if ((e3 & (present | user | writable)) != (present | user | writable) || (e3 & huge)) return nullptr;
    u64& e2=table(e3)[index_of(address,21)];
    if ((e2 & (present | user | writable)) != (present | user | writable) || (e2 & huge)) return nullptr;
    if (parent) *parent = &e2;
    return &table(e2)[index_of(address,12)];
}
bool valid_protection(vm_page_protection value) {
    return value==vm_page_protection::none || value==vm_page_protection::read ||
           value==vm_page_protection::read_write || value==vm_page_protection::read_execute;
}
u64 vm_entry(u64 physical, vm_page_protection protection) {
    if (protection==vm_page_protection::none) return physical | vm_hidden | user | no_execute;
    return physical | present | user |
        (protection==vm_page_protection::read_write ? writable | logical_writable : 0) |
        (protection==vm_page_protection::read_execute ? 0 : no_execute);
}
}
void vm_prune_empty_page_tables_in(u64 space, u64 address) {
    // Image/thread, anonymous and device VMAs share the same user page-table
    // lifecycle. In particular the device arena is above the anonymous arena.
    if (!space || space % page_size || space >= max_managed_phys || address % page_size ||
        address < 0x40000000ull || address >= (u64{1} << 47)) return;
    u64* pml4=table(space); u64& e4=pml4[index_of(address,39)];
    if ((e4 & (present | user | writable)) != (present | user | writable) || (e4 & huge)) return;
    u64* pdpt=table(e4); u64& e3=pdpt[index_of(address,30)];
    if ((e3 & (present | user | writable)) == (present | user | writable) && !(e3 & huge)) {
        u64* pd=table(e3); u64& e2=pd[index_of(address,21)];
        if ((e2 & (present | user | writable)) == (present | user | writable) &&
            !(e2 & huge) && empty_table(table(e2))) {
            const u64 physical=e2 & address_mask;
            if (replace_mapping(space, address, e2, 0)) (void)release_page(physical);
        }
        if (empty_table(pd)) {
            const u64 physical=e3 & address_mask;
            if (replace_mapping(space, address, e3, 0)) (void)release_page(physical);
        }
    }
    if (empty_table(pdpt)) {
        const u64 physical=e4 & address_mask;
        if (replace_mapping(space, address, e4, 0)) (void)release_page(physical);
    }
}
memory_result vm_scan_page_in(u64 space, u64* cursor, u64 end, bool* found) {
    if (!cursor || !found || !valid_vm_location(space,*cursor) || end<=*cursor ||
        end>0x200000000000ull || (end % page_size)) return memory_result::invalid;
    const u64 address=*cursor;
    *found=false;
    u64* entries=table(space);
    const u32 shifts[]={39,30,21};
    for (u32 i=0;i<3;++i) {
        const u64 entry=entries[index_of(address,shifts[i])];
        if (!(entry & present)) {
            const u64 next=(address | ((u64{1} << shifts[i])-1))+1;
            *cursor=next<end ? next : end;
            return memory_result::none;
        }
        if ((entry & (user | writable)) != (user | writable) || (entry & huge))
            return memory_result::invalid;
        entries=table(entry);
    }
    const u64 leaf=entries[index_of(address,12)];
    if (leaf & (present | vm_hidden)) {
        u64 physical=0; vm_page_protection protection{};
        if (vm_lookup_page_in(space,address,&physical,&protection)!=memory_result::none)
            return memory_result::invalid;
        *found=true;
    }
    *cursor=address+page_size;
    return memory_result::none;
}
bool vm_empty_user_leaf_in(u64 space, u64 address, bool require_tables) {
    if (!valid_vm_location(space, address)) return false;
    const u64* entries = table(space);
    constexpr u32 shifts[] = {39, 30, 21};
    constexpr u64 required = present | writable | user;
    for (const u32 shift : shifts) {
        const u64 entry = entries[index_of(address, shift)];
        if (entry == 0) return !require_tables;
        if ((entry & required) != required || (entry & huge)) return false;
        entries = table(entry);
    }
    return entries[index_of(address, 12)] == 0;
}

memory_result vm_prepare_page_in(u64 space,u64 address,u32* free_pages_on_failure) {
    if (!valid_vm_location(space,address)) return memory_result::invalid;
    if (!mutation_allowed(space)) return memory_result::out_of_memory;
    memory_result result=memory_result::none;
    u64* root=table(space);
    const u64 prior4=root[index_of(address,39)];
    if ((prior4 & present) && (prior4 & (user | writable)) != (user | writable)) return memory_result::invalid;
    u64* pdpt=ensure_table(root,index_of(address,39),true,&result,free_pages_on_failure);
    if (!pdpt) return result;
    const u64 prior3=pdpt[index_of(address,30)];
    if ((prior3 & present) && (prior3 & (user | writable)) != (user | writable)) return memory_result::invalid;
    u64* pd=ensure_table(pdpt,index_of(address,30),true,&result,free_pages_on_failure);
    if (!pd) { vm_prune_empty_page_tables_in(space,address); return result; }
    const u64 prior2=pd[index_of(address,21)];
    if ((prior2 & present) && (prior2 & (user | writable)) != (user | writable)) return memory_result::invalid;
    u64* pt=ensure_table(pd,index_of(address,21),true,&result,free_pages_on_failure);
    if (!pt) { vm_prune_empty_page_tables_in(space,address); return result; }
    return vm_leaf(space,address) ? memory_result::none : memory_result::invalid;
}
memory_result vm_lookup_page_in(u64 space,u64 address,u64* physical,vm_page_protection* protection) {
    if (!valid_vm_location(space,address) || !physical || !protection) return memory_result::invalid;
    const u64* leaf=vm_leaf(space,address);
    if (!leaf || !(*leaf & (present | vm_hidden))) return memory_result::not_mapped;
    const u64 entry=*leaf;
    if ((entry & (present | vm_hidden)) == (present | vm_hidden) ||
        !(entry & user) || !user_page_references(entry & address_mask)) return memory_result::invalid;
    *physical=entry & address_mask;
    *protection=(entry & vm_hidden) ? vm_page_protection::none :
        (entry & logical_writable) ? vm_page_protection::read_write :
        !(entry & no_execute) ? vm_page_protection::read_execute : vm_page_protection::read;
    return memory_result::none;
}
memory_result vm_install_page_in(u64 space,u64 address,u64 physical,vm_page_protection protection) {
    if (!valid_vm_location(space,address) || !valid_protection(protection) || !user_page_references(physical)) return memory_result::invalid;
    if (!mutation_allowed(space)) return memory_result::out_of_memory;
    u64* leaf=vm_leaf(space,address);
    if (!leaf) return memory_result::not_mapped;
    if (*leaf) return memory_result::already_mapped;
    // A genuinely empty leaf has no cached translation. Prior removals are
    // acknowledged before returning; publish initialized backing only once.
    __atomic_store_n(leaf,vm_entry(physical,protection),__ATOMIC_RELEASE);
    if (read_cr3()==space) invalidate(address);
    return memory_result::none;
}
memory_result vm_protect_page_in(u64 space,u64 address,vm_page_protection protection) {
    if (!valid_protection(protection)) return memory_result::invalid;
    u64 physical=0; vm_page_protection old{};
    const auto result=vm_lookup_page_in(space,address,&physical,&old);
    if (result!=memory_result::none) return result;
    u64 replacement=vm_entry(physical,protection);
    if (protection==vm_page_protection::read_write && user_page_references(physical)>1)
        replacement=(replacement & ~writable) | cow_private;
    if (!replace_mapping(space, address, *vm_leaf(space,address), replacement)) return memory_result::out_of_memory;
    return memory_result::none;
}
memory_result vm_protect_shared_page_in(u64 space, u64 address, vm_page_protection protection) {
    if (protection != vm_page_protection::none && protection != vm_page_protection::read &&
        protection != vm_page_protection::read_write) return memory_result::invalid;
    u64 physical = 0;
    vm_page_protection old{};
    const auto result = vm_lookup_page_in(space, address, &physical, &old);
    if (result != memory_result::none) return result;
    auto* leaf = vm_leaf(space, address);
    if (!leaf || !(*leaf & no_execute) || (*leaf & cow_private)) return memory_result::invalid;
    // The VMA authorizes shared writes. A second reference is an alias,
    // so keep both write bits and the original frame on an RW transition.
    if (!replace_mapping(space, address, *leaf, vm_entry(physical, protection)))
        return memory_result::out_of_memory;
    return memory_result::none;
}
memory_result vm_detach_page_in(u64 space,u64 address,u64* physical) {
    vm_page_protection old{}; u64 page_physical=0;
    const auto result=vm_lookup_page_in(space,address,&page_physical,&old);
    if (result!=memory_result::none) return result;
    if (!replace_mapping(space, address, *vm_leaf(space,address), 0)) return memory_result::out_of_memory;
    if (physical) *physical=page_physical;
    return memory_result::none;
}
memory_result vm_remove_page_in(u64 space,u64 address,u64* physical) {
    u64 backing = 0;
    vm_page_protection protection{};
    const auto result = vm_lookup_page_in(space, address, &backing, &protection);
    if (result != memory_result::none) return result;
    u64* parent = nullptr;
    auto* leaf = vm_leaf(space, address, &parent);
    if (!leaf) return memory_result::not_mapped;
    // Detach the whole PT only when every sibling is zero. A hidden leaf
    // still owns backing. The PT and its last leaf stay intact until the
    // full-context flush succeeds, so rollback needs only the parent entry.
    const u64 pt = *parent & address_mask;
    const bool last = empty_table(table(*parent), leaf);
    if (!replace_mapping(space, address, last ? *parent : *leaf, 0))
        return memory_result::out_of_memory;
    if (physical) *physical = backing;
    if (last) {
        (void)release_page(pt);
        vm_prune_empty_page_tables_in(space, address);
    }
    return memory_result::none;
}

memory_result release_user_pages_batch(u64 space,u64* cursor,u32* released_pages,u32 budget) {
    constexpr u64 end=u64{1}<<47;
    if (!space || space%page_size || space>=max_managed_phys || !cursor || !released_pages ||
        *cursor<0x40000000ull || *cursor>end || *cursor%page_size || !budget)
        return memory_result::invalid;
    while (budget-- && *cursor<end) {
        const u64 address=*cursor;
        u64* root=table(space); u64& e4=root[index_of(address,39)];
        if (!(e4 & present)) { *cursor=(address|((u64{1}<<39)-1))+1; continue; }
        if ((e4 & (user|writable))!=(user|writable) || (e4 & huge)) return memory_result::invalid;
        u64* pdpt=table(e4); u64& e3=pdpt[index_of(address,30)];
        if (!(e3 & present)) { *cursor=(address|((u64{1}<<30)-1))+1; continue; }
        if ((e3 & (user|writable))!=(user|writable) || (e3 & huge)) return memory_result::invalid;
        u64* pd=table(e3); u64& e2=pd[index_of(address,21)];
        if (!(e2 & present)) { *cursor=(address|((u64{1}<<21)-1))+1; continue; }
        if ((e2 & (user|writable))!=(user|writable) || (e2 & huge)) return memory_result::invalid;
        u64* pt=table(e2);u64& leaf=pt[index_of(address,12)];
        if (leaf & (present|vm_hidden)) {
            if ((leaf & (present|vm_hidden))==(present|vm_hidden) || !(leaf & user) ||
                !user_page_references(leaf & address_mask)) return memory_result::invalid;
            const u64 physical=leaf & address_mask;
            if (!replace_mapping(space, address, leaf, 0)) return memory_result::out_of_memory;
            if(release_user_page(physical)!=memory_result::none)return memory_result::invalid;
            ++*released_pages;
        }
        *cursor+=page_size;
        if (empty_table(pt)) vm_prune_empty_page_tables_in(space, address);
    }
    return memory_result::none;
}
namespace arch {
namespace {
bool cow1_valid_space(u64 space, u64 address) {
    return space && !(space % page_size) && space < max_managed_phys &&
           !(address % page_size) && address >= 0x40000000ull && address < (u64{1} << 47);
}
u64* cow1_leaf(u64 space, u64 address) {
    u64* entries = table(space);
    const u32 shifts[] = {39, 30, 21};
    for (u32 shift : shifts) {
        const u64 entry = entries[index_of(address, shift)];
        if ((entry & (present | user | writable)) != (present | user | writable) ||
            (entry & huge)) return nullptr;
        entries = table(entry);
    }
    return &entries[index_of(address, 12)];
}
}
memory_result cow1_stage_page(u64 source, u64 destination, u64 address, i64* fail_retain) {
    if (!cow1_valid_space(source,address) || !cow1_valid_space(destination,address) || source==destination)
        return memory_result::invalid;
    if (!mutation_allowed(destination)) return memory_result::out_of_memory;
    const u64* leaf=cow1_leaf(source,address);
    if (!leaf || !(*leaf & (present | vm_hidden))) return memory_result::not_mapped;
    const u64 entry=*leaf, physical=entry & address_mask;
    page_permissions effective{};
    u64 queried=0;
    if ((entry & present) && query_page_in(source,address,&queried,&effective)!=memory_result::none)
        return memory_result::invalid;
    constexpr u64 allowed=address_mask | present | writable | user | (u64{1}<<5) | (u64{1}<<6) |
                          logical_writable | vm_hidden | cow_private | no_execute;
    const cow::snapshot_page facts{bool(entry & present),bool(entry & vm_hidden),bool(entry & user),
        true,true,bool(entry & writable),bool(entry & logical_writable),
        (entry & present) ? effective.executable : !(entry & no_execute),
        bool(entry & cow_private),user_page_references(physical)};
    const auto action=cow::classify_snapshot(facts);
    if ((entry & ~allowed) || action==cow::snapshot_action::invalid) return memory_result::invalid;
    memory_result result=memory_result::none;
    u64* pml4=table(destination);
    if ((pml4[index_of(address,39)] & present) &&
        (pml4[index_of(address,39)] & (user | writable)) != (user | writable)) return memory_result::invalid;
    u64* pdpt=ensure_table(pml4,index_of(address,39),true,&result);
    if (!pdpt) return result;
    if ((pdpt[index_of(address,30)] & present) &&
        (pdpt[index_of(address,30)] & (user | writable)) != (user | writable)) return memory_result::invalid;
    u64* pd=ensure_table(pdpt,index_of(address,30),true,&result);
    if (!pd) return result;
    if ((pd[index_of(address,21)] & present) &&
        (pd[index_of(address,21)] & (user | writable)) != (user | writable)) return memory_result::invalid;
    u64* pt=ensure_table(pd,index_of(address,21),true,&result);
    if (!pt) return result;
    u64& target=pt[index_of(address,12)];
    if (target) return memory_result::already_mapped;
    if (fail_retain && *fail_retain==0) return memory_result::out_of_memory;
    result=retain_user_page(physical);
    if (result!=memory_result::none) return result;
    if (fail_retain && *fail_retain>0) --*fail_retain;
    target=entry;
    if ((entry & present) && !effective.executable) target |= no_execute;
    if (action==cow::snapshot_action::writable_cow) target=(target & ~writable) | cow_private;
    return memory_result::none;
}
memory_result cow1_publish_page(u64 source, u64 destination, u64 address) {
    if (!cow1_valid_space(source,address) || !cow1_valid_space(destination,address) || source==destination)
        return memory_result::invalid;
    u64* parent=cow1_leaf(source,address); const u64* child=cow1_leaf(destination,address);
    if (!parent || !child || !(*child & (present | vm_hidden)) ||
        (*parent & address_mask)!=(*child & address_mask) || user_page_references(*parent & address_mask)<2)
        return memory_result::invalid;
    constexpr u64 identity=present | vm_hidden | user | logical_writable | no_execute;
    u64 normalized=*parent;
    if (*parent & present) {
        u64 physical=0; page_permissions effective{};
        if (query_page_in(source,address,&physical,&effective)!=memory_result::none)
            return memory_result::invalid;
        if (!effective.executable) normalized |= no_execute;
    }
    if ((normalized & identity)!=(*child & identity) || !(*parent & user) ||
        ((*parent & writable) && !(*child & cow_private)) || (*child & writable))
        return memory_result::invalid;
    if (*child & cow_private) {
        if (!(*parent & logical_writable) || !(*parent & present) || (normalized & no_execute)==0)
            return memory_result::invalid;
        if (!replace_mapping(source, address, *parent, (*parent & ~writable) | cow_private | no_execute))
            return memory_result::out_of_memory;
    }
    return memory_result::none;
}
memory_result cow1_install_shared_page(u64 space, u64 address, u64 physical) {
    if (!cow1_valid_space(space, address) || user_page_references(physical) < 2)
        return memory_result::invalid;
    if (!mutation_allowed(space)) return memory_result::out_of_memory;
    u64* leaf = cow1_leaf(space, address);
    if (!leaf) return memory_result::not_mapped;
    if (*leaf) return memory_result::already_mapped;
    *leaf = (vm_entry(physical, vm_page_protection::read_write) & ~writable) | cow_private;
    if (read_cr3() == space) invalidate(address);
    return memory_result::none;
}
memory_result cow1_resolve_page(u64 space, u64 address) {
    user_write_page page{};
    const auto inspected=inspect_user_write_in(space,address,page);
    if (inspected!=memory_result::none) return inspected;
    if (page.address==0) return memory_result::invalid;
    local_vm_update publication{};
    const auto admitted = begin_local_vm_update(space, publication);
    if (admitted != memory_result::none) return admitted;
    const auto staged=stage_user_write(page);
    if (staged!=memory_result::none) {
        if (!end_local_vm_update(publication)) halt();
        return staged;
    }
    if (!user_write_unchanged_in(space,page)) {
        if (page.replacement) (void)release_user_page(page.replacement);
        if (!end_local_vm_update(publication)) halt();
        return memory_result::invalid;
    }
    publish_user_write_in(space,page);
    if (!end_local_vm_update(publication)) halt();
    return memory_result::none;
}
namespace {
// Consume at most one leaf or missing-subtree entry per call.
memory_result cow1_next(u64 space, u64* cursor, bool* found) {
    constexpr u64 end=u64{1}<<47;
    const u64 address=*cursor;
    u64* entries=table(space);
    const u32 shifts[]={39,30,21};
    *found=false;
    for (u32 shift : shifts) {
        const u64 entry=entries[index_of(address,shift)];
        if (!(entry & present)) {
            const u64 next=(address | ((u64{1}<<shift)-1))+1;
            *cursor=next<end ? next : end;
            return memory_result::none;
        }
        if ((entry & (user | writable))!=(user | writable) || (entry & huge))
            return memory_result::invalid;
        entries=table(entry);
    }
    const u64 entry=entries[index_of(address,12)];
    if (entry && !(entry & (present | vm_hidden))) return memory_result::invalid;
    *found=(entry & (present | vm_hidden))!=0;
    *cursor=address+page_size;
    return memory_result::none;
}
bool cow1_valid_cursor(u64 space, u64 destination, const u64* cursor, u32 budget) {
    return cursor && budget && space && destination && space!=destination &&
           !(space%page_size) && !(destination%page_size) &&
           space<max_managed_phys && destination<max_managed_phys &&
           *cursor>=0x40000000ull && *cursor<=(u64{1}<<47) && !(*cursor%page_size);
}
}
memory_result cow1_stage_batch(u64 source, u64 destination, u32 limit,
                               u32* staged, u64* cursor, u32 budget, i64* fail_retain) {
    if (!staged || !cow1_valid_cursor(source,destination,cursor,budget)) return memory_result::invalid;
    while (budget-- && *cursor<(u64{1}<<47)) {
        const u64 address=*cursor;
        u64 next=address; bool found=false;
        const auto scan=cow1_next(source,&next,&found);
        if (scan!=memory_result::none) return scan;
        if (found) {
            if (*staged>=limit) return memory_result::out_of_memory;
            const auto result=cow1_stage_page(source,destination,address,fail_retain);
            if (result!=memory_result::none) return result;
            ++*staged;
        }
        *cursor=next;
    }
    return memory_result::none;
}
memory_result cow1_publish_batch(u64 source, u64 destination, u64* cursor, u32 budget) {
    if (!cow1_valid_cursor(source,destination,cursor,budget)) return memory_result::invalid;
    while (budget-- && *cursor<(u64{1}<<47)) {
        const u64 address=*cursor;
        u64 next=address; bool found=false;
        const auto scan=cow1_next(source,&next,&found);
        if (scan!=memory_result::none) return scan;
        if (found) {
            const auto result=cow1_publish_page(source,destination,address);
            if (result!=memory_result::none) return result;
        }
        *cursor=next;
    }
    return memory_result::none;
}
}

memory_result inspect_user_write_in(u64 space,u64 address,user_write_page& page) {
    page={};
    if (!arch::cow1_valid_space(space,address)) return memory_result::invalid;
    const u64* leaf=arch::cow1_leaf(space,address);
    if (!leaf || (*leaf & (present | user))!=(present | user)) return memory_result::not_mapped;
    const u64 entry=*leaf;
    if (entry & writable) return memory_result::none;
    constexpr u64 required=present | user | logical_writable | cow_private | no_execute;
    constexpr u64 allowed=address_mask | required | (u64{1}<<5) | (u64{1}<<6);
    if ((entry & required)!=required || (entry & ~allowed) ||
        !user_page_references(entry & address_mask)) return memory_result::invalid;
    page={address,entry,0};
    return memory_result::none;
}

memory_result stage_user_write(user_write_page& page) {
    const u64 physical=page.mapping & address_mask;
    if (user_page_references(physical)==1) return memory_result::none;
    const auto result=allocate_user_page(&page.replacement);
    if (result!=memory_result::none) return result;
    auto* destination=static_cast<u64*>(physical_pointer(page.replacement));
    const auto* source=static_cast<const u64*>(physical_pointer(physical));
    for (u32 i=0;i<page_size/sizeof(u64);++i) destination[i]=source[i];
    return memory_result::none;
}

bool user_write_unchanged_in(u64 space,const user_write_page& page) {
    const u64* leaf=arch::cow1_leaf(space,page.address);
    constexpr u64 hardware_observation=(u64{1}<<5) | (u64{1}<<6);
    return leaf && ((*leaf ^ page.mapping) & ~hardware_observation)==0;
}

void publish_user_write_in(u64 space,user_write_page& page) {
    u64* leaf=arch::cow1_leaf(space,page.address);
    const u64 old=page.mapping & address_mask;
    const u64 physical=page.replacement ? page.replacement : old;
    if (!replace_mapping(space, page.address, *leaf,
                         ((page.mapping & ~address_mask) | physical | writable) & ~cow_private)) arch::halt();
    if (page.replacement && release_user_page(old)!=memory_result::none) arch::halt();
    page.replacement=0;
}

enum class user_page_transfer : u8 { copy, view };
static memory_result transfer_user_pages_batch(u64 source, u64 destination, u32 page_limit,
                                               u32* copied_pages, u64* cursor, u32 budget, user_page_transfer mode) {
    constexpr u64 end=u64{1}<<47;
    if (!copied_pages || !cursor || !source || !destination || source==destination ||
        source%page_size || destination%page_size || source>=max_managed_phys ||
        destination>=max_managed_phys || *cursor<0x40000000ull || *cursor>end ||
        (*cursor%page_size) || !budget) return memory_result::invalid;
    while (budget-- && *cursor<end) {
        const u64 address=*cursor;
        const u64* entries=table(source);
        const u32 shifts[]={39,30,21};
        u64 parents=present|writable|user;
        bool skip=false;
        for (u32 i=0;i<3;++i) {
            const u64 entry=entries[index_of(address,shifts[i])];
            if (!(entry & present)) {
                const u64 next=(address | ((u64{1}<<shifts[i])-1))+1;
                *cursor=next<end ? next : end; skip=true; break;
            }
            if (entry & huge) return memory_result::invalid;
            parents &= entry;
            entries=table(entry);
        }
        if (skip) continue;
        const u64 leaf=entries[index_of(address,12)];
        if (!(leaf & (present|vm_hidden))) { *cursor+=page_size; continue; }
        const bool hidden=(leaf & vm_hidden)!=0;
        if ((hidden && (leaf & present)) || !(leaf & parents & user) ||
            !user_page_references(leaf & address_mask)) return memory_result::invalid;
        if (*copied_pages>=page_limit) return memory_result::out_of_memory;
        u64 physical=0;
        if (mode==user_page_transfer::view) {
            // A private COW intent would detach on first write. Publishing
            // such a page as a shared view would lose writes to its peer.
            if (leaf & cow_private) return memory_result::invalid;
            physical=leaf & address_mask;
            const auto retained=retain_user_page(physical);
            if (retained!=memory_result::none) return retained;
        } else {
            const auto allocated=allocate_user_page(&physical);
            if (allocated!=memory_result::none) return allocated;
            auto* output=static_cast<u64*>(physical_pointer(physical));
            const auto* input=static_cast<const u64*>(physical_pointer(leaf & address_mask));
            for (u32 word=0;word<page_size/sizeof(u64);++word) output[word]=input[word];
        }
        memory_result mapped;
        if (hidden) {
            mapped=vm_prepare_page_in(destination,address);
            if (mapped==memory_result::none)
                mapped=vm_install_page_in(destination,address,physical,vm_page_protection::none);
            if (mapped!=memory_result::none) vm_prune_empty_page_tables_in(destination,address);
        } else {
            const u64 e4=table(source)[index_of(address,39)];
            const u64 e3=table(e4)[index_of(address,30)];
            const u64 e2=table(e3)[index_of(address,21)];
            const page_permissions perms{(leaf & parents & writable)!=0,
                ((leaf|e2|e3|e4) & no_execute)==0,true};
            mapped=map_page_in(destination,address,physical,perms);
        }
        if (mapped!=memory_result::none) { (void)release_user_page(physical); return mapped; }
        ++*copied_pages; *cursor+=page_size;
    }
    return memory_result::none;
}
memory_result copy_user_pages_batch(u64 source, u64 destination, u32 page_limit,
                                    u32* copied_pages, u64* cursor, u32 budget) {
    return transfer_user_pages_batch(source, destination, page_limit, copied_pages, cursor, budget,
                                     user_page_transfer::copy);
}
memory_result view_user_pages_batch(u64 source, u64 destination, u32 page_limit,
                                    u32* mapped_pages, u64* cursor, u32 budget) {
    return transfer_user_pages_batch(source, destination, page_limit, mapped_pages, cursor, budget,
                                     user_page_transfer::view);
}
memory_result copy_user_pages_in(u64 source, u64 destination, u32 page_limit,
                                 u32* copied_pages) {
    if (!copied_pages) return memory_result::invalid;
    *copied_pages=0;
    u64 cursor=0x40000000ull;
    while (cursor!=(u64{1}<<47)) {
        const auto result=copy_user_pages_batch(source,destination,page_limit,copied_pages,&cursor,32);
        if (result!=memory_result::none) return result;
    }
    return memory_result::none;
}

}

extern "C" xos::u8 kernel_start[], data_start[];
namespace xos::arch {
bool activate_address_space(u64 address_space) {
    if (!address_space || address_space % page_size || address_space >= max_managed_phys) return false;
    // PCID is not enabled in this profile. A CR3 write flushes the old user
    // context before the registry records departure and permits reclamation.
    return tlb_spaces.switch_space(current_cpu_id(), 1, address_space == bootstrap_address_space ? 0 : address_space,
        [address_space]() { write_cr3(address_space); return true; }) == tlb::result::complete;
}

u64 kernel_address_space() { return bootstrap_address_space ? bootstrap_address_space : read_cr3(); }
bool paging_register_cpu(u32 cpu) { return tlb_spaces.add_cpu(cpu, 1) == tlb::result::complete; }
bool prepare_ap_trampoline(const u8* bytes, u64 length) {
    if (!bytes || !length || length > 1024 || online_cpu_count() != 1 ||
        kernel_address_space() >= (u64{1} << 32)) return false;
    auto* pml4 = table(kernel_address_space());
    if (!(pml4[0] & present) || (pml4[0] & huge)) return false;
    auto* pdpt = table(pml4[0]);
    if (!(pdpt[0] & present) || (pdpt[0] & huge)) return false;
    auto* pd = table(pdpt[0]);
    if (!(pd[0] & present) || (pd[0] & huge)) return false;
    auto& entry = table(pd[0])[7];
    if ((entry & (address_mask | present | writable)) != (0x7000 | present | writable)) return false;
    auto* destination = reinterpret_cast<u8*>(0x7000);
    for (u64 i = 0; i < length; ++i) destination[i] = bytes[i];
    entry = 0x7000 | present; // RX, supervisor-only; startup records are on a separate RW+NX page
    invalidate(0x7000);
    return true;
}

bool address_space_reclaim_ready(u64 address_space, u64 now, u64 deadline) {
    if (!address_space || address_space == read_cr3()) return false;
    tlb::snapshot pending{};
    return tlb_spaces.begin(address_space, now, deadline, pending) == tlb::result::complete;
}

u64 create_address_space() {
    u64 pml4_physical = 0;
    u64 pdpt_physical = 0;
    u64 user_pd_physical = 0;
    if (allocate_page(&pml4_physical) != memory_result::none) { return 0; }
    if (allocate_page(&pdpt_physical) != memory_result::none) {
        (void)release_page(pml4_physical);
        return 0;
    }
    if (allocate_page(&user_pd_physical) != memory_result::none) {
        (void)release_page(pdpt_physical);
        (void)release_page(pml4_physical);
        return 0;
    }
    if (!bootstrap_address_space) bootstrap_address_space = read_cr3();
    u64* current_pml4 = table(read_cr3());
    const u64 pml4_entry = current_pml4[0];
    if ((pml4_entry & present) == 0 || (pml4_entry & huge) != 0) {
        (void)release_page(user_pd_physical);
        (void)release_page(pdpt_physical);
        (void)release_page(pml4_physical);
        return 0;
    }
    u64* current_pdpt = table(pml4_entry);
    const u64 kernel_pd_entry = current_pdpt[0];
    if ((kernel_pd_entry & present) == 0 || (kernel_pd_entry & huge) != 0) {
        (void)release_page(user_pd_physical);
        (void)release_page(pdpt_physical);
        (void)release_page(pml4_physical);
        return 0;
    }
    u64* new_pml4 = table(pml4_physical);
    u64* new_pdpt = table(pdpt_physical);
    for (u32 i = 256; i < 512; ++i) new_pml4[i] = current_pml4[i] & ~user;
    new_pml4[0] = pdpt_physical | present | writable | user;
    new_pdpt[0] = (kernel_pd_entry & address_mask) | present | writable;
    new_pdpt[1] = user_pd_physical | present | writable | user;
    if (tlb_spaces.create(pml4_physical) != tlb::result::complete) {
        (void)release_page(user_pd_physical);
        (void)release_page(pdpt_physical);
        (void)release_page(pml4_physical);
        return 0;
    }
    return pml4_physical;
}

u64 destroy_address_space(u64 address_space) {
    if (address_space == 0 || (address_space % page_size) != 0 || address_space >= max_managed_phys) { return 0; }
    // Callers collecting a live process first use address_space_reclaim_ready
    // and keep its owning process/CR3 on failure. Constructor/self-check roots
    // have never run. Refuse an unexpected unsafe direct teardown rather than
    // returning a success-shaped page count and losing the caller's reference.
    tlb::snapshot retirement{};
    if (address_space == read_cr3() ||
        tlb_spaces.begin(address_space, 0, ~u64{0}, retirement) != tlb::result::complete ||
        tlb_spaces.claim(retirement.request) != tlb::result::complete) halt();
    u64 freed = 0;
    u64* pml4 = table(address_space);
    for (u32 l4 = 0; l4 < 256; ++l4) {
        const u64 e4 = pml4[l4];
        if (!(e4 & present) || (e4 & huge)) continue;
        u64* pdpt = table(e4);
        for (u32 l3 = 0; l3 < 512; ++l3) {
            if (l4 == 0 && l3 == 0) continue; // shared kernel map
            const u64 e3 = pdpt[l3];
            if (!(e3 & present) || (e3 & huge)) continue;
            u64* pd = table(e3);
            for (u32 l2 = 0; l2 < 512; ++l2) {
                const u64 e2 = pd[l2];
                if (!(e2 & present) || (e2 & huge)) continue;
                u64* pt = table(e2);
                for (u32 l1 = 0; l1 < 512; ++l1) {
                    if (pt[l1] & (present | vm_hidden)) {
                        const u64 physical = pt[l1] & address_mask;
                        const bool last_reference = user_page_references(physical) == 1;
                        if (release_user_page(physical) == memory_result::none && last_reference) ++freed;
                    }
                }
                if (release_page(e2 & address_mask) == memory_result::none) ++freed;
            }
            if (release_page(e3 & address_mask) == memory_result::none) ++freed;
        }
        if (release_page(e4 & address_mask) == memory_result::none) ++freed;
    }
    if (release_page(address_space) == memory_result::none) ++freed;
    if (tlb_spaces.finish(retirement.request) != tlb::result::complete) halt();
    return freed;
}

void paging_init(const boot_info& info, const memory_region* regions) {
    // Bootstrap low mappings are owned by the loader. RAM expansion uses a
    // different, supervisor-only upper-half slot; user VA starts at 1 GiB.
    if (!ram_tables.build(regions, info.region_count, supported_physical_address_limit(), physical_address,
                          reinterpret_cast<u64>(kernel_start), reinterpret_cast<u64>(data_start))) {
        halt();
    }
    auto* pml4 = table(read_cr3());
    pml4[256] = physical_address(ram_tables.pdpt) | present | writable | no_execute;
    flush_tlb();
    ram_map_ready = true;
}
}
