// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <cassert>
#include <cstdio>
#include <xos/memory.hpp>
#include <xos/thread_abi.hpp>
#include <xos/vm_abi.hpp>
#include "frame.hpp"

namespace xos {
constexpr u64 space_id = 0x1000;
page_permissions code{false, true, true};
page_permissions stack{true, false, true};
bool stack_present = true;
unsigned queries = 0;

memory_result query_page_in(u64 space, u64 address, u64* physical, page_permissions* permissions) {
    assert(space == space_id);
    ++queries;
    *physical = 0;
    if (address == process_user_begin) *permissions = code;
    else if (address == process_user_end - page_size && stack_present) *permissions = stack;
    else return memory_result::not_mapped;
    return memory_result::none;
}

namespace arch {
struct process_record { u64 cr3; };
#include "return_checks.inc"
}
}

int main() {
    using namespace xos;
    using namespace xos::arch;
    process_record task{space_id};
    interrupt_frame frame{};
    frame.cs = 0x2b;
    frame.ss = 0x33;
    frame.rflags = 0x202;
    frame.instruction = process_user_begin;
    frame.rsp = process_user_end;
    auto check = [&](interrupt_frame candidate, bool native, bool domain) {
        queries = 0;
        assert(valid_user_return(&task, candidate) == native);
        assert(queries == 0);
        assert(domain_return_valid(&task, candidate) == domain);
    };
    stack.writable = false; // effective hardware rights after a COW fork
    check(frame, true, false);
    stack.writable = true;
    check(frame, true, true);
    assert(!valid_user_return(nullptr, frame));
    assert(!domain_return_valid(nullptr, frame));
    auto changed = frame;
    changed.cs = 0x08;
    check(changed, false, false);
    changed = frame;
    changed.ss = 0x10;
    check(changed, false, false);
    for (unsigned bit = 0; bit < 64; ++bit) {
        changed = frame;
        changed.rflags ^= u64{1} << bit;
        // CF, PF, AF, ZF, SF, TF, DF, OF, RF, AC and ID can vary.
        const bool allowed = bit == 0 || bit == 2 || bit == 4 || bit == 6 || bit == 7 ||
            bit == 8 || bit == 10 || bit == 11 || bit == 16 || bit == 18 || bit == 21;
        check(changed, allowed, allowed);
    }
    const u64 invalid_addresses[] = {u64{1} << 47, 0xffff800000000000ull, ~u64{0}};
    for (u64 address : invalid_addresses) {
        changed = frame;
        changed.instruction = address;
        check(changed, false, false);
        changed = frame;
        changed.rsp = address;
        check(changed, false, false);
    }
    changed = frame;
    changed.rsp = 0;
    check(changed, true, false);
    changed.rsp = thread_extended_arena_end;
    check(changed, true, false);
    changed.instruction = vm_arena_begin;
    changed.rsp = vm_arena_end;
    check(changed, true, false);
    changed = frame;
    changed.rsp = process_user_end - page_size + 4; // previous page is absent
    check(changed, true, false);
    stack_present = false;
    check(frame, true, false);
    stack_present = true;
    code.executable = false;
    check(frame, true, false);
    code.executable = true;
    code.writable = true;
    check(frame, true, false);
    code.writable = false;
    code.user = false;
    check(frame, true, false);
    std::puts("x86_64 user return checks passed");
}
