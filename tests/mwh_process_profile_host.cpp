// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/execution_domain.hpp>
#include <cassert>
#include <cstdio>
#include <cstring>

namespace ed = xos::execution_domain;
using namespace xos;
alignas(16) static u8 reply[240];
static i64 kernel_result;
static ed::operation operation;
static u32 reply_bytes;

namespace xos::sdk {
i64 syscall(u64 number, u64 first, u64 second, u64 third) {
    const auto query = ed::make_request(operation);
    assert(number == 128 && first && second && !(second & 15) && !third);
    assert(!std::memcmp(reinterpret_cast<const void*>(first), &query, sizeof(query)));
    std::memcpy(reinterpret_cast<void*>(second), reply, reply_bytes);
    return kernel_result;
}
}

// Build the wire bytes from the contract, independent of C++ field layout.
static void put(u32 offset, u64 value, u32 width = 4) {
    for (u32 i = 0; i < width; ++i) reply[offset + i] = static_cast<u8>(value >> (8 * i));
}
template<class Profile>
static void check(bool (*available)(Profile&), u32 version) {
    operation = version == 11 ? ed::operation::query_process_views :
                version == 10 ? ed::operation::query_images : ed::operation::query_processes;
    reply_bytes = version == 11 ? 240 : version == 10 ? 224 : 208;
    put(0, version); put(4, reply_bytes); put(16, 1); put(20, version == 11 ? 8191 : version == 10 ? 4095 : 2047);
    put(24, 16); put(28, 8);
    put(32, 4096, 8); put(40, 65536, 8); put(48, 30000000000ull, 8);
    put(64, 512); put(68, 128); put(72, 1); put(76, 40);
    put(96, 64); put(100, 1); put(112, 768); put(116, 512); put(120, 0xffbf);
    put(128, 144); put(132, 1); put(144, ~u64{0}, 8); put(152, 3);
    put(160, 48); put(164, 2); put(176, 4096); put(180, 1); put(192, 16); put(196, 48);
    if (version >= 10) { put(208, 24); put(212, 4); }
    if (version >= 11) { put(224, 16); put(228, 16); }
    Profile output{};
    assert(available(output) && !std::memcmp(&output, reply, reply_bytes));
    const auto valid = output;
    auto reject = [&]() {
        assert(!available(output));
        assert(!std::memcmp(&output, &valid, sizeof(valid)));
    };
    kernel_result = -2;
    reject();
    kernel_result = 0;
    unsigned rejected = 0;
    for (u32 index = 0; index < reply_bytes; ++index) {
        if (index >= 64 && index < 68) continue; // Configurable system thread capacity.
        for (u32 bit = 0; bit < 8; ++bit) {
            reply[index] ^= static_cast<u8>(1u << bit);
            reject();
            reply[index] ^= static_cast<u8>(1u << bit);
            ++rejected;
        }
    }
    put(64, 0); reject();
    put(64, 1024); assert(available(output));
    std::printf("MWH_%s_PROFILE bit_mutations=%u old_kernel=refused PASS\n",
                version == 11 ? "PROCESS_VIEW" : version == 10 ? "IMAGE" : "PROCESS", rejected);
}
int main() {
    check(ed::available_processes, 9);
    check(ed::available_images, 10);
    check(ed::available_process_views, 11);
}
