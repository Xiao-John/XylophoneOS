// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/fault_sha256.hpp>
#include <xos/thread_abi.hpp>
#include <xos/vm.hpp>
#include "glibc_d1/image_mapping.hpp"
#include "image_reader.hpp"

using namespace xos;
using namespace xos::glibc_d1;

// Only the verified load descriptors and expected digest are embedded.
#include "native_image_plan.hpp"

namespace {
constexpr u64 biases[] = {0x100000200000ull, 0x180040000000ull};

int fail(const char* stage, const image_map_result& result = {}) {
    sdk::print("D1_NATIVE_MAP_FAIL "); sdk::print(stage);
    sdk::print(" error="); sdk::decimal(static_cast<u32>(result.error));
    sdk::print(" vm="); sdk::signed_decimal(result.vm_error);
    sdk::print(" rollback="); sdk::signed_decimal(result.rollback_error);
    sdk::print("\n");
    return 1;
}

bool same_object(loader::opened_file& source) {
    if (source.size != file_bytes) { return false; }
    sha256 hash;
    u8 buffer[1024];
    constexpr auto buffer_bytes = static_cast<u32>(sizeof(buffer));
    for (u32 offset = 0; offset < source.size;) {
        const u32 length = source.size - offset < buffer_bytes ? source.size - offset : buffer_bytes;
        if (!loader::file_read(&source, offset, buffer, length)) { return false; }
        hash.update(buffer, length);
        offset += length;
    }
    u8 digest[32];
    hash.finish(digest);
    for (u32 index = 0; index < sizeof(digest); ++index) {
        if (digest[index] != wanted_digest[index]) { return false; }
    }
    return true;
}

mapped_image layout(u64 bias) {
    return {bias, entry_offset, loads, sizeof(loads) / sizeof(loads[0])};
}

struct short_reader { loader::opened_file* source; u32 reads; };
bool short_read(void* context, u64 offset, u8* bytes, u32 length) {
    auto& state = *static_cast<short_reader*>(context);
    if (++state.reads != 2) { return loader::file_read(state.source, offset, bytes, length); }
    // A short transfer before reporting failure still requires full rollback.
    (void)loader::file_read(state.source, offset, bytes, length / 2);
    return false;
}

bool restate(u64 address) {
    if (sdk::vm_reserve(address, image_span, vm_page_size, true) != static_cast<i64>(address)) {
        return false;
    }
    return sdk::vm_change(vm_operation::unmap, address, image_span) == 0;
}

bool zeroed_bss(u64 bias) {
    for (const auto& load : loads) {
        const auto* bytes = reinterpret_cast<const volatile u8*>(bias + load.address);
        for (u64 offset = load.file_bytes; offset < load.memory_bytes; ++offset) {
            if (bytes[offset] != 0) { return false; }
        }
    }
    return true;
}

struct resident_pages {
    u64 anonymous;
    u64 process;
};

bool observe_pages(resident_pages& output) {
    vm_capacity_info capacity{};
    thread_stats threads{};
    if (sdk::vm_capacity(capacity) != 0 ||
        sdk::syscall(sys_thread_stats, reinterpret_cast<u64>(&threads)) != 0 ||
        capacity.anonymous_committed_bytes % vm_page_size) {
        return false;
    }
    output = {capacity.anonymous_committed_bytes / vm_page_size, threads.process_user_pages};
    return true;
}

bool gained(resident_pages before, resident_pages after, u64 pages) {
    return after.anonymous == before.anonymous + pages && after.process == before.process + pages;
}

bool touch_bss(u64 address, u64 marker, resident_pages before, u64 gain, resident_pages& after) {
    auto* value = reinterpret_cast<volatile u64*>(address);
    if (*value != 0) { return false; }
    *value = marker;
    if (*value != marker || !observe_pages(after) || !gained(before, after, gain)) { return false; }
    *value = 0;
    return true;
}

bool execute(u64 bias) {
    // The linked fixture has exactly one verified relative data relocation.
    auto* cell = reinterpret_cast<u64*>(bias + relocation_site);
    *cell = bias + relocated_data;
    if (sdk::vm_change(vm_operation::protect, bias + relro_start, relro_size,
                       vm_protection::read) != 0) { return false; }
    auto* data = reinterpret_cast<const u64*>(*cell);
    if (*data != 0x4090) { return false; }
    const auto entry = reinterpret_cast<u64 (*)(u64)>(bias + entry_offset);
    const u64 first = entry(1023);
    const u64 second = entry(1023);
    if (first != 0x448f || second != 0x4c8d || *data != second) { return false; }
    sdk::print("D1_NATIVE_MAP "); sdk::decimal(bias); sdk::print(" ");
    sdk::decimal(first); sdk::print(" "); sdk::decimal(second); sdk::print("\n");
    return true;
}

bool release_with_full_fragments(image_allocation& image) {
    constexpr u64 batch = 4096 * vm_page_size;
    constexpr u64 filler = 0x140000000000ull;
    const u64 address = image.start;
    const u64 length = image.bytes;

    // Both entry checks are complete. Give the initial LOADs and holes the
    // tail's RW protection, then normalize every leaf into one eager interval.
    if (length <= batch ||
        sdk::vm_change(vm_operation::protect, address, batch, vm_protection::read_write) != 0) {
        return false;
    }
    for (u64 at = 0; at < length; at += batch) {
        const u64 remaining = length - at;
        const u64 bytes = remaining < batch ? remaining : batch;
        if (sdk::vm_change(vm_operation::commit, address + at, bytes, vm_protection::read_write) != 0) {
            return false;
        }
    }
    vm_capacity_info initial{};
    if (sdk::vm_capacity(initial) != 0 || initial.anonymous_used >= initial.anonymous_limit) {
        return false;
    }
    const u32 slots = initial.anonymous_limit - initial.anonymous_used;
    for (u32 index = 0; index < slots; ++index) {
        const u64 at = filler + 2 * u64{index} * vm_page_size;
        if (sdk::vm_reserve(at, vm_page_size, vm_page_size, true) != static_cast<i64>(at)) {
            return false;
        }
    }
    vm_capacity_info full{}, rejected{}, released{};
    if (sdk::vm_capacity(full) != 0 || full.anonymous_used != full.anonymous_limit ||
        sdk::vm_change(vm_operation::decommit, address, batch) != vm_error_resources ||
        sdk::vm_capacity(rejected) != 0 || rejected.anonymous_used != full.anonymous_used ||
        rejected.anonymous_reserved_bytes != full.anonymous_reserved_bytes ||
        rejected.anonymous_committed_bytes != full.anonymous_committed_bytes) {
        return false;
    }

    // Older kernels fall back to the decommit just shown to fail. The normal
    // loader release succeeds by unmapping the entire interval in one call.
    if (release_image(image) != 0 || image.start != 0 || image.bytes != 0 ||
        sdk::vm_capacity(released) != 0 || released.anonymous_used + 1 != full.anonymous_used ||
        released.anonymous_reserved_bytes + length != full.anonymous_reserved_bytes ||
        released.anonymous_committed_bytes + length != full.anonymous_committed_bytes ||
        !restate(address) ||
        sdk::vm_change(vm_operation::unmap, filler, 2 * u64{slots} * vm_page_size) != 0) {
        return false;
    }
    sdk::print("D1_NATIVE_LARGE_UNMAP_OK pages=");
    sdk::decimal(length / vm_page_size);
    sdk::print(" full_fragments=");
    sdk::decimal(full.anonymous_used);
    sdk::print("\n");
    return true;
}
}

extern "C" int xos_user_main(const startup_info* startup) {
    const auto argv = reinterpret_cast<const char* const*>(startup->argv);
    const bool expect_eager = startup->argc == 2 && sdk::equal(argv[1], "expect_eager");
    if (startup->argc != 1 && !expect_eager) { return fail("arguments"); }
    constexpr u64 bss_pages = (whole_bss_end - whole_bss_begin) / vm_page_size;
    constexpr u64 second_bss_page = whole_bss_begin + (bss_pages / 2) * vm_page_size;
    static_assert(bss_pages >= 2 && second_bss_page < whole_bss_end && load_pages > bss_pages);
    const u64 expected_per_image = expect_eager ? load_pages : load_pages - bss_pages;

    file::client files;
    u32 handle = 0, size = 0, version = 0;
    if (!files.init() || files.open("/bin/layout.so", file::read_only | file::open_pin,
                                    handle, size, version) != 0) { return fail("pin"); }
    loader::opened_file source{&files, handle, size, loader::file_read_mode::positioned};
    if (files.seek(handle, 73) != 73 || !same_object(source)) { return fail("identity"); }
    constexpr image_map_budget budget{image_span, image_span};
    image_allocation unused{};
    const auto too_small = map_verified_image(layout(biases[0]), size, loader::file_read, &source,
                                              {image_span - vm_page_size, image_span}, unused);
    if (too_small.error != image_map_error::budget || unused.bytes != 0 || !restate(biases[0])) {
        return fail("budget", too_small);
    }
    short_reader short_input{&source, 0};
    const auto short_result = map_verified_image(layout(biases[0]), size, short_read,
                                                  &short_input, budget, unused);
    if (short_result.error != image_map_error::read || short_result.rollback_error != 0 ||
        short_input.reads != 2 || unused.bytes != 0 || !restate(biases[0])) {
        return fail("short-read cleanup", short_result);
    }
    resident_pages baseline{}, mapped[2]{};
    if (!observe_pages(baseline)) { return fail("initial resident pages"); }
    image_allocation images[2]{};
    for (u32 index = 0; index < 2; ++index) {
        const auto result = map_verified_image(layout(biases[index]), size, loader::file_read,
                                               &source, budget, images[index]);
        if (result.error != image_map_error::none) { return fail("map", result); }
        if (!observe_pages(mapped[index]) ||
            !gained(baseline, mapped[index], expected_per_image * (index + 1))) {
            return fail("resident pages before touching BSS");
        }
    }
    const auto collision = map_verified_image(layout(biases[0]), size, loader::file_read, &source,
                                              budget, unused);
    if (collision.error != image_map_error::reserve || collision.vm_error != vm_error_collision ||
        collision.rollback_error != 0 || unused.bytes != 0) { return fail("collision", collision); }
    if (files.seek(handle, 0, file::seek_current) != 73 || files.close(handle) != 0) {
        return fail("reader cursor and close");
    }
    resident_pages closed{}, first_touch{}, second_touch{};
    const u64 touch_gain = expect_eager ? 0 : 1;
    if (!observe_pages(closed) || !gained(mapped[1], closed, 0) ||
        !touch_bss(biases[0] + whole_bss_begin, 0x4f51, closed, touch_gain, first_touch) ||
        !touch_bss(biases[0] + second_bss_page, 0x8b37, first_touch, touch_gain, second_touch)) {
        return fail("closed-pin BSS first touches");
    }
    sdk::print(expect_eager ? "D1_NATIVE_BSS mode=eager" : "D1_NATIVE_BSS mode=demand_zero");
    sdk::print(" mapped_first="); sdk::decimal(mapped[0].anonymous - baseline.anonymous);
    sdk::print(" mapped_second="); sdk::decimal(mapped[1].anonymous - baseline.anonymous);
    sdk::print(" touched_first="); sdk::decimal(first_touch.anonymous - baseline.anonymous);
    sdk::print(" touched_second="); sdk::decimal(second_touch.anonymous - baseline.anonymous);
    sdk::print("\n");

    if (!zeroed_bss(biases[0])) { return fail("complete zeroed BSS"); }
    if (!execute(biases[0]) || !execute(biases[1])) { return fail("execute"); }
    if (!release_with_full_fragments(images[0])) { return fail("large full-table release"); }
    const auto* second_image_data = reinterpret_cast<volatile const u64*>(biases[1] + relocated_data);
    if (*second_image_data != 0x4c8d || release_image(images[1]) != 0 ||
        images[1].bytes != 0 || !restate(biases[1])) { return fail("second image release"); }
    sdk::print("D1_NATIVE_MAP_OK pin=verified offset=preserved bss=zero rollback=complete\n");
    return 0;
}
