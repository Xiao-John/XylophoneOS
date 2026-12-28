// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/execution.hpp>
#include <xos/file_abi.hpp>
#include <xos/sdk.hpp>
#include <xos/thread_abi.hpp>
#include <xos/vm_abi.hpp>

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdio>

namespace {
using namespace xos;
using file::op;
using file::status;

constexpr u32 pinned_handle = 4;
constexpr u64 child_pid = 15;
constexpr u64 entry = process_user_begin + 4096;
using fixture_image = std::array<u8, 4 * 4096 + 513>;
constexpr u32 image_pages = (sizeof(fixture_image) + 4095) / 4096;
constexpr u32 packed_reads = (sizeof(fixture_image) + file::response_data_size - 1) / file::response_data_size;
constexpr u64 mapped_end = process_user_begin + image_pages * 4096;

constexpr u32 first_begin = 513, first_end = 8192 - 229;
constexpr u32 second_begin = 8192 + 333, second_end = sizeof(fixture_image) - 131;

fixture_image make_image(bool split = false) {
    fixture_image image{0x7f, 'E', 'L', 'F', 2, 1, 1};
    auto put = [&](u32 offset, u64 value, u32 width) {
        for (u32 byte = 0; byte < width; ++byte) {
            image[offset + byte] = static_cast<u8>(value >> (8 * byte));
        }
    };
    put(16, 2, 2); // ET_EXEC, ELF64 little endian
    put(18, 62, 2); // EM_X86_64
    put(20, 1, 4);
    put(24, entry, 8);
    put(32, 64, 8);
    put(52, 64, 2);
    put(54, 56, 2);
    put(56, 1, 2);
    put(64, 1, 4); // PT_LOAD followed by a zero-filled tail
    put(68, map_read | map_execute, 4);
    put(80, process_user_begin, 8);
    put(96, image.size(), 8);
    put(104, mapped_end - process_user_begin, 8);
    put(112, 4096, 8);
    for (u32 index = 120; index < image.size(); ++index) {
        image[index] = static_cast<u8>(index * index + 13 * index + 3);
    }
    if (split) {
        // Two unaligned file regions separated by BSS and padding. Both
        // span page boundaries and end partway through a Files response.
        put(56, 2, 2);
        put(72, first_begin, 8);
        put(80, process_user_begin + first_begin, 8);
        put(96, first_end - first_begin, 8);
        put(104, 8192 - first_begin, 8);
        put(120, 1, 4);
        put(124, map_read | map_write, 4);
        put(128, second_begin, 8);
        put(136, process_user_begin + second_begin, 8);
        put(152, second_end - second_begin, 8);
        put(160, mapped_end - process_user_begin - second_begin, 8);
        put(168, 4096, 8);
    }
    return image;
}

fixture_image image = make_image();
constexpr u8 expected_digest[] = {
    0x70, 0x86, 0xe0, 0x8a, 0xd6, 0x5a, 0x23, 0x46, 0x95, 0x41, 0x59, 0xe8, 0xb3, 0x07, 0x9b, 0x6d,
    0x90, 0xf0, 0xf2, 0xc3, 0xfd, 0x80, 0x54, 0x61, 0x08, 0x81, 0x94, 0x09, 0x7d, 0xef, 0xf7, 0xdc,
};
enum class behavior { positioned, legacy, unsupported, eof, premature_eof, malformed,
                      malformed_legacy, later_invalid };
enum class headroom { normal, unavailable, wrong_version, short_header, nonzero_reserved,
                      process_full, reserve_failed, commit_failed, no_domain, budget_denied,
                      budget_tight, budget_overflow, bad_domain, wrong_caller };
struct service_state {
    behavior mode;
    bool split = false;
    bool pinned = false;
    bool started = false;
    bool aborted = false;
    u32 opens = 0, closes = 0, maps = 0;
    u32 seeks = 0, sequential_reads = 0, positioned_reads = 0;
    u32 cursor = 313;
    u32 file_size = image.size();
    u32 maximum_read = 1853;
    bool allow_snapshot = false, reserved = false, committed = false;
    bool fail_unmap_once = false, close_failed = false;
    headroom capacity = headroom::normal;
    u32 queries = 0, reservations = 0, allocations = 0, releases = 0;
    u32 receipt_next = 0;
    file::response response{};
} service;
alignas(vm_page_size) u8 snapshot[image_pages * 4096];

void respond(const file::request& request) {
    auto& out = service.response;
    out = {};
    out.magic = file::response_magic;
    out.version = file::abi_version;
    out.request_id = request.request_id;
    const auto operation = static_cast<op>(request.operation);
    switch (operation) {
    case op::open:
        assert(++service.opens == 1 && request.flags == (file::read_only | file::open_pin));
        service.pinned = true;
        out.handle = pinned_handle;
        out.value = service.file_size;
        return;
    case op::close:
        assert(service.pinned && request.handle == pinned_handle && !service.started);
        service.pinned = false;
        ++service.closes;
        if (service.close_failed) out.status_code = static_cast<i32>(status::io);
        return;
    case op::cwd_set:
        assert(service.pinned && request.offset == child_pid);
        return;
    case op::seek:
        assert(service.pinned && request.handle == pinned_handle && request.offset <= image.size());
        ++service.seeks;
        service.cursor = static_cast<u32>(request.offset);
        out.value = service.cursor;
        return;
    case op::read_at:
    case op::read:
        break;
    default:
        assert(false);
    }
    assert(service.pinned && request.handle == pinned_handle && request.length != 0);
    const bool positioned = operation == op::read_at;
    const auto offset = positioned ? request.offset : service.cursor;
    assert(offset <= image.size() && request.length <= file::response_data_size);
    if (service.split && offset >= first_begin) {
        assert((offset < first_end && offset + request.length <= first_end) ||
               (offset >= second_begin && offset + request.length <= second_end));
    }
    if (positioned) {
        ++service.positioned_reads;
        if (service.mode == behavior::legacy || service.mode == behavior::malformed_legacy ||
            (service.mode == behavior::later_invalid && offset >= 2 * file::response_data_size)) {
            out.status_code = static_cast<i32>(status::invalid);
            out.value = service.mode == behavior::malformed_legacy ? 1 : 0;
            return;
        }
        if (service.mode == behavior::unsupported) {
            out.status_code = static_cast<i32>(status::not_supported);
            return;
        }
        if (service.mode == behavior::eof ||
            (service.mode == behavior::premature_eof && offset >= 2 * file::response_data_size)) { return; }
        if (service.mode == behavior::malformed) {
            out.length = 2;
            out.value = 1;
            return;
        }
    } else {
        ++service.sequential_reads;
    }
    // Short, successful replies require another read at the next byte.
    out.length = std::min({request.length, static_cast<u32>(image.size() - offset), service.maximum_read});
    if (service.committed) {
        assert(offset == service.receipt_next && service.reserved);
        service.receipt_next += out.length;
    }
    out.value = out.length;
    std::copy_n(image.data() + offset, out.length, out.data);
    if (!positioned) { service.cursor += out.length; }
}
}

namespace xos::sdk {
u16 target_elf_machine() { return elf::machine_x86_64; }

i64 syscall(u64 number, u64 first, u64 second, u64 third) {
    switch (number) {
    case sys_process_stats:
        // An ordinary launcher has child construction rights, not global stats.
        return process_error_denied;
    case sys_thread_stats: {
        assert(!second && !third && service.pinned && !service.positioned_reads && !service.sequential_reads);
        assert(++service.queries == 1);
        if (service.capacity == headroom::unavailable) return thread_error_unsupported;
        auto& info = *reinterpret_cast<thread_stats*>(first);
        info = {};
        info.header = {thread_abi_version, sizeof(info), 0};
        if (service.capacity == headroom::wrong_version) ++info.header.version;
        if (service.capacity == headroom::short_header) --info.header.size;
        if (service.capacity == headroom::nonzero_reserved) info.header.reserved = 1;
        info.free_pages = process_max_pages + image_pages + (service.allow_snapshot ? 1 : 0);
        info.process_user_pages = process_max_pages - image_pages;
        if (service.capacity == headroom::process_full) ++info.process_user_pages;
        return 0;
    }
    case sys_process_authority: {
        assert(first == 42 && second == static_cast<u64>(process_authority_mode::budget_query));
        auto& budget = *reinterpret_cast<process_budget_snapshot*>(third);
        assert(budget.version == process_budget_version && budget.size == sizeof(budget));
        assert(!budget.domain_id && !budget.flags && service.queries == 1 && !service.reservations);
        if (service.capacity == headroom::budget_denied) return process_error_denied;
        budget.pid = service.capacity == headroom::wrong_caller ? 41 : first;
        budget.image_generation = 1;
        if (service.capacity == headroom::no_domain) return 0;
        budget.domain_id = 3;
        budget.owner_pid = 22;
        budget.flags = service.capacity == headroom::bad_domain ? 0 : process_budget_active;
        budget.usage.pages = process_max_pages - image_pages;
        budget.limits.pages = budget.usage.pages + image_pages + process_max_pages;
        if (service.capacity == headroom::budget_tight)
            budget.limits.pages = budget.usage.pages + 32 + startup_page_count + image_pages;
        if (service.capacity == headroom::budget_overflow) budget.usage.pages = ~u64{0};
        return 0;
    }
    case sys_vm: {
        const auto& vm = *reinterpret_cast<const vm_request*>(first);
        assert(vm.length == sizeof(snapshot) && vm.version == vm_abi_version);
        const u64 address = reinterpret_cast<u64>(snapshot);
        if (vm.operation == static_cast<u32>(vm_operation::reserve)) {
            assert(!service.reserved && service.allow_snapshot && vm.address == 0);
            ++service.reservations;
            if (service.capacity == headroom::reserve_failed) return vm_error_resources;
            ++service.allocations;
            service.reserved = true;
            return static_cast<i64>(address);
        }
        assert(service.reserved && vm.address == address && !service.started);
        if (vm.operation == static_cast<u32>(vm_operation::commit)) {
            assert(!service.committed && vm.protection == static_cast<u32>(vm_protection::read_write));
            if (service.capacity == headroom::commit_failed) return vm_error_resources;
            service.committed = true;
            return 0;
        }
        assert(vm.operation == static_cast<u32>(vm_operation::unmap));
        if (service.capacity == headroom::commit_failed)
            assert(!service.committed && !service.positioned_reads && !service.sequential_reads);
        else
            assert(service.committed && service.closes == 1);
        if (service.fail_unmap_once) {
            service.fail_unmap_once = false;
            return vm_error_busy;
        }
        ++service.releases;
        service.reserved = service.committed = false;
        return 0;
    }
    case sys_ipc_handles: {
        auto* handles = reinterpret_cast<u32*>(first);
        handles[0] = 12;
        handles[1] = 13;
        return 0;
    }
    case 6: return 42;
    case 4:
        assert(first == 12 && third == sizeof(file::request));
        respond(*reinterpret_cast<const file::request*>(second));
        return 0;
    case 5:
        assert(first == 13 && third == sizeof(file::response));
        *reinterpret_cast<file::response*>(second) = service.response;
        return sizeof(file::response);
    case sys_handle_write:
        assert(first == 1);
        return static_cast<i64>(third);
    case sys_process_create:
        assert(service.pinned);
        return child_pid;
    case sys_process_stdio:
        assert(first == child_pid && service.pinned);
        return 0;
    case sys_process_map: {
        assert(first == child_pid && service.pinned);
        // A live snapshot uses the same domain as the child being mapped.
        if (service.capacity == headroom::budget_tight && service.committed) return process_error_resources;
        const auto& page = *reinterpret_cast<const process_page*>(second);
        if (page.address >= process_user_begin && page.address < mapped_end) {
            assert(page.address == process_user_begin + 4096 * service.maps++);
            const bool second = service.split && page.address >= process_user_begin + 8192;
            assert(page.length == 4096 && page.permissions == (map_read | (second ? map_write : map_execute)));
            const auto* bytes = reinterpret_cast<const u8*>(page.source);
            if (service.committed && !service.split && page.address - process_user_begin + 4096 <= image.size())
                assert(bytes == snapshot + (page.address - process_user_begin));
            for (u32 i = 0; i < page.length; ++i) {
                const auto offset = page.address - process_user_begin + i;
                const bool from_file = service.split
                    ? ((offset >= first_begin && offset < first_end) ||
                       (offset >= second_begin && offset < second_end))
                    : offset < image.size();
                assert(bytes[i] == (from_file ? image[offset] : 0));
            }
        }
        return 0;
    }
    case sys_process_start:
        assert(first == child_pid && service.maps == image_pages && service.closes == 1 && !service.pinned);
        assert(!service.reserved && !service.committed && !service.close_failed);
        assert(reinterpret_cast<const process_entry*>(second)->entry == entry);
        service.started = true;
        return 0;
    case sys_process_abort:
        assert(first == child_pid && service.closes == 1 && !service.pinned);
        service.aborted = true;
        return 0;
    default:
        std::fprintf(stderr, "unexpected syscall %llu\n", static_cast<unsigned long long>(number));
        assert(false);
        return -1;
    }
}
}

int main() {
    const char* path = "/fixture.elf";
    const char* args[] = {path};
    for (auto mode : {behavior::positioned, behavior::legacy, behavior::unsupported}) {
        service = {mode};
        assert(xos::sdk::spawn_file(path, 1, args) == child_pid && service.started);
        if (mode == behavior::positioned) {
            assert(service.seeks == 0 && service.positioned_reads > 3);
            assert(service.sequential_reads == 0 && service.cursor == 313);
        } else {
            assert(service.positioned_reads == 1 && service.seeks == 2 + packed_reads);
            assert(service.sequential_reads > service.seeks);
        }

        service = {mode};
        service.maximum_read = file::response_data_size;
        assert(xos::sdk::spawn_file(path, 1, args) == child_pid && service.started);
        // Header, program header, then one continuous sequence per PT_LOAD.
        if (mode == behavior::positioned) assert(service.positioned_reads == 2 + packed_reads);
        else assert(service.positioned_reads == 1 && service.sequential_reads == 2 + packed_reads);

        service = {mode};
        service.split = true;
        image = make_image(true);
        assert(xos::sdk::spawn_file(path, 1, args) == child_pid && service.started);
        image = make_image();

        // The native service can open a pre-existing FAT32 file of UINT32_MAX
        // bytes. Its last byte remains within the positioned offset limit.
        service = {mode};
        service.file_size = 0xffffffffu;
        assert(xos::sdk::spawn_file(path, 1, args) == child_pid && service.started);

        service = {mode};
        xos::execution::launch_diagnostic diagnostic{};
        xos::execution::image_receipt receipt{};
        xos::sdk::spawn_options options{};
        assert(xos::execution::spawn_file_diagnosed_receipt(path, 1, args, options,
                                                          diagnostic, receipt) == child_pid);
        assert(service.started && receipt.size == image.size());
        assert(std::equal(std::begin(receipt.digest), std::end(receipt.digest), expected_digest));
    }
    for (auto mode : {behavior::eof, behavior::premature_eof, behavior::malformed,
                      behavior::malformed_legacy, behavior::later_invalid}) {
        service = {mode};
        assert(xos::sdk::spawn_file(path, 1, args) < 0);
        assert(service.closes == 1 && !service.started && !service.pinned);
        assert(service.seeks == 0 && service.sequential_reads == 0);
        if (mode == behavior::later_invalid || mode == behavior::premature_eof) {
            assert(service.maps == 1 && service.aborted && service.positioned_reads > 1);
        } else {
            assert(service.maps == 0 && !service.aborted && service.positioned_reads == 1);
        }
    }
    execution::image_receipt expected{};
    std::copy(std::begin(expected_digest), std::end(expected_digest), expected.digest);
    expected.size = image.size();
    const auto verified = [&](const execution::image_receipt& receipt) {
        const sdk::spawn_options options{};
        const auto result = execution::spawn_verified_file(path, 1, args, options, receipt);
        assert(!service.pinned && !service.reserved && !service.committed);
        assert(service.opens == 1 && service.closes == 1 && service.releases == service.allocations);
        return result;
    };
    for (auto mode : {behavior::positioned, behavior::legacy, behavior::unsupported}) {
        service = {mode};
        service.maximum_read = file::response_data_size;
        service.allow_snapshot = true;
        assert(verified(expected) == child_pid && service.started && service.releases == 1);
        assert(service.queries == 1 && service.receipt_next == image.size());
        if (mode == behavior::positioned) {
            assert(service.positioned_reads == packed_reads && !service.seeks && service.cursor == 313);
        } else {
            assert(service.positioned_reads == 1 && service.sequential_reads == packed_reads);
        }
        service = {mode};
        service.allow_snapshot = true;
        assert(verified(expected) == child_pid && service.started && service.receipt_next == image.size());
        service = {mode};
        assert(verified(expected) == child_pid && service.started && !service.allocations);
    }
    service = {behavior::positioned};
    service.capacity = headroom::no_domain;
    service.allow_snapshot = true;
    service.maximum_read = file::response_data_size;
    assert(verified(expected) == child_pid && service.started && service.positioned_reads == packed_reads);
    for (auto capacity : {headroom::budget_tight, headroom::budget_overflow, headroom::bad_domain,
                         headroom::budget_denied, headroom::wrong_caller,
                         headroom::unavailable, headroom::wrong_version, headroom::short_header,
                         headroom::nonzero_reserved, headroom::process_full, headroom::reserve_failed,
                         headroom::commit_failed}) {
        service = {behavior::positioned};
        service.capacity = capacity;
        service.allow_snapshot = true;
        service.maximum_read = file::response_data_size;
        assert(verified(expected) == child_pid && service.started && service.queries == 1);
        assert(service.reservations == (capacity == headroom::reserve_failed || capacity == headroom::commit_failed));
        assert(service.allocations == (capacity == headroom::commit_failed));
        assert(service.positioned_reads == 2 * packed_reads + 2 && service.receipt_next == 0);
    }
    service = {behavior::positioned};
    service.capacity = headroom::commit_failed;
    service.allow_snapshot = service.fail_unmap_once = true;
    assert(verified(expected) == vm_error_busy && !service.started && !service.positioned_reads);
    auto changed = expected;
    ++changed.size;
    service = {behavior::positioned};
    service.allow_snapshot = true;
    assert(verified(changed) == process_error_denied && !service.allocations && !service.positioned_reads);
    changed = expected;
    changed.digest[31] ^= 1;
    service = {behavior::positioned};
    service.allow_snapshot = true;
    assert(verified(changed) == process_error_denied && !service.maps && !service.started && service.releases == 1);
    for (auto mode : {behavior::eof, behavior::premature_eof, behavior::malformed,
                      behavior::malformed_legacy, behavior::later_invalid}) {
        service = {mode};
        service.allow_snapshot = true;
        assert(verified(expected) < 0 && !service.started && !service.maps && service.releases == 1);
    }
    for (bool fail_close : {false, true}) {
        service = {behavior::positioned};
        service.allow_snapshot = true;
        service.close_failed = fail_close;
        service.fail_unmap_once = !fail_close;
        assert(verified(expected) < 0 && !service.started && service.aborted && service.releases == 1);
    }
    std::puts("PASS loader positioned reads, ordinary launcher snapshots, capacity fallback, pin and VM recovery");
}
