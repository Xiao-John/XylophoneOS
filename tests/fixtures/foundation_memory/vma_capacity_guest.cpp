// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/sdk.hpp>
#include <xos/resource_capacity.h>
#include <xos/vm.hpp>

namespace {
using namespace xos;
using namespace xos::sdk;
constexpr u64 page = vm_page_size;
int fail(const char* phase, i64 value = 0) {
    print("F07_VM_CAPACITY_FAIL "); print(phase); print(" detail="); signed_decimal(value); print("\n");
    return 1;
}
bool same_usage(const vm_capacity_info& a, const vm_capacity_info& b) {
    return a.anonymous_used == b.anonymous_used && a.other_used == b.other_used &&
        a.anonymous_reserved_bytes == b.anonymous_reserved_bytes &&
        a.anonymous_committed_bytes == b.anonymous_committed_bytes &&
        a.other_reserved_bytes == b.other_reserved_bytes && a.other_committed_bytes == b.other_committed_bytes;
}
}

extern "C" int xos_user_main(const xos::startup_info*) {
    using namespace xos; using namespace xos::sdk;
    vm_capacity_info initial{}, info{};
    i64 result = vm_capacity(initial);
    if (result) return fail("initial query", result);
    if (initial.version != 1 || initial.size != sizeof(initial) || initial.reserved ||
        initial.anonymous_limit < 32 || initial.anonymous_limit > 4096 ||
        initial.other_limit < 32 || initial.other_limit > 4096 ||
        initial.anonymous_limit != XOS_VMA_ANONYMOUS_CAPACITY || initial.other_limit != XOS_VMA_OTHER_CAPACITY ||
        initial.page_size != page || initial.arena_begin != vm_arena_begin || initial.arena_end != vm_arena_end ||
        initial.maximum_reservation != (4ull << 40) || initial.maximum_reserved != (8ull << 40) ||
        initial.maximum_alignment != (1ull << 40) || initial.maximum_page_batch != 4096 ||
        initial.anonymous_used || initial.anonymous_reserved_bytes || initial.anonymous_committed_bytes)
        return fail("reported policy");
    const vm_request legacy{1, sizeof(vm_request), 0, 0, 0, 0, 0, 0, 0, 0, 0};
    if (vm_call(legacy)) return fail("legacy info");
    for (u32 negative = 0; negative < 10; ++negative) {
        vm_request request{1, sizeof(vm_request), 6, 0, reinterpret_cast<u64>(&info), sizeof(info), 0, 0, 0, 0, 0};
        switch (negative) {
        case 0: request.version = 2; break;
        case 1: --request.size; break;
        case 2: request.flags = 1; break;
        case 3: --request.length; break;
        case 4: request.alignment = page; break;
        case 5: request.protection = 1; break;
        case 6: request.reserved0 = 1; break;
        case 7: request.reserved1 = 1; break;
        case 8: request.reserved2 = 1; break;
        default: request.operation = 7; break;
        }
        if (vm_call(request) != vm_error_invalid) return fail("strict request", negative);
    }
    const vm_request bad_address{1, sizeof(vm_request), 6, 0, ~u64{7}, sizeof(info), 0, 0, 0, 0, 0};
    if (vm_call(bad_address) != vm_error_address) return fail("output wrap");
    const i64 allocated = vm_reserve(0, 2 * page);
    if (allocated < 0) return fail("output reserve", allocated);
    const u64 memory = static_cast<u64>(allocated);
    if (vm_change(vm_operation::commit, memory, 2 * page, vm_protection::read_write)) return fail("output commit");
    auto* bytes = reinterpret_cast<volatile u8*>(memory);
    for (u64 i = 0; i < 2 * page; ++i) bytes[i] = 0x6b;
    if (vm_change(vm_operation::protect, memory + page, page, vm_protection::read)) return fail("readonly tail");
    vm_request cross{1, sizeof(vm_request), 6, 0, memory + page - 64, sizeof(info), 0, 0, 0, 0, 0};
    if (vm_call(cross) != vm_error_address) return fail("readonly copyout error");
    for (u64 i = 0; i < 2 * page; ++i) if (bytes[i] != 0x6b) return fail("partial rejected copyout");
    if (vm_change(vm_operation::protect, memory + page, page, vm_protection::read_write)) return fail("restore tail");
    if (vm_call(cross)) return fail("cross-page query");
    const auto& cross_info = *reinterpret_cast<const vm_capacity_info*>(cross.address);
    if (cross_info.anonymous_used != 1 || cross_info.anonymous_committed_bytes != 2 * page)
        return fail("cross-page contents");
    ++cross.address;
    if (vm_call(cross) != vm_error_address) return fail("unaligned output");
    auto* alias = reinterpret_cast<vm_request*>(memory);
    *alias = {1, sizeof(vm_request), 6, 0, memory, sizeof(info), 0, 0, 0, 0, 0};
    if (syscall(sys_vm, memory) || reinterpret_cast<const vm_capacity_info*>(memory)->size != sizeof(info))
        return fail("request/output alias");
    if (vm_change(vm_operation::protect, memory + page, page, vm_protection::none) || vm_capacity(info) ||
        info.anonymous_used != 2 || info.anonymous_committed_bytes != 2 * page) return fail("hidden commitment");
    if (vm_change(vm_operation::decommit, memory + page, page) || vm_capacity(info) ||
        info.anonymous_committed_bytes != page) return fail("decommit accounting");
    if (vm_change(vm_operation::commit, memory + page, page, vm_protection::read_write)) return fail("recommit");
    for (u64 i = page; i < 2 * page; ++i) if (bytes[i]) return fail("recommit zero");
    if (vm_change(vm_operation::protect, memory, page, static_cast<vm_protection>(7)) != vm_error_denied)
        return fail("W+X refusal");
    if (vm_change(vm_operation::unmap, memory, 2 * page) || vm_capacity(info) || !same_usage(initial, info))
        return fail("page operation recovery");

    const u64 base = vm_arena_begin + (16ull << 30);
    for (u32 i = 0; i < initial.anonymous_limit; ++i) {
        const u64 address = base + u64{i} * 4 * page;
        result = vm_reserve(address, 3 * page, page, true);
        if (result != static_cast<i64>(address)) return fail("fragment reserve", result);
    }
    if (vm_capacity(info) || info.anonymous_used != initial.anonymous_limit ||
        info.anonymous_reserved_bytes != u64{initial.anonymous_limit} * 3 * page || info.anonymous_committed_bytes)
        return fail("full fragment accounting");
    const auto full = info;
    if (vm_reserve(base + u64{initial.anonymous_limit} * 4 * page, page, page, true) != vm_error_resources ||
        vm_change(vm_operation::commit, base + page, page, vm_protection::read_write) != vm_error_resources ||
        vm_change(vm_operation::unmap, base + page, page) != vm_error_resources ||
        vm_capacity(info) || !same_usage(full, info)) return fail("fragment failure rollback");
    if (vm_reserve(base + 3 * page, page, page, true) != static_cast<i64>(base + 3 * page) ||
        vm_capacity(info) || info.anonymous_used != initial.anonymous_limit - 1) return fail("full-table merge");
    if (vm_change(vm_operation::unmap, base + page, page) || vm_capacity(info) ||
        info.anonymous_used != initial.anonymous_limit) return fail("split after merge");
    if (vm_change(vm_operation::unmap, base, u64{initial.anonymous_limit} * 4 * page) ||
        vm_capacity(info) || !same_usage(initial, info)) return fail("fragment recovery");
    print("F07_VM_CAPACITY_OK anon="); decimal(initial.anonymous_limit);
    print(" other="); decimal(initial.other_limit);
    print(" query=strict copyout=atomic fragments=exact hidden=preserved reclaim=ok\n");
    return 0;
}
