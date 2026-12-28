// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <sys/mman.h>
#include "fixed_mapping_host.hpp"
#include <unistd.h>
#include <xos/memory.hpp>
#include <xos/audio_abi.hpp>
#include <xos/device_abi.hpp>
#include <xos/display_abi.hpp>
#include <xos/ipc_v1_abi.hpp>
#include <xos/process_budget_abi.hpp>
#include <xos/syscall.hpp>
#include <xos/format.hpp>
#include <xos/platform.hpp>
#include "core/object_table.hpp"
#include "core/thread_lifecycle.hpp"
#include "core/stream_lease.hpp"
#include "core/vm_pin.hpp"
#include "core/vm_continuation.hpp"
#include "core/user_copyout.hpp"
#include "core/anonymous_reservations.hpp"
#include "core/cpu_accounting.hpp"
#include "core/scheduler_core.hpp"
#include "core/tlb_rendezvous.hpp"
#include "core/device_grants.hpp"
#include "arch/x86_64/cow1_probe.hpp"
#include "arch/x86_64/frame.hpp"

xos::u64 host_active_cr3;
// The host fixture constructs its own root page tables, so paging_init's ELF
// linker boundary is only a link port and is never read by this test.
extern "C" {
xos::u8 kernel_start[1];
#if defined(__APPLE__)
xos::u8 data_start[1];
#endif
}
namespace {
using namespace xos;
constexpr u64 physical_base = 0x10000000, physical_bytes = 32 * 1024 * 1024;
constexpr u64 user_address = 0x40000000;
constexpr u64 extended_address = 0x220000400000ull;
constexpr u64 lazy_base = vm_arena_begin + (u64{1} << 21);
int physical_fd;
u32 console_reads, wakeups;
}

void host_invalidate(xos::u64 address) {
    using namespace xos;
    if ((address < user_address || address >= user_address + 2 * page_size) &&
        (address < lazy_base || address >= lazy_base + 2 * page_size) &&
        address != extended_address) { return; }
    u64 physical;
    page_permissions permissions{};
    if (query_page_in(host_active_cr3, address, &physical, &permissions) != memory_result::none) { return; }
    const int access = PROT_READ | (permissions.writable ? PROT_WRITE : 0);
    assert(mmap(reinterpret_cast<void*>(address), page_size, access, MAP_SHARED | MAP_FIXED,
                physical_fd, static_cast<off_t>(physical - physical_base)) == reinterpret_cast<void*>(address));
}

namespace xos::platform {
bool debug_write(const char*) { return true; }
bool debug_serial_attached() { return true; }
int debug_read() { ++console_reads; return 'x'; }
}
namespace xos::clock {
u64 monotonic_ns() { return 0; }
}
namespace xos::arch {
[[noreturn]] void halt() { std::abort(); }
u32 current_cpu_id() { return 0; }
u32 online_cpu_count() { return 1; }
bool synchronize_tlb(tlb::ticket, u64, u64) { return true; }
namespace {
#include "kernel_copyout_records.inc"
process_record owner;
thread_record caller;
// The full dynamic table is covered by task_capacity_host. Here two rows make
// tasklist cross a COW page boundary while using the real output transaction.
process_record tasks[2];
thread_record threads[1];
process_record* current = &owner;
thread_record* current_thread = &caller;
process_record*& active_process() { return current; }
thread_record*& active_thread() { return current_thread; }
anonymous_vm::reservations vm_regions;
vma::map& owner_areas = vm_regions.areas();
vma::map& process_areas(process_record* process) { assert(process == &owner); return owner_areas; }
// The two synthetic tasklist rows are separate from the fixture's live owner.
u32 slot_index(process_record (&)[2], const process_record* process) {
    assert(process == &owner);
    return 0;
}
struct live_region_table {
    const anonymous_vm::reservations* get(u32 slot) const { return slot == 0 ? &vm_regions : nullptr; }
} vm1_probe_regions;
u32 allowed_pages = process_max_pages;
bool budget_admit(const process_record& process, process_budget_vector addition) {
    assert(&process == &owner);
    return u64{process.user_pages} + process.budget_reserved_pages + addition.pages <= allowed_pages;
}
endpoint_record endpoints[1];
struct pipe_fixture_table {
    pipe_object slots[process_max_pipes];
    pipe_object* get(u32 index) { return index < process_max_pipes ? &slots[index] : nullptr; }
    pipe_object& operator[](u32 index) { return slots[index]; }
} pipes;
stream_lease input_lease;
constexpr u32 display_request_handle = 99;
bool display_delivered, display_presented;
bool display_endpoint(u64) { return false; }
const process_record* task_by_pid(u64) { return nullptr; }
void wake_channel_waiters(u32, bool, bool, i64) { ++wakeups; }
void wake_ipc_waiters(u32, i64, thread_wait_kind) { ++wakeups; }
void wake_pipe_waiters(u32, bool, bool) { ++wakeups; }
i64 (*operation)();
device_grants::store device_store;
device_grants::backend device_backend{};
bool device_grant_allowed(void*, u64 issuer, u64 target) { return issuer == 2 && target == 1; }
i64 device_description(void*, u64, u64, device_grants::description& out) {
    out = {}; out.bars[0] = {0xe0000000, 16384}; return 0;
}
i64 device_bootstrap_claim(device_output&) { std::abort(); }
void* schedule(interrupt_frame*) { std::abort(); }
void* device_authorize_syscall(interrupt_frame*);
void* dispatch_syscall(interrupt_frame* frame) {
    if (frame->result == sys_device) return device_authorize_syscall(frame);
    frame->result = static_cast<u64>(operation()); return frame;
}
#include "kernel_copyout_implementation.inc"

i64 invoke(u64 number, i64 (*body)(), u64 first = 0) {
    operation = body;
    interrupt_frame frame{};
    frame.result = number;
    frame.first = first;
    assert(syscall_entry(&frame) == &frame);
    return static_cast<i64>(frame.result);
}
}
}

int main() {
    using namespace xos;
    using namespace xos::arch;
#if defined(__APPLE__)
    auto* backing = std::tmpfile();
    assert(backing);
    physical_fd = dup(fileno(backing));
    assert(!std::fclose(backing));
#else
    physical_fd = memfd_create("xos_copyout", MFD_CLOEXEC);
#endif
    assert(physical_fd >= 0 && ftruncate(physical_fd, physical_bytes) == 0);
    assert(mmap(reinterpret_cast<void*>(physical_base), physical_bytes, PROT_READ | PROT_WRITE,
                MAP_SHARED | host_no_replace, physical_fd, 0) == reinterpret_cast<void*>(physical_base));
    assert(mmap(reinterpret_cast<void*>(user_address), 2 * page_size, PROT_NONE,
                MAP_PRIVATE | MAP_ANONYMOUS | host_no_replace, -1, 0) == reinterpret_cast<void*>(user_address));
    assert(mmap(reinterpret_cast<void*>(lazy_base), 2 * page_size, PROT_NONE,
                MAP_PRIVATE | MAP_ANONYMOUS | host_no_replace, -1, 0) == reinterpret_cast<void*>(lazy_base));
    assert(mmap(reinterpret_cast<void*>(extended_address), page_size, PROT_NONE,
                MAP_PRIVATE | MAP_ANONYMOUS | host_no_replace, -1, 0) == reinterpret_cast<void*>(extended_address));
    boot_info info{};
    info.reserved_low_end = physical_base;
    info.region_count = 1;
    memory_region region{physical_base, physical_bytes, memory_kind::usable, 0};
    memory_init(info, &region);
    u64 pdpt, pd;
    assert(allocate_page(&host_active_cr3) == memory_result::none);
    assert(allocate_page(&pdpt) == memory_result::none && allocate_page(&pd) == memory_result::none);
    reinterpret_cast<u64*>(host_active_cr3)[0] = pdpt | 3;
    reinterpret_cast<u64*>(pdpt)[0] = pd | 3;
    const u64 bootstrap = host_active_cr3;
    const u32 baseline = memory_status().allocated_pages;

    device_backend.authorized = device_grant_allowed;
    device_backend.inspect = device_description;
    for (u32 i = 0; i < 2; ++i) {
        tasks[i].state = task_state::building;
        tasks[i].pid = i + 1;
        tasks[i].name[0] = static_cast<char>('a' + i);
    }
    constexpr char expected_list[] = "pid=1 name=a state=B ticks=0\npid=2 name=b state=B ticks=0\n";
    constexpr u64 list_address = user_address + page_size - 16;
    for (u32 scenario = 0; scenario < 10; ++scenario) {
        owner = {};
        caller = {};
        owner.pid = 1;
        owner.cr3 = create_address_space();
        const u64 child = create_address_space();
        assert(owner.cr3 && child);
        caller.process = &owner;
        caller.state = thread_state::running;
        u64 originals[2]{};
        for (u32 i = 0; i < 2; ++i) {
            assert(allocate_user_page(&originals[i]) == memory_result::none);
            auto* bytes = reinterpret_cast<u8*>(originals[i]);
            for (u32 j = 0; j < page_size; ++j) { bytes[j] = 0x77; }
            assert(map_page_in(owner.cr3, user_address + i * page_size, originals[i],
                              {!((scenario == 2 || scenario == 7 || scenario == 9) && i == 1), false, true}) == memory_result::none);
            assert(cow1_stage_page(owner.cr3, child, user_address + i * page_size, nullptr) == memory_result::none);
            assert(cow1_publish_page(owner.cr3, child, user_address + i * page_size) == memory_result::none);
        }
        device_output grant{};
        constexpr u64 device_request_address = user_address + 256;
        constexpr u64 device_output_address = user_address + page_size - 24;
        if (scenario == 5) {
            assert(device_store.grant(device_backend, 2, {1, 10, device_right_query, 0}, grant) == 0);
            *reinterpret_cast<device_resource_input*>(originals[0] + 128) = {};
            device_request request{};
            request.version = 1; request.size = sizeof(request); request.operation = device_operation::query;
            request.object_token = grant.token; request.input_address = user_address + 128;
            request.input_length = sizeof(device_resource_input);
            request.output_address = device_output_address; request.output_length = sizeof(device_output);
            *reinterpret_cast<device_request*>(originals[0] + 256) = request;
        }
        u8 expected_originals[2][page_size];
        for (u32 i = 0; i < 2; ++i) {
            const auto* bytes = reinterpret_cast<const u8*>(originals[i]);
            for (u32 j = 0; j < page_size; ++j) expected_originals[i][j] = bytes[j];
        }
        host_active_cr3 = owner.cr3;
        host_invalidate(user_address);
        host_invalidate(user_address + page_size);
        pipes[0] = {};
        pipes[0].used = true;
        pipes[0].length = 32;
        pipes[0].writer_references = 1;
        for (u32 i = 0; i < 32; ++i) { pipes[0].data[i] = static_cast<u8>(i); }
        owner.stdio_mask = 1;
        owner.stdio[0] = {true, scenario == 3, false, 0};
        const u32 before = memory_status().allocated_pages;
        if (scenario == 0 || scenario == 1) {
            memory_self_test_fail_after(1);
            assert(invoke(sys_read, []() { return stdio_read(current, 0, user_address + page_size - 16, 32, false); }) == process_error_resources);
            memory_self_test_fail_after(-1);
            assert(memory_status().allocated_pages == before && pipes[0].length == 32 && pipes[0].head == 0);
            assert(user_page_references(originals[0]) == 2 && user_page_references(originals[1]) == 2);
            if (scenario == 0) {
                assert(invoke(sys_read, []() { return stdio_read(current, 0, user_address + page_size - 16, 32, false); }) == 32);
                assert(pipes[0].length == 0);
            } else {
                endpoints[0] = {};
                endpoints[0].used = endpoints[0].pending = true;
                endpoints[0].handle = owner.recv_handle = 1;
                endpoints[0].receiver_pid = 1;
                endpoints[0].length = 32;
                for (u32 i = 0; i < 32; ++i) { endpoints[0].data[i] = static_cast<u8>(i); }
                memory_self_test_fail_after(1);
                assert(invoke(sys_recv, []() { return ipc_recv(1, user_address + page_size - 16, 32); }) == sys_error_full);
                memory_self_test_fail_after(-1);
                assert(endpoints[0].pending && endpoints[0].length == 32 && memory_status().allocated_pages == before);
                assert(invoke(sys_recv, []() { return ipc_recv(1, user_address + page_size - 16, 32); }) == 32);
                assert(!endpoints[0].pending);
            }
            const auto* output = reinterpret_cast<const u8*>(user_address + page_size - 16);
            for (u32 i = 0; i < 32; ++i) { assert(output[i] == i); }
        } else if (scenario == 2) {
            assert(invoke(sys_read, []() { return stdio_read(current, 0, user_address + page_size - 16, 32, false); }) == process_error_invalid);
            assert(pipes[0].length == 32 && memory_status().allocated_pages == before);
        } else if (scenario == 3) {
            memory_self_test_fail_after(0);
            assert(invoke(sys_read, []() { return stdio_read(current, 0, user_address, 1, false); }) == process_error_resources);
            memory_self_test_fail_after(-1);
            assert(console_reads == 0 && memory_status().allocated_pages == before);
        } else if (scenario == 4) {
            memory_self_test_fail_after(0);
            assert(invoke(sys_random_bytes, []() { return random_bytes(user_address, 32); }) == random_error_io);
            memory_self_test_fail_after(-1);
            assert(memory_status().allocated_pages == before);
        } else if (scenario == 5) {
            memory_self_test_fail_after(1);
            assert(invoke(sys_device, nullptr, device_request_address) == device_resources);
            memory_self_test_fail_after(-1);
            assert(memory_status().allocated_pages == before && !caller.ipc_v1_pins[0].active());
            assert(user_page_references(originals[0]) == 2 && user_page_references(originals[1]) == 2);
            assert(invoke(sys_device, nullptr, device_request_address) == 0);
            const auto& output = *reinterpret_cast<const device_output*>(device_output_address);
            assert(output.token == grant.token && output.length == 16384 && output.address == 0);
            assert(output.attributes == (device_attribute_mmio | device_attribute_uncached));
            assert(!caller.ipc_v1_pins[0].active());
        } else if (scenario == 6) {
            assert(invoke(sys_tasklist, []() { return tasklist_output(list_address, sizeof(expected_list) - 2); })
                   == sys_error_invalid_argument);
            assert(memory_status().allocated_pages == before);
            memory_self_test_fail_after(1);
            assert(invoke(sys_tasklist, []() { return tasklist_output(list_address, 128); }) == sys_error_full);
            memory_self_test_fail_after(-1);
            assert(memory_status().allocated_pages == before);
            assert(user_page_references(originals[0]) == 2 && user_page_references(originals[1]) == 2);
            assert(invoke(sys_tasklist, []() { return tasklist_output(list_address, 128); }) == sizeof(expected_list) - 1);
            const auto* output = reinterpret_cast<const char*>(list_address);
            for (u32 i = 0; i < sizeof(expected_list) - 1; ++i) assert(output[i] == expected_list[i]);
        } else if (scenario == 7) {
            assert(invoke(sys_tasklist, []() { return tasklist_output(list_address, 128); }) == sys_error_invalid_argument);
            assert(memory_status().allocated_pages == before);
            assert(user_page_references(originals[0]) == 2 && user_page_references(originals[1]) == 2);
        } else {
            constexpr u64 output_address = user_address + page_size - 64;
            vm_regions.clear();
            assert(vm_regions.reserve(vm_arena_begin, 3 * page_size, page_size, true) > 0);
            assert(vm_regions.stage_pages(vm_arena_begin + page_size, page_size, 2, 3) == 0);
            assert(vm_regions.stage_pages(vm_arena_begin + page_size, page_size, 3, 0) == 0);
            auto query = []() -> i64 {
                const vm_request request{1, sizeof(vm_request), 6, 0, output_address,
                                         sizeof(vm_capacity_info), 0, 0, 0, 0, 0};
                return query_vm_capacity(request, vm_regions, false, owner.demand_zero_resident);
            };
            if (scenario == 8) {
                memory_self_test_fail_after(1);
                assert(invoke(sys_vm, query) == vm_error_resources);
                memory_self_test_fail_after(-1);
                assert(memory_status().allocated_pages == before);
                assert(user_page_references(originals[0]) == 2 && user_page_references(originals[1]) == 2);
                for (u32 i = 0; i < sizeof(vm_capacity_info); ++i)
                    assert(reinterpret_cast<const u8*>(output_address)[i] == 0x77);
                assert(invoke(sys_vm, query) == 0);
                const auto& output = *reinterpret_cast<const vm_capacity_info*>(output_address);
                assert(output.version == 1 && output.size == sizeof(output));
                assert(output.anonymous_limit == vma::anonymous_limit && output.other_limit == vma::other_limit);
                assert(output.anonymous_used == 3 && output.anonymous_reserved_bytes == 3 * page_size);
                assert(output.anonymous_committed_bytes == page_size && output.other_used == 0);
                assert(output.map_storage_bytes == sizeof(vma::map) && !output.reserved);
            } else {
                assert(invoke(sys_vm, query) == vm_error_address);
                assert(memory_status().allocated_pages == before);
                assert(user_page_references(originals[0]) == 2 && user_page_references(originals[1]) == 2);
            }
        }
        for (u32 i = 0; i < 2; ++i) {
            const auto* bytes = reinterpret_cast<const u8*>(originals[i]);
            for (u32 j = 0; j < page_size; ++j) { assert(bytes[j] == expected_originals[i][j]); }
        }
        host_active_cr3 = bootstrap;
        destroy_address_space(owner.cr3);
        destroy_address_space(child);
        assert(user_pages_status().unique_pages == 0 && memory_status().allocated_pages == baseline);
    }
    owner = {}; caller = {}; vm_regions.clear();
    owner.pid = 1; owner.cr3 = create_address_space();
    caller.process = &owner; caller.state = thread_state::running;
    assert(owner.cr3);
    host_active_cr3 = owner.cr3;
    assert(vm_regions.reserve(lazy_base, 2 * page_size, page_size, true) == static_cast<i64>(lazy_base));
    assert(vm_regions.enable_demand_zero(lazy_base, 2 * page_size, 3) == 0);
    constexpr u64 lazy_buffer = lazy_base + page_size - 16;
    const u32 before_lazy = memory_status().allocated_pages;
    pipes[0] = {};
    pipes[0].used = true;
    pipes[0].reader_references = pipes[0].writer_references = 1;
    assert(invoke(sys_pipe_write, []() { return pipe_write_to(0, lazy_buffer, 32); }) == 32);
    for (u32 i = 0; i < 32; ++i) assert(pipes[0].data[i] == 0);
    assert(!owner.user_pages && !owner.demand_zero_resident && pipes[0].length == 32);
    assert(memory_status().allocated_pages == before_lazy && !vm_empty_user_leaf_in(owner.cr3, lazy_base, true));
    for (u32 i = 0; i < 32; ++i) pipes[0].data[i] = static_cast<u8>(i + 1);

    const auto read_lazy = []() { return pipe_read_from(0, lazy_buffer, 32); };
    allowed_pages = 1;
    assert(invoke(sys_read, read_lazy) == process_error_resources);
    assert(!owner.user_pages && !owner.budget_reserved_pages && !owner.demand_zero_resident);
    assert(pipes[0].length == 32 && pipes[0].head == 0 && memory_status().allocated_pages == before_lazy);
    allowed_pages = process_max_pages;
    // Let the first page and its three tables stage before failing the second.
    memory_self_test_fail_after(4);
    assert(invoke(sys_read, read_lazy) == process_error_resources);
    memory_self_test_fail_after(-1);
    assert(!owner.user_pages && !owner.budget_reserved_pages && !owner.demand_zero_resident);
    assert(pipes[0].length == 32 && pipes[0].head == 0 && memory_status().allocated_pages == before_lazy);
    assert(!vm_empty_user_leaf_in(owner.cr3, lazy_base, true));

    assert(invoke(sys_read, read_lazy) == 32 && !pipes[0].length);
    assert(owner.user_pages == 2 && owner.demand_zero_resident == 2 && !owner.budget_reserved_pages);
    const auto* bytes = reinterpret_cast<const u8*>(lazy_buffer);
    for (u32 i = 0; i < 32; ++i) assert(bytes[i] == i + 1);
    constexpr u64 lazy_capacity = lazy_base + 128;
    assert(invoke(sys_vm, []() {
        const vm_request request{1, sizeof(vm_request), static_cast<u32>(vm_operation::capacity),
                                 0, lazy_capacity, sizeof(vm_capacity_info), 0, 0, 0, 0, 0};
        return query_vm_capacity(request, vm_regions, false, owner.demand_zero_resident);
    }) == 0);
    const auto& resident_capacity = *reinterpret_cast<const vm_capacity_info*>(lazy_capacity);
    assert(resident_capacity.anonymous_used == 1 && resident_capacity.anonymous_reserved_bytes == 2 * page_size &&
           resident_capacity.anonymous_committed_bytes == 2 * page_size);
    host_active_cr3 = bootstrap;
    destroy_address_space(owner.cr3);
    assert(user_pages_status().unique_pages == 0 && memory_status().allocated_pages == baseline);

    owner = {}; caller = {}; vm_regions.clear();
    owner.pid = 1; owner.cr3 = create_address_space();
    caller.process = &owner; caller.state = thread_state::running;
    assert(owner.cr3);
    u64 extended_page;
    assert(allocate_user_page(&extended_page) == memory_result::none);
    assert(map_page_in(owner.cr3, extended_address, extended_page, {true, false, true}) == memory_result::none);
    host_active_cr3 = owner.cr3; host_invalidate(extended_address);
    assert(!user_range_ok(extended_address, 16, false));
    owner.threads_enabled = true; owner.thread_limit = 32;
    assert(!user_range_ok(extended_address, 16, false));
    owner.thread_limit = 128; owner.thread_arena_base = thread_extended_arena_begin;
    assert(user_range_ok(extended_address, 16, false));
    assert(!user_range_ok(extended_address + page_size, 16, false));
    assert(!user_range_ok(extended_address + page_size - 8, 16, false));
    assert(!user_range_ok(thread_extended_arena_end - 8, 16, false));
    assert(!user_range_ok(extended_address, ~u64{0}, false));
    assert(invoke(sys_read, []() {
        if (!user_range_ok(extended_address, 16, true)) return i64{-1};
        const u64 values[2] = {0x123456789abcdef0ull, 0xfedcba9876543210ull};
        copy_to_user(extended_address, values, sizeof(values)); return i64{0};
    }) == 0);
    assert(reinterpret_cast<const u64*>(extended_address)[0] == 0x123456789abcdef0ull &&
           reinterpret_cast<const u64*>(extended_address)[1] == 0xfedcba9876543210ull);
    assert(invoke(sys_read, []() {
        return user_range_ok(extended_address + page_size - 8, 16, true) ? i64{-1} : i64{0};
    }) == 0);

    // Exercise the production thread teardown against real, shared upper
    // tables. A COW child retains the TLS frame after this owner's unmap.
    constexpr u64 stack_top = extended_address + thread_slot_bytes;
    constexpr u64 stack_bottom = stack_top - thread_stack_min;
    constexpr u64 sibling_address = extended_address + thread_slot_bytes;
    constexpr u64 anonymous_address = 0x100000000000ull;
    thread_record retiring{}, sibling{};
    retiring.process = &owner; retiring.tid = 44;
    retiring.tls_begin = extended_address; retiring.tls_end = extended_address + page_size;
    retiring.stack_bottom = stack_bottom; retiring.stack_top = stack_top;
    sibling.process = &owner; sibling.tid = 45;
    sibling.tls_begin = sibling_address; sibling.tls_end = sibling_address + page_size;
    assert(!owner_areas.insert({retiring.tls_begin, retiring.tls_end, retiring.tid, vma::kind::tls, 3, true}));
    assert(!owner_areas.insert({retiring.tls_end, retiring.stack_bottom, retiring.tid, vma::kind::guard}));
    assert(!owner_areas.insert({retiring.stack_bottom, retiring.stack_top, retiring.tid, vma::kind::stack, 3, true}));
    for (u64 address = stack_bottom; address < stack_top; address += page_size) {
        u64 physical;
        assert(allocate_user_page(&physical) == memory_result::none);
        assert(map_page_in(owner.cr3, address, physical, {true, false, true}) == memory_result::none);
    }
    const u64 neighbors[] = {sibling_address, user_address, anonymous_address};
    const vma::kind kinds[] = {vma::kind::tls, vma::kind::image, vma::kind::anonymous};
    u64 neighbor_pages[3]{};
    for (u32 index = 0; index < 3; ++index) {
        assert(allocate_user_page(&neighbor_pages[index]) == memory_result::none);
        assert(map_page_in(owner.cr3, neighbors[index], neighbor_pages[index], {true, false, true}) == memory_result::none);
        assert(!owner_areas.insert({neighbors[index], neighbors[index] + page_size,
            index == 0 ? sibling.tid : 0, kinds[index], 3, true}));
    }
    assert(!owner_areas.insert({sibling.tls_end, sibling.tls_end + page_size, sibling.tid, vma::kind::guard}));
    owner.user_pages = thread_stack_min / page_size + 4;
    const u64 retained_child = create_address_space();
    assert(retained_child && cow1_stage_page(owner.cr3, retained_child, extended_address, nullptr) == memory_result::none &&
           cow1_publish_page(owner.cr3, retained_child, extended_address) == memory_result::none);
    assert(user_page_references(extended_page) == 2);
    const u32 before_reclaim = memory_status().allocated_pages;
    release_thread_range(retiring, retiring.stack_bottom, retiring.stack_top);
    release_thread_range(retiring, retiring.tls_begin, retiring.tls_end);
    assert(memory_status().allocated_pages + thread_stack_min / page_size + 2 == before_reclaim);
    assert(owner.user_pages == 3 && user_page_references(extended_page) == 1);
    u64 kept_page; page_permissions kept_permissions{};
    assert(query_page_in(retained_child, extended_address, &kept_page, &kept_permissions) == memory_result::none &&
           kept_page == extended_page && !kept_permissions.writable);
    assert(reinterpret_cast<const u64*>(extended_page)[0] == 0x123456789abcdef0ull);
    assert(owner_areas.find(retiring.tls_end).type == vma::kind::guard &&
           owner_areas.find(retiring.tls_end).owner == retiring.tid);
    for (u32 index = 0; index < 3; ++index) {
        assert(query_page_in(owner.cr3, neighbors[index], &kept_page, &kept_permissions) == memory_result::none &&
               kept_page == neighbor_pages[index] && kept_permissions.user && kept_permissions.writable);
        assert(owner_areas.find(neighbors[index]).committed && owner_areas.find(neighbors[index]).type == kinds[index]);
    }
    release_thread_areas(retiring);
    assert(!owner_areas.find(retiring.tls_end).end &&
           owner_areas.find(sibling.tls_end).type == vma::kind::guard);
    const u32 before_last_worker = memory_status().allocated_pages;
    release_thread_range(sibling, sibling.tls_begin, sibling.tls_end);
    // Last high-arena user frame + PT + PD + PDPT, with image/anon roots intact.
    assert(memory_status().allocated_pages + 4 == before_last_worker && owner.user_pages == 2);
    release_thread_areas(sibling);
    for (u32 index = 1; index < 3; ++index)
        assert(query_page_in(owner.cr3, neighbors[index], &kept_page, &kept_permissions) == memory_result::none &&
               kept_page == neighbor_pages[index]);
    host_active_cr3 = bootstrap;
    destroy_address_space(owner.cr3);
    destroy_address_space(retained_child);
    assert(user_pages_status().unique_pages == 0 && memory_status().allocated_pages == baseline);
    assert(munmap(reinterpret_cast<void*>(lazy_base), 2 * page_size) == 0);
    assert(munmap(reinterpret_cast<void*>(extended_address), page_size) == 0);
    assert(munmap(reinterpret_cast<void*>(user_address), 2 * page_size) == 0);
    assert(munmap(reinterpret_cast<void*>(physical_base), physical_bytes) == 0);
    assert(close(physical_fd) == 0);
    std::puts("PASS real pipe/stdio/recv/random/device/tasklist/VM-capacity copyout: cross-page OOM, read-only tail, queue/input preservation, errno, device pin release, complete preflight, hidden commitment, parent-child isolation and cleanup");
    std::puts("PASS demand-zero pipe copyin/copyout, quota and PMM rollback, queue preservation and resident capacity");
    std::puts("PASS extended worker arena real PTE copyin/copyout, explicit profile gate, unmapped guard, range overflow and exact page reclaim");
    std::puts("PASS production thread teardown prunes empty PT/PD/PDPT, preserves live sibling/image/anon mappings, COW references and guard ledgers");
}
