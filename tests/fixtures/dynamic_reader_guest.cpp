// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/dynamic_launch.hpp>
#include <xos/sdk.hpp>
#include <xos/thread_abi.hpp>
#include <xos/vm.hpp>
#include "glibc_d1/image_mapping.hpp"
#include "dynamic_reader_roots.hpp"

namespace {
using namespace xos;
using namespace xos::dynamic;
closure selected;
glibc_d1::image_allocation allocations[generation_max_objects]{};
u8 scratch[4096];
u64 deadline() {
    const i64 now = sdk::syscall(sys_clock_monotonic);
    return now < 0 ? 0 : static_cast<u64>(now) + startup_deadline_limit_ns;
}
int fail(const char* phase, i64 detail = 0) {
    sdk::print("F04_DYNAMIC_FAIL "); sdk::print(phase);
    sdk::print(" detail="); sdk::signed_decimal(detail); sdk::print("\n");
    return 1;
}
}

extern "C" int xos_user_main(const xos::startup_info* info) {
    using namespace xos;
    using namespace xos::dynamic;
    const auto installed = configure(dynamic_reader_approved, deadline());
    if (installed != error::none) return fail("configure", static_cast<i64>(installed));
    const auto admitted = acquire("/app/main", deadline(), selected);
    if (admitted != error::none) return fail("acquire", static_cast<i64>(admitted));
    u64 readonly = 0, writable = 0;
    for (u32 index = 0; index < selected.value.header.object_count; ++index) {
        const auto& object = selected.value.objects[index];
        if (object.file_bytes <= 131072) return fail("fixture was not large");
        if (!index) continue;
        const auto& parsed = selected.images[index];
        const glibc_d1::mapped_image layout{object.bias, parsed.entry, parsed.loads, parsed.load_count};
        const auto mapped = glibc_d1::map_verified_image(layout, object.file_bytes, pin_read,
            &selected.pins[index], {object.span, object.span}, allocations[index]);
        if (mapped.error != glibc_d1::image_map_error::none)
            return fail("map", static_cast<i64>(mapped.error));
        for (u32 i = 0; i < parsed.load_count; ++i) {
            const auto& segment = parsed.loads[i];
            const auto* actual = reinterpret_cast<const u8*>(object.bias + segment.address);
            for (u64 offset = 0; offset < segment.file_bytes;) {
                const u64 remaining = segment.file_bytes - offset;
                const u32 amount = remaining < sizeof(scratch) ? static_cast<u32>(remaining) : sizeof(scratch);
                if (!pin_read(&selected.pins[index], segment.offset + offset, scratch, amount))
                    return fail("compare read");
                for (u32 byte = 0; byte < amount; ++byte)
                    if (actual[offset + byte] != scratch[byte]) return fail("mapped bytes");
                offset += amount;
            }
            for (u64 offset = segment.file_bytes; offset < segment.memory_bytes; ++offset)
                if (actual[offset]) return fail("BSS zero fill");
            if (!(segment.permissions & map_write)) readonly = object.bias + segment.address;
            if (segment.permissions & map_write) writable = object.bias + segment.address;
        }
    }
    const auto& interpreter = selected.value.objects[1];
    if (reinterpret_cast<int(*)()>(interpreter.bias + selected.images[1].entry)() != 2)
        return fail("RX entry");
    if (!readonly || !writable) return fail("permission fixture");
    const auto argv = reinterpret_cast<const char* const*>(info->argv);
    if (info->argc > 1) {
        const bool write = sdk::equal(argv[1], "readonly");
        if (!write && !sdk::equal(argv[1], "nx")) return fail("unknown mode");
        const u64 address = write ? readonly : writable;
        sdk::print("F04_EXPECT_FAULT "); sdk::print(argv[1]); sdk::print(" address=");
        sdk::decimal(address); sdk::print("\n");
        if (write) *reinterpret_cast<volatile u8*>(address) = 0;
        else (void)reinterpret_cast<int(*)()>(address)();
        return fail("forbidden access returned");
    }
    if (release(selected)) return fail("release pins");
    for (u32 index = 1; index < selected.value.header.object_count; ++index) {
        const auto& object = selected.value.objects[index];
        if (glibc_d1::release_image(allocations[index]) || allocations[index].bytes)
            return fail("unmap");
        if (sdk::vm_reserve(object.bias, object.span, vm_page_size, true) != static_cast<i64>(object.bias) ||
            sdk::vm_change(vm_operation::unmap, object.bias, object.span)) return fail("mapping reuse");
    }
    sdk::print("F04_DYNAMIC_LARGE_OK roles=4 pins=verified mapped=3 bytes=exact bss=zero rx=executed reuse=ok\n");
    return 0;
}
