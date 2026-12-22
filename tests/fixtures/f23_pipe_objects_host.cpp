// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <cassert>
#include <cstdlib>
#include <cstring>
#include <cstdio>
#include <xos/process_abi.hpp>
#include <xos/syscall.hpp>
#include "core/object_table.hpp"

namespace {
unsigned allocated_pages = 0, wakes = 0;
bool fail_next_allocation = false, allow_budget = true;
}
namespace xos {
void* physical_pointer(u64 physical) { return reinterpret_cast<void*>(physical); }
u64 physical_address(const void* pointer) { return reinterpret_cast<u64>(pointer); }
memory_result allocate_kernel_pages(u32 count, u64* physical) {
    if (fail_next_allocation) { fail_next_allocation = false; return memory_result::out_of_memory; }
    void* storage = std::aligned_alloc(page_size, count * page_size);
    if (!storage) return memory_result::out_of_memory;
    std::memset(storage, 0, count * page_size);
    *physical = reinterpret_cast<u64>(storage);
    allocated_pages += count;
    return memory_result::none;
}
memory_result release_kernel_pages(u64 physical, u32 count) {
    assert(allocated_pages >= count);
    allocated_pages -= count;
    std::free(reinterpret_cast<void*>(physical));
    return memory_result::none;
}
}
namespace {
using namespace xos;
#include "pipe_records.inc"
struct process_record {
    u64 pid, budget_mask, parent;
    task_state state;
    bool replacement_pending, fork_pending;
    u32 stdio_mask;
    stdio_route stdio[3];
    u32 pipe_reference_count;
    pipe_reference pipe_references[process_max_pipe_refs];
};
object_table<pipe_object, process_max_pipes> pipes;
process_record processes[9]{};
process_record* current = &processes[0];
process_record*& active_process() { return current; }
u64 next_pipe_token = process_pipe_token_min;
struct budget_addition { u32 a, b, c, d, e, f; };
bool budget_admit(const process_record&, budget_addition) { return allow_budget; }
bool user_range_ok(u64 address, u64 size, bool) {
    return address && (size == sizeof(pipe_handles) || size == sizeof(process_pipe_transfer));
}
void copy_to_user(u64 destination, const void* source, u64 length) {
    std::memcpy(reinterpret_cast<void*>(destination), source, length);
}
void copy_from_user(void* destination, u64 source, u64 length) {
    std::memcpy(destination, reinterpret_cast<void*>(source), length);
}
void commit_user_output() {}
process_record* owned_process(u64 pid) {
    for (auto& process : processes)
        if (process.pid == pid && process.parent == current->pid) return &process;
    return nullptr;
}
struct {
    bool contains(u64) const { return false; }
    bool remove(u64) { return false; }
} input_lease;
void wake_pipe_waiters(u32, bool, bool) { ++wakes; }
#include "pipe_implementation.inc"
i64 create(pipe_handles& handles) {
    i64 result = process_error_invalid;
    u64 first = reinterpret_cast<u64>(&handles);
    switch (sys_pipe_create) {
#include "pipe_create.inc"
    }
    return result;
}
i64 set_stdio(u64 first, u64 second, u64 third) {
    i64 result = process_error_invalid;
    switch (sys_process_stdio) {
#include "pipe_stdio.inc"
    }
    return result;
}
void close(u32 token) {
    auto* reference = pipe_reference_for(current, token);
    assert(reference);
    pipe_release(reference->pipe_index, reference->writable);
    *reference = {};
    --current->pipe_reference_count;
}
void expect_rejected() {
    pipe_handles output{0x11223344, 0x55667788};
    const auto old_token = next_pipe_token;
    const auto old_pages = allocated_pages;
    assert(create(output) == process_error_resources);
    assert(output.read_token == 0x11223344 && output.write_token == 0x55667788);
    assert(next_pipe_token == old_token && allocated_pages == old_pages);
}

void check_stdio_replacement() {
    auto& parent = processes[0];
    auto& child = processes[1];
    current = &parent;
    pipe_handles initial{}, next{};
    assert(create(initial) == 0 && create(next) == 0);
    const auto initial_index = pipe_reference_for(current, initial.write_token)->pipe_index;
    const auto next_index = pipe_reference_for(current, next.write_token)->pipe_index;
    assert(stdio_route_copy(&parent, parent.stdio[1], {true, false, true, next_index}));
    parent.stdio_mask = 1u << 1;

    child.parent = parent.pid;
    child.state = task_state::building;
    current = &child;
    pipe_handles private_pipes[7]{};
    for (auto& pair : private_pipes) assert(create(pair) == 0);
    current = &parent;
    assert(set_stdio(child.pid, 1, initial.write_token) == 0);
    assert(set_stdio(child.pid, 2, next.write_token) == 0);
    assert(child.pipe_reference_count == process_max_pipe_refs);

    assert(set_stdio(child.pid, 0, next.read_token) == process_error_resources);
    assert(set_stdio(child.pid, 1, next.read_token) == process_error_denied);
    assert(!child.stdio[0].valid && child.stdio[1].pipe_index == initial_index);
    assert(child.pipe_reference_count == process_max_pipe_refs);

    close(initial.read_token);
    close(initial.write_token);
    assert(pipes.get(initial_index) && pipes[initial_index].references == 1);
    const auto old_pages = allocated_pages;
    const auto old_refs = pipes[next_index].references;
    assert(set_stdio(child.pid, 1, next.write_token) == 0);
    assert(child.pipe_reference_count == process_max_pipe_refs);
    assert(child.stdio[1].pipe_index == next_index && pipes[next_index].references == old_refs + 1);
    assert(!pipes.get(initial_index) && allocated_pages == old_pages - 2);
    assert(set_stdio(child.pid, 2, 1) == 0);
    assert(child.pipe_reference_count == process_max_pipe_refs && pipes[next_index].references == old_refs + 1);

    assert(set_stdio(child.pid, 1, process_stdio_close) == 0);
    assert(set_stdio(child.pid, 2, process_stdio_close) == 0);
    stdio_route_release(&parent, parent.stdio[1]);
    close(next.read_token);
    close(next.write_token);
    current = &child;
    for (auto pair : private_pipes) {
        close(pair.read_token);
        close(pair.write_token);
    }
    assert(!parent.pipe_reference_count && !child.pipe_reference_count && !allocated_pages);
}
}
int main() {
    static_assert(process_max_pipes == 64 && process_max_pipe_refs == 16);
    static_assert(sizeof(process_pipe_transfer) == 144);
    pipe_handles holders[8][8]{};
    fail_next_allocation = true;
    expect_rejected();
    allow_budget = false;
    expect_rejected();
    allow_budget = true;
    for (u32 owner = 0; owner < 8; ++owner) {
        current = &processes[owner]; current->pid = owner + 1; current->budget_mask = 1u << owner;
        for (u32 index = 0; index < 8; ++index) assert(create(holders[owner][index]) == 0);
        assert(current->pipe_reference_count == 16);
        expect_rejected();
    }
    assert(allocated_pages == 128);
    current = &processes[8]; current->pid = 9;
    expect_rejected();
    current = &processes[0];
    auto alias_index = pipe_reference_for(current, holders[0][0].read_token)->pipe_index;
    pipe_retain(alias_index, false);
    close(holders[0][0].read_token);
    close(holders[0][0].write_token);
    assert(pipes.get(alias_index) && pipes[alias_index].references == 1 && allocated_pages == 128);
    current = &processes[8]; expect_rejected();
    pipe_release(alias_index, false);
    assert(!pipes.get(alias_index) && allocated_pages == 126);
    pipe_handles replacement{};
    assert(create(replacement) == 0 && allocated_pages == 128);
    assert(pipe_reference_for(current, holders[0][0].read_token) == nullptr);
    close(replacement.read_token); close(replacement.write_token);
    for (u32 owner = 0; owner < 8; ++owner) {
        current = &processes[owner];
        for (u32 index = owner == 0 ? 1 : 0; index < 8; ++index) {
            close(holders[owner][index].read_token); close(holders[owner][index].write_token);
        }
        assert(current->pipe_reference_count == 0);
    }
    assert(allocated_pages == 0 && wakes >= 130);
    check_stdio_replacement();
    std::puts("PASS F23 production pipe capacity, OOM, atomic rejection and reclamation (host fixture)");
    std::puts("PASS F23 stdio replacement at capacity, unchanged failure and reference recovery (host fixture)");
}
