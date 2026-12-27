// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/execution_domain.hpp>
#include <cassert>
#include <cstdio>
#include <cstring>

namespace ed = xos::execution_domain;
using namespace xos;
alignas(16) static u8 reply[208];
static i64 kernel_result;

namespace xos::sdk {
i64 syscall(u64 number, u64 first, u64 second, u64 third) {
    const auto query = ed::make_request(ed::operation::query_processes);
    assert(number == 128 && first && second && !(second & 15) && !third);
    assert(!std::memcmp(reinterpret_cast<const void*>(first), &query, sizeof(query)));
    std::memcpy(reinterpret_cast<void*>(second), reply, sizeof(reply));
    return kernel_result;
}
}

// Build the wire bytes from the contract, independent of C++ field layout.
static void put(u32 offset, u64 value, u32 width = 4) {
    for (u32 i = 0; i < width; ++i) reply[offset + i] = static_cast<u8>(value >> (8 * i));
}
int main() {
    put(0, 9); put(4, 208); put(16, 1); put(20, 2047); put(24, 16); put(28, 8);
    put(32, 4096, 8); put(40, 65536, 8); put(48, 30000000000ull, 8);
    put(64, 512); put(68, 128); put(72, 1); put(76, 40);
    put(96, 64); put(100, 1); put(112, 768); put(116, 512); put(120, 0xffbf);
    put(128, 144); put(132, 1); put(144, ~u64{0}, 8); put(152, 3);
    put(160, 48); put(164, 2); put(176, 4096); put(180, 1); put(192, 16); put(196, 48);
    ed::information_processes output{};
    assert(ed::available_processes(output) && !std::memcmp(&output, reply, sizeof(reply)));
    const auto valid = output;
    auto reject = [&]() {
        assert(!ed::available_processes(output));
        assert(!std::memcmp(&output, &valid, sizeof(valid)));
    };
    kernel_result = -2;
    reject();
    kernel_result = 0;
    unsigned rejected = 0;
    for (u32 index = 0; index < sizeof(reply); ++index) {
        if (index >= 64 && index < 68) continue; // Configurable system thread capacity.
        for (u32 bit = 0; bit < 8; ++bit) {
            reply[index] ^= static_cast<u8>(1u << bit);
            reject();
            reply[index] ^= static_cast<u8>(1u << bit);
            ++rejected;
        }
    }
    put(64, 0); reject();
    put(64, 1024); assert(ed::available_processes(output));
    std::printf("MWH_PROCESS_PROFILE bit_mutations=%u old_kernel=refused PASS\n", rejected);
}
