// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/memory.hpp>
#include <xos/thread_abi.hpp>
#include <xos/process_budget_abi.hpp>
#include <xos/ipc_v1_abi.hpp>
#include "src/kernel/core/vm_continuation.hpp"
#include "src/kernel/core/anonymous_reservations.hpp"
#include "src/kernel/core/local_vm_update.hpp"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <sys/mman.h>
using namespace xos;
namespace { unsigned char* ram; }
namespace xos {
u64 supported_physical_address_limit() { return 32ull << 20; }
void* physical_pointer(u64 physical) { assert(physical < supported_physical_address_limit()); return ram + physical; }
u64 physical_address(const void* pointer) { return static_cast<u64>(static_cast<const unsigned char*>(pointer) - ram); }
// This VMA fixture uses hosted leaves on one CPU; the real lease registry is
// exercised by tlb_rendezvous_host and cow_runtime_host_test.
memory_result begin_local_vm_update(u64 root, local_vm_update& update) {
    assert(root && !update.root); update = {root, root, 1, 0}; return memory_result::none;
}
bool end_local_vm_update(local_vm_update& update) { update = {}; return true; }
}
namespace xos::arch { [[noreturn]] void halt() { std::abort(); } }
struct process_record {
    u32 user_pages = 0, budget_reserved_pages = 0;
    u64 cr3 = 1, heap_break = process_heap_begin, pid = 11;
    vm_continuation continuation;
};
struct thread_record { process_record* process; u64 tid, stack_bottom, stack_top, tls_begin, tls_end; };
static process_record tasks[2];
static process_record* current = &tasks[0];
static process_record*& active_process() { return current; }
static anonymous_vm::reservations vm1_probe_regions[2], ipc_v1_close_regions;
#include "grant_vma_records.inc"
static ipc_v1_grant_record ipc_v1_grants[ipc_v1_max_grants_system];
static ipc_v1_grant_handle_record ipc_v1_grant_handles[ipc_v1_max_grants_system*ipc_v1_max_handles_per_process];
static ipc_v1_grant_mapping_record ipc_v1_grant_mappings[ipc_v1_max_grant_mappings_system];
static process_record* task_by_pid(u64 pid) { for(auto& process:tasks)if(process.pid==pid)return &process;return nullptr; }
static u32 task_index(process_record* process) { return static_cast<u32>(process-tasks); }
static bool pinned;
static i64 map_fail = -1;
static i64 detach_fail_after = -1;
struct mapping { u64 physical; page_permissions permissions; };
static std::map<std::pair<u64,u64>, mapping> pages;
[[noreturn]] void halt() { std::abort(); }
bool budget_admit(const process_record&, process_budget_vector) { return true; }
bool pinned_range(process_record* process, u64, u64) { return pinned && process==current; }
u64 page_align_up(u64 address) { return (address + page_size - 1) & ~(page_size - 1); }
void copy_bytes(void* destination,const void* source,u64 bytes) { std::memcpy(destination,source,bytes); }
void copy_from_user(void* destination, u64 source, u64 bytes) {
    copy_bytes(destination, reinterpret_cast<const void*>(source), bytes);
}
template<class T, unsigned long N> u32 slot_index(T (&array)[N],T* pointer) { return static_cast<u32>(pointer-array); }
namespace xos {
memory_result map_page_in(u64 space,u64 address,u64 physical,page_permissions permissions) {
    if(map_fail==0)return memory_result::out_of_memory;
    if(map_fail>0)--map_fail;
    return pages.emplace(std::make_pair(space,address),mapping{physical,permissions}).second
        ? memory_result::none : memory_result::already_mapped;
}
memory_result unmap_page_in(u64 space,u64 address,u64* physical) {
    const auto it=pages.find({space,address}); if(it==pages.end())return memory_result::not_mapped;
    if(physical) *physical=it->second.physical;
    pages.erase(it); return memory_result::none;
}
memory_result vm_remove_page_in(u64 space,u64 address,u64* physical) { return unmap_page_in(space,address,physical); }
memory_result vm_detach_page_in(u64 space,u64 address,u64* physical) {
    if (detach_fail_after == 0) return memory_result::out_of_memory;
    if (detach_fail_after > 0) --detach_fail_after;
    return unmap_page_in(space,address,physical);
}
memory_result vm_install_page_in(u64 space,u64 address,u64 physical,vm_page_protection protection) {
    return map_page_in(space,address,physical,{protection==vm_page_protection::read_write,false,true});
}
void vm_prune_empty_page_tables_in(u64,u64) {}
memory_result query_page_in(u64 space,u64 address,u64* physical,page_permissions* permissions) {
    const auto it=pages.find({space,address});if(it==pages.end())return memory_result::not_mapped;
    *physical=it->second.physical;*permissions=it->second.permissions;return memory_result::none;
}
memory_result query_logical_write_in(u64 space,u64 address,bool* output) {
    const auto it=pages.find({space,address});if(it==pages.end())return memory_result::not_mapped;
    *output=it->second.permissions.writable;return memory_result::none;
}
}
bool map_user(u64 space,u64 address,u64 physical,page_permissions permissions) {
    return map_page_in(space,address,physical,permissions)==memory_result::none;
}
#include "vma_production.inc"
#include "grant_vma_production.inc"
static void setup() {
    assert(pages.empty());
    for(auto& process:tasks) process={};
    tasks[1].cr3=2;tasks[1].pid=22;
    for(auto& state:vm1_probe_regions)state.clear();
    for(auto& process:tasks)assert(initialize_process_areas(&process));
    boot_info info{};info.reserved_low_end=0x100000;info.kernel_start=0x100000;info.kernel_end=0x180000;info.region_count=1;
    const memory_region region{0,supported_physical_address_limit(),memory_kind::usable,1};memory_init(info,&region);
}
static void heap_rollback() {
    const auto before=memory_status();const auto original=process_areas(current).size();
    memory_self_test_fail_after(2);
    assert(set_heap_break(process_heap_begin+4*page_size)==process_error_resources);
    memory_self_test_fail_after(-1);
    assert(pages.empty() && current->heap_break==process_heap_begin && !current->user_pages);
    assert(memory_status().free_pages==before.free_pages && process_areas(current).size()==original);
    assert(!process_areas(current).find(process_heap_begin).committed);
    map_fail=1;
    assert(set_heap_break(process_heap_begin+4*page_size)==process_error_resources);
    map_fail=-1;assert(pages.empty() && memory_status().free_pages==before.free_pages);
    assert(set_heap_break(process_heap_begin+8*page_size)==static_cast<i64>(process_heap_begin+8*page_size));
    assert(process_areas(current).find(process_heap_begin).committed);
    pinned=true;assert(set_heap_break(process_heap_begin)==thread_error_busy && current->user_pages==8);pinned=false;
    // Fill all nonanonymous records, then shrink a committed heap suffix.
    // The final ledger merges with its reservation tail; a temporary split
    // must not turn a valid full-table shrink into an unrecoverable failure.
    u64 address=0x100000000ull;
    while(process_areas(current).size()<vma::other_limit) {
        assert(!process_areas(current).insert({address,address+page_size,address,vma::kind::image,1,true}));address+=2*page_size;
    }
    assert(set_heap_break(process_heap_begin+4*page_size)==static_cast<i64>(process_heap_begin+4*page_size));
    assert(set_heap_break(process_heap_begin)==static_cast<i64>(process_heap_begin));
    assert(pages.empty() && memory_status().free_pages==before.free_pages);
    process_areas(current).clear();assert(initialize_process_areas(current));
}
static void thread_and_device_ownership() {
    auto& areas=process_areas(current);const auto before=memory_status();
    const u64 base=thread_arena_begin;
    thread_record thread{current,77,base+3*0x100000,base+thread_slot_bytes,base,base+2*page_size};
    // A legacy image page inside a future thread slot must survive failed admission.
    assert(add_user_page(current,base+0x200000,nullptr,0,0,{false,true,true}));
    const auto occupied=areas.find(base+0x200000);assert(occupied.type==vma::kind::image);
    assert(!reserve_thread_areas(thread));assert(areas.find(base+0x200000).committed);
    assert(pages.size()==1 && current->user_pages==1);
    u64 physical=0;assert(unmap_page_in(current->cr3,base+0x200000,&physical)==memory_result::none);
    assert(release_user_page(physical)==memory_result::none);--current->user_pages;
    assert(!areas.erase(base+0x200000,page_size,vma::kind::image));
    assert(reserve_thread_areas(thread));
    assert(areas.find(base+0x200000).type==vma::kind::guard);
    assert(!add_user_page(current,base+0x200000,nullptr,0,0,{true,false,true}));
    assert(add_user_page(current,thread.tls_begin,nullptr,0,0,{true,false,true},vma::kind::tls,thread.tid));
    assert(add_user_page(current,thread.stack_bottom,nullptr,0,0,{true,false,true},vma::kind::stack,thread.tid));
    assert(!add_user_page(current,thread.tls_begin+page_size,nullptr,0,0,{true,false,true},vma::kind::tls,78));
    release_thread_range(thread,thread.tls_begin,thread.tls_end);
    release_thread_range(thread,thread.stack_bottom,thread.stack_top);release_thread_areas(thread);
    assert(!areas.overlaps(base,base+thread_slot_bytes));assert(pages.empty());
    assert(memory_status().free_pages==before.free_pages);
    const u64 device=0x210000000000ull;
    assert(reserve_device_vma(current,device,true,false));
    assert(!reserve_device_vma(current,device,true,true));
    assert(areas.find(device).type==vma::kind::device);
    assert(reserve_device_vma(current,device+page_size,true,false));
    release_device_vma(current,device);release_device_vma(current,device+page_size);
    assert(!areas.overlaps(device,device+2*page_size));
}
static void anonymous_and_lifecycle() {
    auto& first=vm1_probe_regions[0];auto& second=vm1_probe_regions[1];
    const auto begin=anonymous_vm::arena_begin;
    assert(first.reserve(begin,8*page_size,page_size,true)==static_cast<i64>(begin));
    assert(!first.check_pages(begin+page_size,2*page_size,2,3));
    assert(!first.areas().find(begin+page_size).committed && first.count()==1);
    assert(!first.stage_pages(begin+page_size,2*page_size,2,3));
    assert(first.areas().find(begin+page_size).committed && first.areas().find(begin+page_size).protection==3);
    assert(!first.check_pages(begin,4*page_size,3,0));
    assert(first.areas().find(begin+page_size).protection==3);
    assert(!first.stage_pages(begin,4*page_size,3,0));
    assert(!first.areas().find(begin).committed && first.areas().find(begin+page_size).committed);
    assert(first.areas().find(begin+page_size).protection==0);
    assert(!first.stage_pages(begin+page_size,2*page_size,4,0));assert(first.count()==1);
    // Anonymous operations cannot cross into a shared grant's owner record.
    assert(!first.areas().insert({begin+8*page_size,begin+9*page_size,99,vma::kind::shared,3,true}));
    assert(first.reserve(begin+9*page_size,page_size,page_size,true)>=0);
    assert(first.check_pages(begin+7*page_size,3*page_size,3,0)==vm_error_unmapped);
    assert(first.areas().find(begin+8*page_size).owner==99 &&
           first.areas().find(begin+8*page_size).protection==3);
    assert(first.unmap(begin,10*page_size)==anonymous_vm::resources);
    assert(!first.areas().erase(begin+8*page_size,page_size,vma::kind::shared,99));
    // The live commit must preserve the device changes made after the preflight.
    const u64 device=0x210000000000ull;
    assert(reserve_device_vma(current,device,true,false));
    assert(!first.check_pages(begin,page_size,2,3));
    release_device_vma(current,device);
    assert(reserve_device_vma(current,device+page_size,false,false));
    assert(!first.areas().find(begin).committed);
    assert(!first.stage_pages(begin,page_size,2,3));
    assert(!first.areas().find(device).end && first.areas().find(begin).committed);
    const auto replacement=first.areas().find(device+page_size);
    assert(replacement.owner==device+page_size && replacement.protection==1 && replacement.committed);
    release_device_vma(current,device+page_size);
    // Fork retains ownership and a subsequent child mutation is isolated.
    second=first;assert(second.bytes()==first.bytes());
    assert(!second.unmap(begin,page_size));assert(first.contains(begin,page_size));
    // Exec exchanges maps instead of clearing the constructed image's ledger.
    const auto old=first.bytes();first.swap(second);assert(second.bytes()==old);
    first.clear();assert(!first.areas().size());second.clear();
    assert(first.reserve(begin,3*page_size,page_size,true)>=0);
    for(u32 i=1;i<anonymous_vm::max_fragments;++i)
        assert(first.reserve(begin+(4+u64{i}*3)*page_size,page_size,page_size,true)>=0);
    assert(first.count()==anonymous_vm::max_fragments);
    assert(first.check_pages(begin+page_size,page_size,2,3)==anonymous_vm::resources);
    assert(first.stage_pages(begin+page_size,page_size,2,3)==anonymous_vm::resources);
    assert(!first.areas().find(begin+page_size).committed);
    assert(!first.check_pages(begin,3*page_size,2,3));
    assert(!first.areas().find(begin).committed && first.count()==anonymous_vm::max_fragments);
    assert(!first.stage_pages(begin,3*page_size,2,3));
    assert(!first.stage_pages(begin,3*page_size,4,0));
    assert(first.count()==anonymous_vm::max_fragments);
    first.clear();
}
static void holder_release() {
    const auto before=memory_status();u64 physical=0;
    assert(allocate_user_page(&physical)==memory_result::none);
    *static_cast<u64*>(physical_pointer(physical))=0x1234;
    auto& grant=ipc_v1_grants[0];grant.used=true;grant.page_count=1;grant.length=page_size;
    grant.pages[0]=physical;grant.owner_pid=11;grant.budget_mask=0x20;
    const u64 begin=anonymous_vm::arena_begin;
    for(u32 i=0;i<2;++i) {
        const auto pid=tasks[i].pid;
        ipc_v1_grant_handles[i]={true,0,1,77,pid};
        ipc_v1_grant_mappings[i]={true,0,1,1,100+i,pid,begin};
        assert(!process_areas(&tasks[i]).insert({begin,begin+page_size,100+i,vma::kind::shared,1,true}));
        assert(retain_user_page(physical)==memory_result::none);
        assert(map_page_in(tasks[i].cr3,begin,physical,{false,false,true})==memory_result::none);
        ++tasks[i].user_pages;
    }
    assert(user_page_references(physical)==3);
    detach_fail_after=1;
    assert(ipc_v1_destroy_grant(0)==static_cast<i64>(ipc_v1_error::resources));
    assert(grant.used && pages.size()==2 && user_page_references(physical)==3);
    assert(ipc_v1_grant_handles[0].used && ipc_v1_grant_handles[1].used);
    assert(tasks[0].user_pages==1 && tasks[1].user_pages==1);
    for (const auto& entry:pages) assert(entry.second.physical==physical && !entry.second.permissions.writable);
    detach_fail_after=0;
    assert(ipc_v1_release_grant(77,11)==static_cast<i64>(ipc_v1_error::resources));
    assert(pages.size()==2 && ipc_v1_grant_handles[0].used && tasks[0].user_pages==1);
    detach_fail_after=-1;
    assert(ipc_v1_release_grant(77,33)==static_cast<i64>(ipc_v1_error::invalid_handle));
    pinned=true;
    assert(ipc_v1_release_grant(77,11)==static_cast<i64>(ipc_v1_error::busy));
    assert(ipc_v1_grant_handles[0].used && pages.size()==2 && user_page_references(physical)==3);
    pinned=false;tasks[0].continuation.phase=vm_phase::preparing;
    assert(ipc_v1_release_grant(77,11)==static_cast<i64>(ipc_v1_error::state));
    tasks[0].continuation.clear();
    // The foreign holder's blocked pin and continuation are not dependencies
    // of the original owner's local release.
    current=&tasks[1];pinned=true;tasks[1].continuation.phase=vm_phase::preparing;
    assert(!ipc_v1_release_grant(77,11));
    assert(grant.used && grant.owner_pid==11 && grant.budget_mask==0x20);
    assert(!ipc_v1_grant_handles[0].used && ipc_v1_grant_handles[1].used);
    assert(user_page_references(physical)==2 && pages.size()==1 && tasks[0].user_pages==0);
    assert(*static_cast<u64*>(physical_pointer(physical))==0x1234);
    assert(ipc_v1_release_grant(77,11)==static_cast<i64>(ipc_v1_error::invalid_handle));
    pinned=false;tasks[1].continuation.clear();assert(!ipc_v1_release_grant(77,22));
    assert(!grant.used && !user_page_references(physical) && pages.empty() && !tasks[1].user_pages);
    assert(memory_status().free_pages==before.free_pages);current=&tasks[0];
}
static void unpublished_grant_cleanup() {
    const auto before=memory_status();
    auto& grant=ipc_v1_grants[0];grant={};grant.used=true;grant.page_count=2;grant.length=2*page_size;
    for(auto& page:grant.pages)page=0;
    assert(allocate_user_page(&grant.pages[0])==memory_result::none);
    assert(allocate_user_page(&grant.pages[1])==memory_result::none);
    const u64 begin=anonymous_vm::arena_begin;
    ipc_v1_grant_handles[0]={true,0,1,88,11};
    ipc_v1_grant_mappings[0]={true,0,1,3,200,11,begin,2,true};
    assert(!process_areas(&tasks[0]).insert({begin,begin+2*page_size,200,vma::kind::shared,3,true}));
    assert(retain_user_page(grant.pages[0])==memory_result::none);
    assert(map_page_in(tasks[0].cr3,begin,grant.pages[0],{true,false,true})==memory_result::none);
    tasks[0].user_pages=1;
    detach_fail_after=0;
    assert(ipc_v1_remove_grant_mapping(0)==static_cast<i64>(ipc_v1_error::resources));
    assert(ipc_v1_grant_mappings[0].cleanup_pending && tasks[0].user_pages==1);
    assert(user_page_references(grant.pages[0])==2 && pages.size()==1);
    assert(process_areas(&tasks[0]).contains(begin,2*page_size,vma::kind::shared,200));
    detach_fail_after=-1;
    for(u32 i=0;i<ipc_v1_max_grant_mappings_system;++i)ipc_v1_retry_grant_cleanup();
    assert(!ipc_v1_grant_mappings[0].used && !tasks[0].user_pages && pages.empty());
    assert(!process_areas(&tasks[0]).overlaps(begin,begin+2*page_size));
    assert(user_page_references(grant.pages[0])==1 && ipc_v1_grant_handles[0].used);
    assert(!ipc_v1_release_grant(88,11));
    assert(memory_status().free_pages==before.free_pages);
}
int main() {
    ram=static_cast<unsigned char*>(mmap(nullptr,supported_physical_address_limit(),PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0));
    assert(ram!=MAP_FAILED);setup();heap_rollback();thread_and_device_ownership();anonymous_and_lifecycle();holder_release();unpublished_grant_cleanup();
    munmap(ram,supported_physical_address_limit());
    std::puts("PASS production VMA/grant lifecycle: atomic revoke rollback, retained unpublished mapping and exact retry recovery");
}
