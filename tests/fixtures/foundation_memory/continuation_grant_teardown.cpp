// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Production allocator, page tables, VM step, grant removal and finish_task.
// Only privileged CPU access and unrelated service teardown are substituted.
#include <xos/memory.hpp>
#include <xos/thread_abi.hpp>
#include <xos/process_budget_abi.hpp>
#include <xos/ipc_v1_abi.hpp>
#include "src/kernel/core/vm_continuation.hpp"
#include "src/kernel/core/anonymous_reservations.hpp"
#include "src/kernel/core/thread_lifecycle.hpp"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <sys/mman.h>
using namespace xos;
static unsigned char* ram;
static u64 active_cr3;
namespace xos {
u64 supported_physical_address_limit() { return 32ull << 20; }
void* physical_pointer(u64 physical) { assert(physical < supported_physical_address_limit()); return ram + physical; }
u64 physical_address(const void* pointer) { return static_cast<u64>(static_cast<const unsigned char*>(pointer) - ram); }
constexpr u64 present=1, writable=2, user=4, huge=128, logical_writable=1ull<<9,
    vm_hidden=1ull<<10, cow_private=1ull<<11, no_execute=1ull<<63, address_mask=0x000ffffffffff000ull;
constexpr u64 vm_begin=0x100000000000ull, vm_end=0x200000000000ull;
u64 read_cr3() { return active_cr3; }
void invalidate(u64) {}
bool mutation_allowed(u64) { return true; } // This fixture has one hosted CPU.
bool replace_mapping(u64, u64, u64& entry, u64 replacement) { entry = replacement; return true; }
u64* table(u64 entry) { return static_cast<u64*>(physical_pointer(entry & address_mask)); }
u64 index_of(u64 address, u32 shift) { return (address >> shift) & 0x1ff; }
#include "continuation_paging.inc"
namespace format { void text(const char*) {} void decimal(u64) {} }
}
enum class task_state : u32 { free, building, fresh, ready, running, waiting, dead };
struct cpu_value { void include(const cpu_value&) {} };
#include "vm2_release_record.inc"
struct process_record {
    u64 cr3=0, pid=0, parent=0, cancel_parent=0;
    u32 user_pages=0, budget_reserved_pages=0, demand_zero_resident=0, completion_slot=0;
    i32 exit_code=0;
    task_state state=task_state::free;
    bool closing=false, remote_exit_pending=false;
    u32 scheduler_cpu=0;
    cpu_value cpu, child_cpu;
    vm_continuation continuation;
    vm2_release_transaction vm_release{};
    process_outcome deferred_outcome{};
    i64 deferred_code=0;
    u64 deferred_vector=0, deferred_address=0, deferred_instruction=0;
};
struct output_record { void reset() {} };
struct pin_record { void clear() {} };
struct thread_record {
    process_record* process=nullptr;
    thread_state state=thread_state::free;
    thread_wait_kind wait_kind=thread_wait_kind::none;
    u64 wait_target=0;
    output_record output;
    pin_record user_pin;
};
struct completion_record { bool used=false, ready=false; u64 parent=0; process_status status{}; cpu_value cpu; };
struct endpoint_record { bool used=false, session_response=false; u64 sender_pid=0; u32 handle=0; };
static process_record tasks[2];
static thread_record threads[2];
static completion_record completions[2];
static endpoint_record endpoints[1];
static constexpr u64 files_pid=999;
struct region_records {
    anonymous_vm::reservations entries[2];
    const anonymous_vm::reservations* get(u32 index) const { return index < 2 ? &entries[index] : nullptr; }
    anonymous_vm::reservations& operator[](u32 index) { return entries[index]; }
};
static region_records vm1_probe_regions;
#include "grant_vma_records.inc"
static ipc_v1_grant_record ipc_v1_grants[ipc_v1_max_grants_system];
static ipc_v1_grant_mapping_record ipc_v1_grant_mappings[ipc_v1_max_grant_mappings_system];
static u32 revoke_calls, device_revoke_calls;
static bool reaped;
struct usage_record { cpu_value* process=nullptr; void stop(u64) {} } cpu_usage;
usage_record& local_accounting() { return cpu_usage; }
bool process_on_cpu(const process_record*, bool) { return false; }
bool request_reschedule(u32) { std::abort(); }
struct input_lease_record { bool remove(u64) { return true; } } input_lease;
u64 execution_counter() { return 0; }
void wake_ipc_waiters(u32, i64, thread_wait_kind) {}
void wake_process_waiters(u64) {}
// Only the native VM owner exits here. It has no execution-domain bindings.
void domain_release(process_record* process) { assert(process == &tasks[0]); }
void device_revoke_process(u64) { ++device_revoke_calls; }
// This VM fixture does not bind an execution domain. Teardown still
// visits the hook while the process has a valid identity.
void domain_release(process_record* task) { assert(task && task->pid); }
void release_pc_speaker(process_record*) {}
void revoke_pc_speaker_controller(process_record*) {}
void quarantine_com1(process_record*) {}
void release_channels(u64) {}
void display_release(u64) {}
void mark_reap(process_record*) { reaped=true; }
static u64 pin_address;
bool pinned_range(process_record*, u64 begin, u64 end) {
    return begin <= pin_address && pin_address < end;
}
bool budget_admit(const process_record&, process_budget_vector, u64*) { return true; }
static constexpr bool process_trace_enabled = false;
[[noreturn]] void halt() { std::fputs("unexpected kernel halt\n", stderr); std::abort(); }
process_record* task_by_pid(u64 pid) { for (auto& process:tasks) if (process.pid==pid) return &process; return nullptr; }
u32 task_index(process_record* process) { return static_cast<u32>(process-tasks); }
template<class T, unsigned long N> u32 slot_index(T (&array)[N], const T* pointer) { return static_cast<u32>(pointer-array); }
void finish_task(process_record*, process_outcome, i64, u64=0, u64=0, u64=0);
i64 ipc_v1_remove_grant_mapping(u32);
bool ipc_v1_revoke_process(u64 pid) {
    ++revoke_calls;
    // The other IPC objects do not affect page tables. Keep the production
    // holder mapping removal and backing references for this regression.
    for (u32 index=0; index<ipc_v1_max_grant_mappings_system; ++index)
        if (ipc_v1_grant_mappings[index].used && ipc_v1_grant_mappings[index].holder_pid==pid)
            if (ipc_v1_remove_grant_mapping(index)) return false;
    return true;
}
#include "continuation_lifetime.inc"

static void cancelled_commit(u32 count, vm_phase cancel_phase, u32 published) {
    for (auto& process:tasks) process={};
    for (auto& region:vm1_probe_regions.entries) region.clear();
    revoke_calls=device_revoke_calls=0; reaped=false;
    const auto baseline=memory_status();
    auto& owner=tasks[0]; owner.pid=11; owner.state=task_state::running;
    assert(allocate_page(&owner.cr3)==memory_result::none); active_cr3=owner.cr3;
    constexpr u64 shared=anonymous_vm::arena_begin, anonymous=shared+page_size;
    u64 backing=0;
    assert(allocate_user_page(&backing)==memory_result::none);
    assert(retain_user_page(backing)==memory_result::none);
    assert(vm_prepare_page_in(owner.cr3,shared)==memory_result::none);
    assert(vm_install_page_in(owner.cr3,shared,backing,vm_page_protection::read)==memory_result::none);
    owner.user_pages=1;
    ipc_v1_grants[0]={}; ipc_v1_grants[0].used=true;
    ipc_v1_grants[0].page_count=1; ipc_v1_grants[0].pages[0]=backing;
    ipc_v1_grant_mappings[0]={true,0,1,1,99,owner.pid,shared};
    auto& regions=vm1_probe_regions[0];
    assert(!regions.areas().insert({shared,anonymous,99,vma::kind::shared,1,true}));
    constexpr u64 device = 0x210000000000ull;
    assert(!regions.areas().insert({device,device+page_size,device,vma::kind::device,3,true}));
    assert(regions.reserve(anonymous,u64{count}*page_size,page_size,true)==static_cast<i64>(anonymous));
    static vm2_page_transaction tx;
    tx={}; tx.owner=&owner; tx.address=anonymous; tx.end=anonymous+u64{count}*page_size;
    tx.operation=2; tx.protection=3; tx.pages=count;
    tx.fail_page=tx.fail_table=-1;
    assert(owner.continuation.begin(1,1,&tx,vm2_page_step));
    i64 result=0;
    assert(vm2_page_step(&tx,vm_phase::preparing,count,result)==vm_step::again);
    assert(!regions.areas().find(anonymous).committed);
    assert(!regions.areas().erase(device,page_size,vma::kind::device,device));
    if (cancel_phase==vm_phase::preparing) {
        assert(count>1);
        assert(vm2_page_step(&tx,vm_phase::preparing,count-1,result)==vm_step::again);
    } else {
        assert(vm2_page_step(&tx,vm_phase::preparing,count,result)==vm_step::prepared);
        owner.continuation.phase=vm_phase::publishing;
        if (published) assert(vm2_page_step(&tx,vm_phase::publishing,published,result)==vm_step::again);
    }
    assert(vm_leaf(owner.cr3,anonymous));
    const auto before_cancel=memory_status();
    finish_task(&owner,process_outcome::killed,-9);
    assert(owner.closing && owner.continuation.cancelled && !reaped && !revoke_calls && device_revoke_calls==1);
    assert(ipc_v1_grant_mappings[0].used && user_page_references(backing)==2);
    assert(vm_leaf(owner.cr3,anonymous) && memory_status().free_pages==before_cancel.free_pages);
    // Repeated termination cannot erase prepared tables or replace the first
    // cancellation outcome while the scheduler drains its bounded work.
    finish_task(&owner,process_outcome::faulted,0,14,anonymous,1);
    assert(!revoke_calls && owner.deferred_outcome==process_outcome::killed);
    bool finished=false;
    for (u32 batch=0; batch<128 && !finished; ++batch) {
        const auto step=vm2_page_step(&tx,owner.continuation.phase,7,result);
        assert(step==vm_step::again || step==vm_step::finished);
        finished=step==vm_step::finished;
    }
    assert(finished && owner.budget_reserved_pages==0);
    owner.continuation.clear();
    finish_task(&owner,owner.deferred_outcome,owner.deferred_code);
    assert(reaped && revoke_calls==1 && owner.state==task_state::dead);
    assert(!ipc_v1_grant_mappings[0].used && user_page_references(backing)==1);
    assert(!regions.areas().find(shared).end);
    const u32 committed=cancel_phase==vm_phase::publishing ? count : 0;
    assert(!regions.areas().find(device).end);
    assert(regions.areas().find(anonymous).committed == (committed != 0));
    assert(owner.user_pages==committed);
    for (u32 index=0; index<committed; ++index) {
        u64 physical=0;
        assert(vm_remove_page_in(owner.cr3,anonymous+u64{index}*page_size,&physical)==memory_result::none);
        assert(release_user_page(physical)==memory_result::none);
    }
    assert(!vm_leaf(owner.cr3,anonymous));
    assert(release_user_page(backing)==memory_result::none);
    assert(release_page(owner.cr3)==memory_result::none);
    owner.cr3=0; regions.clear(); ipc_v1_grants[0]={};
    const auto after=memory_status();
    assert(after.free_pages==baseline.free_pages && after.allocated_pages==baseline.allocated_pages);
}

static void map_release_region(process_record& owner, u32 pages) {
    owner = {};
    owner.pid = task_index(&owner) + 1;
    owner.state = task_state::running;
    assert(allocate_page(&owner.cr3) == memory_result::none);
    auto& regions = vm1_probe_regions[task_index(&owner)];
    regions.clear();
    const u64 length = u64{pages} * page_size;
    assert(regions.reserve(vm_begin, length, page_size, true) == static_cast<i64>(vm_begin));
    assert(!regions.stage_pages(vm_begin, length, static_cast<u32>(vm_operation::commit), 3));
    for (u32 index = 0; index < pages; ++index) {
        const u64 address = vm_begin + u64{index} * page_size;
        u64 physical = 0;
        assert(allocate_user_page(&physical) == memory_result::none);
        assert(vm_prepare_page_in(owner.cr3, address) == memory_result::none);
        assert(vm_install_page_in(owner.cr3, address, physical, vm_page_protection::read_write) == memory_result::none);
        ++owner.user_pages;
    }
}

static void begin_release(process_record& owner, vm_operation operation, u32 pages) {
    const u64 end = vm_begin + u64{pages} * page_size;
    owner.vm_release = {vm_begin, end, vm_begin, static_cast<u32>(operation), 0, false};
    assert(owner.continuation.begin(1, 1, &owner, vm2_release_step));
}

static void zero_page_releases() {
    constexpr u32 pages = vm_continuation_batch + 1;
    constexpr u64 length = u64{pages} * page_size;
    const auto baseline = memory_status();
    auto& first = tasks[0];
    auto& second = tasks[1];
    map_release_region(first, pages);
    map_release_region(second, pages);
    assert(vm_protect_page_in(first.cr3, vm_begin, vm_page_protection::none) == memory_result::none);
    auto& first_regions = vm1_probe_regions[0];
    assert(!first_regions.stage_pages(vm_begin, page_size, static_cast<u32>(vm_operation::protect), 0));

    u64 held[8192];
    u32 held_count = 0;
    u64 physical = 0;
    while (allocate_page(&physical) == memory_result::none) {
        assert(held_count < sizeof(held) / sizeof(held[0]));
        held[held_count++] = physical;
    }
    assert(memory_status().free_pages == 0);

    i64 result = 0;
    pin_address = vm_begin + length - page_size;
    begin_release(first, vm_operation::decommit, pages);
    assert(vm2_release_step(&first, vm_phase::preparing, vm_continuation_batch, result) == vm_step::again);
    assert(vm2_release_step(&first, vm_phase::preparing, vm_continuation_batch, result) == vm_step::failed);
    assert(result == vm_error_busy && first.user_pages == pages && memory_status().free_pages == 0);
    assert(vm2_release_step(&first, vm_phase::rolling_back, vm_continuation_batch, result) == vm_step::finished);
    first.continuation.clear();
    pin_address = 0;

    begin_release(first, vm_operation::decommit, pages);
    begin_release(second, vm_operation::unmap, pages);
    for (auto& owner : tasks)
        assert(vm2_release_step(&owner, vm_phase::preparing, vm_continuation_batch, result) == vm_step::again);
    for (auto& owner : tasks) {
        assert(vm2_release_step(&owner, vm_phase::preparing, vm_continuation_batch, result) == vm_step::prepared);
        owner.continuation.phase = vm_phase::publishing;
    }
    assert(memory_status().free_pages == 0);
    for (auto& owner : tasks)
        assert(vm2_release_step(&owner, vm_phase::publishing, vm_continuation_batch, result) == vm_step::again);
    assert(first_regions.areas().find(vm_begin).committed);
    assert(vm1_probe_regions[1].contains(vm_begin, length));
    for (auto& owner : tasks) {
        assert(vm2_release_step(&owner, vm_phase::publishing, vm_continuation_batch, result) == vm_step::finished);
        assert(!result && !owner.user_pages && !owner.budget_reserved_pages && !vm_leaf(owner.cr3, vm_begin));
        owner.continuation.clear();
    }
    assert(first_regions.contains(vm_begin, length) && !first_regions.areas().find(vm_begin).committed);
    assert(!vm1_probe_regions[1].contains(vm_begin, length));
    // Both private leaf tables and their two intermediate ancestors were empty.
    assert(memory_status().free_pages == 2 * (pages + 3));

    for (u32 index = 0; index < held_count; ++index)
        assert(release_page(held[index]) == memory_result::none);
    for (auto& owner : tasks) {
        assert(release_page(owner.cr3) == memory_result::none);
        owner = {};
    }
    const auto after = memory_status();
    assert(after.free_pages == baseline.free_pages && after.allocated_pages == baseline.allocated_pages);
}

static void cancelled_release(vm_phase cancel_phase) {
    constexpr u32 pages = 3;
    constexpr u64 length = u64{pages} * page_size;
    constexpr u64 shared = vm_begin + length;
    const bool publishing = cancel_phase == vm_phase::publishing;
    const auto baseline = memory_status();
    revoke_calls = device_revoke_calls = 0;
    reaped = false;
    auto& owner = tasks[0];
    map_release_region(owner, pages);
    auto& regions = vm1_probe_regions[0];

    u64 backing = 0;
    assert(allocate_user_page(&backing) == memory_result::none);
    assert(retain_user_page(backing) == memory_result::none);
    assert(vm_prepare_page_in(owner.cr3, shared) == memory_result::none);
    assert(vm_install_page_in(owner.cr3, shared, backing, vm_page_protection::read) == memory_result::none);
    ++owner.user_pages;
    ipc_v1_grants[0] = {};
    ipc_v1_grants[0].used = true;
    ipc_v1_grants[0].page_count = 1;
    ipc_v1_grants[0].pages[0] = backing;
    ipc_v1_grant_mappings[0] = {true, 0, 1, 1, 99, owner.pid, shared};
    assert(!regions.areas().insert({shared, shared + page_size, 99, vma::kind::shared, 1, true}));

    begin_release(owner, vm_operation::unmap, pages);
    i64 result = 0;
    if (publishing) {
        assert(vm2_release_step(&owner, vm_phase::preparing, vm_continuation_batch, result) == vm_step::prepared);
        owner.continuation.phase = vm_phase::publishing;
        assert(vm2_release_step(&owner, vm_phase::publishing, 1, result) == vm_step::again);
        // Model forced revocation of a neighboring owner after publication starts.
        ipc_v1_remove_grant_mapping(0);
        assert(!regions.areas().find(shared).end);
    } else {
        assert(vm2_release_step(&owner, vm_phase::preparing, 1, result) == vm_step::again);
    }
    const auto before_cancel = memory_status().free_pages;
    finish_task(&owner, process_outcome::killed, -9);
    assert(owner.closing && owner.continuation.cancelled && !reaped && !revoke_calls);
    assert(memory_status().free_pages == before_cancel);
    assert(vm2_release_step(&owner, owner.continuation.phase, vm_continuation_batch, result) == vm_step::finished);
    assert(!result && !owner.budget_reserved_pages);
    assert(regions.contains(vm_begin, length) == !publishing);
    owner.continuation.clear();
    finish_task(&owner, owner.deferred_outcome, owner.deferred_code);
    assert(reaped && revoke_calls == 1 && !ipc_v1_grant_mappings[0].used);
    assert(!regions.areas().find(shared).end && user_page_references(backing) == 1);
    if (publishing) {
        assert(!owner.user_pages);
    } else {
        assert(owner.user_pages == pages);
        for (u32 index = 0; index < pages; ++index) {
            u64 physical = 0;
            assert(vm_remove_page_in(owner.cr3, vm_begin + u64{index} * page_size, &physical) == memory_result::none);
            assert(release_user_page(physical) == memory_result::none);
        }
    }
    assert(release_user_page(backing) == memory_result::none);
    assert(release_page(owner.cr3) == memory_result::none);
    owner = {};
    regions.clear();
    ipc_v1_grants[0] = {};
    const auto after = memory_status();
    assert(after.free_pages == baseline.free_pages && after.allocated_pages == baseline.allocated_pages);
}

int main() {
    ram=static_cast<unsigned char*>(mmap(nullptr,32ull<<20,PROT_READ|PROT_WRITE,
                                      MAP_PRIVATE|MAP_ANONYMOUS,-1,0));
    assert(ram!=MAP_FAILED);
    boot_info info{}; info.reserved_low_end=0x100000; info.kernel_start=0x100000;
    info.kernel_end=0x180000; info.region_count=1;
    const memory_region region{0,32ull<<20,memory_kind::usable,1}; memory_init(info,&region);
    u64 space=0;
    assert(allocate_page(&space)==memory_result::none);
    const auto free_before=memory_status().free_pages;
    u32 free_at_failure=0;
    memory_self_test_fail_after(2);
    assert(vm_prepare_page_in(space,vm_begin,&free_at_failure)==memory_result::out_of_memory);
    memory_self_test_fail_after(-1);
    assert(free_at_failure==free_before-2 && memory_status().free_pages==free_before);
    assert(release_page(space)==memory_result::none);
    cancelled_commit(1,vm_phase::publishing,0);
    cancelled_commit(65,vm_phase::publishing,32);
    cancelled_commit(65,vm_phase::preparing,0);
    zero_page_releases();
    cancelled_release(vm_phase::preparing);
    cancelled_release(vm_phase::publishing);
    assert(munmap(ram,32ull<<20)==0);
    std::puts("PASS: real page tables survive grant teardown during prepare/publish cancellation; all pages recovered");
    std::puts("PASS: page-table failure reports free pages before pruning temporary tables");
    std::puts("PASS: interleaved zero-page releases, pin rejection and release cancellation");
}
