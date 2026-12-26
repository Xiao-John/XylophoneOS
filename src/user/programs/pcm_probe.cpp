// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/pcm_client.hpp>

namespace {
using namespace xos;
bool number(const char* text, u64& value) {
    value = 0;
    if (!text || !*text) return false;
    for (; *text; ++text) {
        if (*text < '0' || *text > '9' || value > (~u64{0} - u64(*text - '0')) / 10) return false;
        value = value * 10 + u64(*text - '0');
    }
    return true;
}
}
extern "C" int xos_user_main(const xos::startup_info* startup) {
    using namespace xos;
    const auto* argv = reinterpret_cast<const char* const*>(startup->argv);
    u64 service = 0, milliseconds = 400;
    if (startup->argc < 2 || startup->argc > 3 || !number(argv[1], service) ||
        (startup->argc == 3 && !number(argv[2], milliseconds)) || !milliseconds || milliseconds > 5000) return 2;
    pcm::session_client client;
    i64 result = client.connect(service);
    const i64 clock = sdk::syscall(sys_clock_monotonic);
    if (result || clock < 0) { sdk::print("PCM_CONNECT_FAIL\n"); return 3; }
    const u64 deadline = u64(clock) + milliseconds * 1000000ull + 3000000000ull;
    const u64 total = milliseconds * pcm::sample_rate / 1000;
    u64 sent = 0;
    u8 frames[pcm::payload_bytes]{};
    while (sent < total) {
        const u32 count = total - sent < pcm::payload_bytes / pcm::frame_bytes ? u32(total - sent) : pcm::payload_bytes / pcm::frame_bytes;
        for (u32 i = 0; i < count; ++i) {
            const u16 sample = u16(((sent + i) / 48) & 1 ? 4000 : -4000);
            frames[i * 4] = frames[i * 4 + 2] = u8(sample);
            frames[i * 4 + 1] = frames[i * 4 + 3] = u8(sample >> 8);
        }
        result = client.write(frames, count, deadline);
        if (result > 0) sent += u64(result);
        else if (result == pcm::would_block) {
            const i64 current = sdk::syscall(sys_clock_monotonic);
            if (current < 0 || u64(current) >= deadline) { result = pcm::timeout; break; }
            (void)sdk::syscall(sys_sleep_until, u64(current) + 1000000);
        } else break;
    }
    if (sent == total) result = client.drain(deadline);
    pcm::snapshot snapshot{};
    if (!result) result = client.status(snapshot, deadline);
    if (!result && (snapshot.accepted != total || snapshot.consumed != total || snapshot.cancelled)) result = pcm::io;
    if (!result) result = client.close(deadline);
    sdk::print(result ? "PCM_PROBE_FAIL result=" : "PCM_PROBE_PASS frames=");
    if (result) sdk::signed_decimal(result); else sdk::decimal(total);
    sdk::print(" underruns="); sdk::decimal(snapshot.underruns); sdk::print("\n");
    return result ? 4 : 0;
}
