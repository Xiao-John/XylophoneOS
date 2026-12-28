// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/sdk.hpp>
#include <xos/elf.hpp>
#include "../src/user/loader/image_reader.hpp"
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdio>

namespace {
using namespace xos;
constexpr u32 image_id = 7;
constexpr u64 child_id = 19;
constexpr u64 image_size = 196608 + 123;
constexpr u64 image_pages = (image_size + 4095) / 4096 + 1;
constexpr u64 image_end = process_user_begin + image_pages * 4096;
std::array<u8, image_size> image{};
enum class mode { normal, short_read, eof, oversized, failed, map_failed };
mode behavior;
u32 reads, maps, creates, aborts, starts;
u64 highest_read;
file::response response{};

void reset(mode value = mode::normal) {
    behavior = value;
    reads = maps = creates = aborts = starts = 0;
    highest_read = 0;
}
void put(u32 offset, u64 value, u32 width) {
    for (u32 byte = 0; byte < width; ++byte)
        image[offset + byte] = static_cast<u8>(value >> (8 * byte));
}
}

namespace xos::sdk {
u16 target_elf_machine() { return elf::machine_x86_64; }
i64 syscall(u64 number, u64 first, u64 second, u64 third) {
    switch (number) {
    case sys_image_info: {
        if (first != image_id) return process_error_invalid;
        auto& info = *reinterpret_cast<image_info*>(second);
        info = {};
        info.size = image.size();
        const char name[] = "large-boot";
        std::copy(std::begin(name), std::end(name), info.name);
        return 0;
    }
    case sys_image_read: {
        assert(first == image_id);
        const auto& request = *reinterpret_cast<const image_read_request*>(second);
        assert(request.length > 0 && request.length <= 4096);
        assert(request.offset <= image.size() && request.length <= image.size() - request.offset);
        ++reads;
        highest_read = std::max(highest_read, request.offset + request.length);
        if (request.offset >= 131072) {
            if (behavior == mode::eof) return 0;
            if (behavior == mode::oversized) return request.length + 1;
            if (behavior == mode::failed) return process_error_invalid;
        }
        const u32 amount = behavior == mode::short_read
            ? std::min<u32>(request.length, 257) : request.length;
        std::copy_n(image.data() + request.offset, amount, reinterpret_cast<u8*>(request.destination));
        return amount;
    }
    case sys_process_create:
        ++creates;
        return child_id;
    case sys_process_map: {
        assert(first == child_id);
        const auto& page = *reinterpret_cast<const process_page*>(second);
        if (page.address >= process_user_begin && page.address < image_end) {
            assert(page.address == process_user_begin + 4096 * maps);
            if (behavior == mode::map_failed && maps == 3) return process_error_resources;
            ++maps;
            assert(page.permissions == (map_read | map_execute));
            if (page.address - process_user_begin >= image.size()) {
                // A whole BSS page requests the kernel's zero-filled mapping.
                assert(page.source == 0 && page.length == 0);
                return 0;
            }
            assert(page.length == 4096 && page.source);
            const auto* bytes = reinterpret_cast<const u8*>(page.source);
            for (u32 i = 0; i < 4096; ++i) {
                const u64 offset = page.address - process_user_begin + i;
                assert(bytes[i] == (offset < image.size() ? image[offset] : 0));
            }
        }
        return 0;
    }
    case sys_process_start:
        assert(first == child_id && maps == image_pages);
        assert(reinterpret_cast<const process_entry*>(second)->entry == process_user_begin + 4096);
        ++starts;
        return 0;
    case sys_process_abort:
        assert(first == child_id && starts == 0);
        ++aborts;
        return 0;
    case sys_process_stdio: return 0;
    case sys_ipc_handles:
        reinterpret_cast<u32*>(first)[0] = 12;
        reinterpret_cast<u32*>(first)[1] = 13;
        return 0;
    case 6: return 42;
    case 4: {
        const auto& request = *reinterpret_cast<const file::request*>(second);
        assert(first == 12 && third == sizeof(request));
        assert(request.operation == static_cast<u32>(file::op::cwd_set));
        response = {};
        response.magic = file::response_magic;
        response.version = file::abi_version;
        response.request_id = request.request_id;
        return 0;
    }
    case 5:
        assert(first == 13 && third == sizeof(response));
        *reinterpret_cast<file::response*>(second) = response;
        return sizeof(response);
    case sys_handle_write: return third;
    default:
        std::fprintf(stderr, "unexpected syscall %llu\n", static_cast<unsigned long long>(number));
        assert(false);
        return -1;
    }
}
}

int main() {
    image[0] = 0x7f; image[1] = 'E'; image[2] = 'L'; image[3] = 'F';
    image[4] = 2; image[5] = 1; image[6] = 1;
    put(16, 2, 2); put(18, 62, 2); put(20, 1, 4);
    put(24, process_user_begin + 4096, 8); put(32, 64, 8);
    put(52, 64, 2); put(54, 56, 2); put(56, 1, 2);
    put(64, 1, 4); put(68, map_read | map_execute, 4);
    put(80, process_user_begin, 8); put(96, image.size(), 8);
    put(104, image_pages * 4096, 8); put(112, 4096, 8);
    for (u32 i = 120; i < image.size(); ++i) image[i] = static_cast<u8>(i * 7 + 19);
    const char* args[] = {"large-boot"};
    for (auto behavior : {mode::normal, mode::short_read}) {
        reset(behavior);
        assert(sdk::spawn(image_id, 1, args) == child_id);
        assert(starts == 1 && aborts == 0 && reads > 40 && highest_read == image.size());
        reset(behavior);
        sdk::spawn_options options{};
        assert(sdk::spawn_image_options(image_id, 1, args, options) == child_id);
        assert(starts == 1 && aborts == 0);
    }
    for (auto behavior : {mode::eof, mode::oversized, mode::failed, mode::map_failed}) {
        reset(behavior);
        assert(sdk::spawn(image_id, 1, args) < 0);
        assert(creates == 1 && aborts == 1 && starts == 0);
        assert(maps > 0 && maps < image_pages);
    }
    reset();
    assert(sdk::spawn_buffer("large-buffer", image.data(), image.size(), 1, args) == child_id);
    assert(starts == 1 && reads == 0);
    reset();
    sdk::spawn_options options{};
    assert(sdk::spawn_buffer_options("large-buffer", image.data(), image.size(), 1, args, options) == child_id);
    assert(starts == 1 && reads == 0);
    reset();
    assert(sdk::spawn(0, 1, args) < 0 && creates == 0 && reads == 0);
    loader::boot_image boot{image_id, image.size()};
    loader::memory_image memory{image.data(), image.size()};
    u8 bytes[8]{};
    for (auto read : {loader::boot_read, loader::memory_read}) {
        void* context = read == loader::boot_read ? static_cast<void*>(&boot) : static_cast<void*>(&memory);
        assert(read(context, image.size(), nullptr, 0));
        assert(!read(context, image.size(), bytes, 1));
        assert(!read(context, ~u64{0}, bytes, 8));
        assert(!read(context, 0, nullptr, 1));
        assert(!read(nullptr, 0, bytes, 1));
    }
    assert(reads == 0);
    std::puts("PASS boot and memory ELF >128 KiB, bounded/short reads, zero fill, rollback and overflow");
}
