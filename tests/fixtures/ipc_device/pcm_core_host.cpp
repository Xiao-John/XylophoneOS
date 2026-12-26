// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "../../../src/user/audio/pcm_core.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>

using namespace xos;
using namespace xos::pcm;
namespace {
void admission_lifecycle() {
    constexpr u64 attached_at = 1000;
    service_core bounded;
    bounded.initialize(77);
    constexpr u64 root = 400;
    for (u32 i = 0; i < sessions_per_domain; ++i) {
        const u64 domains[]{root, 500 + i};
        assert(bounded.attach(200 + i, attached_at, domains, 2) == i);
    }
    const u64 escaped[]{root, 900};
    assert(bounded.attach(300, attached_at, escaped, 2) == resources);
    constexpr u64 independent = 401;
    assert(bounded.attach(301, attached_at, &independent, 1) == sessions_per_domain);
    const u64 reversed[]{900, root};
    assert(bounded.attach(302, attached_at, reversed, 2) == invalid);

    // A denied pre-handshake request must not extend the short admission lease.
    message request{}, reply{};
    request.revision = version; request.action = operation::status; request.sequence = 1;
    request.deadline = attached_at + handshake_timeout_ns + 1000;
    assert(bounded.dispatch(0, request, header_bytes,
                            attached_at + handshake_timeout_ns - 1, reply));
    assert(reply.result == denied);
    request.action = operation::information; request.sequence = 2; request.frames = 1;
    assert(bounded.dispatch(0, request, header_bytes,
                            attached_at + handshake_timeout_ns - 1, reply));
    assert(reply.result == invalid);
    bounded.expire(attached_at + handshake_timeout_ns - 1);
    assert(bounded.alive(0) && bounded.alive(sessions_per_domain));
    bounded.expire(attached_at + handshake_timeout_ns);
    assert(!bounded.alive(0) && !bounded.alive(sessions_per_domain));

    service_core unbudgeted;
    unbudgeted.initialize(77);
    for (u32 i = 0; i < sessions_per_domain; ++i)
        assert(unbudgeted.attach(600 + i, attached_at) == i);
    assert(unbudgeted.attach(700, attached_at) == resources);

    service_core leased;
    leased.initialize(77);
    assert(leased.attach(800, attached_at, &independent, 1) == 0);
    request = {}; request.revision = version; request.action = operation::information;
    request.sequence = 1; request.deadline = attached_at + 1000;
    assert(leased.dispatch(0, request, header_bytes, attached_at, reply) && !reply.result);
    const u64 generation = reply.object;
    const u64 refresh = attached_at + idle_ns - 1;
    leased.expire(refresh);
    assert(leased.alive(0));
    request = {}; request.revision = version; request.action = operation::status;
    request.sequence = 2; request.object = generation; request.deadline = refresh + 1000;
    assert(leased.dispatch(0, request, header_bytes, refresh, reply) && !reply.result);
    leased.expire(refresh + idle_ns - 1);
    assert(leased.alive(0));
    leased.expire(refresh + idle_ns);
    assert(!leased.alive(0));
}

struct fixture {
    service_core core;
    u64 sequences[session_slots]{}, generations[session_slots]{};
    message input{}, output{};
    fixture() {
        core.initialize(77);
        for (u32 i = 0; i < max_sessions; ++i) {
            const u64 domain = 1000 + i;
            assert(core.attach(100 + i, 1, &domain, 1) == i);
        }
        assert(core.attach(200, 1) == resources);
        assert(core.attach(100, 1) == resources);
        assert(core.attach(77, 1) == max_sessions);
        for (u32 i = 0; i < session_slots; ++i) {
            send(i, operation::information);
            assert(!output.result && output.frames == sizeof(snapshot));
            generations[i] = output.object;
        }
    }
    i64 send(u32 slot, operation action, u32 count = 0, i32 sample = 0, const u8* samples = nullptr) {
        input = {}; input.revision = version; input.action = action;
        input.sequence = ++sequences[slot]; input.deadline = 1000000000;
        input.object = generations[slot];
        if (action == operation::write) {
            input.frames = count; input.rate = sample_rate; input.channel_count = channels; input.format = format_s16le;
            assert(count <= payload_bytes / frame_bytes);
            if (samples) {
                std::memcpy(input.data, samples, count * frame_bytes);
            } else {
                for (u32 offset = 0; offset < count * frame_bytes; offset += 2) {
                    input.data[offset] = u8(sample);
                    input.data[offset + 1] = u8(u16(sample) >> 8);
                }
            }
        }
        assert(core.dispatch(slot, input, header_bytes + count * frame_bytes, 1, output));
        return output.result;
    }
    snapshot status(u32 slot) {
        assert(send(slot, operation::status) == 0);
        snapshot value{}; std::memcpy(&value, output.data, sizeof(value)); return value;
    }
};

void wrapped_playback() {
    fixture f;
    u8 output[480 * frame_bytes], pattern[payload_bytes];
    for (u32 i = 0; i < sizeof(pattern); ++i) pattern[i] = u8(i * 97 + i / 256);
    assert(f.send(2, operation::write, 960, 1000) == 960);
    assert(f.send(2, operation::write, 960, 1000) == 960);
    const u8 left_and_right[]{0x18, 0xfc, 0xff, 0x7f}; // -1000 and 32767.
    assert(f.send(1, operation::write, 1, 0, left_and_right) == 1);
    assert(f.core.render(output, 480, 480));
    assert(output[0] == 0 && output[1] == 0 && output[2] == 0xff && output[3] == 0x7f);
    assert(output[4] == 0xe8 && output[5] == 3 && output[6] == 0xe8 && output[7] == 3);
    f.core.complete(480);

    // The short write straddles the ring boundary (128 frames, then 480).
    // Slot one stays active but contributes silence for the remaining periods.
    assert(f.send(2, operation::write, 960, 0, pattern) == 608);
    assert(f.send(2, operation::write, 1) == would_block);
    for (u32 end = 960; end <= 1920; end += 480) {
        assert(f.core.render(output, 480, end));
        for (u32 i = 0; i < sizeof(output); i += 2)
            assert(output[i] == 0xe8 && output[i + 1] == 3);
        f.core.complete(end);
    }
    assert(f.core.render(output, 480, 2400));
    assert(!std::memcmp(output, pattern, sizeof(output)));
    assert(f.core.render(output, 480, 2880));
    assert(!std::memcmp(output, pattern + sizeof(output), 128 * frame_bytes));
    for (u32 i = 128 * frame_bytes; i < sizeof(output); ++i) assert(output[i] == 0);
    assert(f.status(2).consumed == 1920 && f.send(2, operation::drain) == would_block);
    f.core.complete(2880);
    std::memset(output, 0xff, sizeof(output));
    assert(f.core.render(output, 480, 3360));
    for (u8 byte : output) assert(byte == 0);
    f.core.complete(3360);
    const auto status = f.status(2);
    assert(status.accepted == 2528 && status.submitted == 2528 && status.consumed == 2528);
    assert(status.underruns == 2 && f.status(1).underruns == 7);
    assert(f.send(2, operation::drain) == 0 && f.send(1, operation::cancel) == 0);
    assert(!f.core.render(output, 480, 3840));

    // Sum every contributor before clipping, even with all slots occupied.
    for (u32 slot = 0; slot < max_sessions; ++slot)
        assert(f.send(slot, operation::write, 480, slot < 2 ? 30000 : -30000) == 480);
    std::memset(output, 0xff, sizeof(output));
    assert(f.core.render(output, 480, 3840));
    for (u8 byte : output) assert(byte == 0);
    f.core.complete(3840);
    for (u32 slot = 0; slot < max_sessions; ++slot) assert(f.send(slot, operation::drain) == 0);
}
}
int main() {
    admission_lifecycle();
    wrapped_playback();
    fixture f;
    assert(f.send(0, operation::write, 960, 1000) == 960);
    assert(f.send(0, operation::write, 960, 1000) == 960);
    assert(f.send(0, operation::write, 960, 1000) == 128);
    assert(f.send(0, operation::write, 1) == would_block);
    assert(f.send(1, operation::write, 960, 2000) == 960);
    assert(f.send(max_sessions, operation::write, 1) == denied);
    u8 mixed[480 * frame_bytes]{};
    assert(f.core.render(mixed, 480, 480));
    for (u32 i = 0; i < sizeof(mixed); i += 2) assert((u32(mixed[i]) | (u32(mixed[i + 1]) << 8)) == 3000);
    assert(f.status(0).accepted == 2048 && f.status(0).submitted == 480 && f.status(0).consumed == 0);
    assert(f.send(0, operation::drain) == would_block);
    assert(f.core.render(mixed, 480, 960));
    assert(!f.core.render(mixed, 480, 1440));
    f.core.complete(480);
    assert(f.status(0).consumed == 480 && f.status(1).consumed == 480);
    const auto old_generation = f.generations[0];
    f.core.detach(0);
    constexpr u64 replacement_domain = 1000;
    assert(f.core.attach(100, 1, &replacement_domain, 1) == 0);
    f.generations[0] = 0; f.sequences[0] = 0;
    assert(f.send(0, operation::information) == 0);
    f.generations[0] = f.output.object;
    assert(f.generations[0] != old_generation);
    f.core.complete(960);
    assert(f.status(0).accepted == 0 && f.status(0).consumed == 0);
    assert(f.send(1, operation::drain) == 0 && f.status(1).consumed == 960);
    assert(!f.core.render(mixed, 480, 1440));

    assert(f.send(2, operation::write, 480, 30000) == 480);
    assert(f.send(3, operation::write, 480, 30000) == 480);
    assert(f.core.render(mixed, 480, 1440));
    for (u32 i = 0; i < sizeof(mixed); i += 2) assert(mixed[i] == 0xff && mixed[i + 1] == 0x7f);
    f.core.complete(1440);
    assert(f.send(2, operation::cancel) == 0 && f.send(3, operation::cancel) == 0);
    assert(f.send(2, operation::write, 480, -30000) == 480);
    assert(f.send(3, operation::write, 480, -30000) == 480);
    assert(f.core.render(mixed, 480, 1920));
    for (u32 i = 0; i < sizeof(mixed); i += 2) assert(mixed[i] == 0 && mixed[i + 1] == 0x80);
    f.core.complete(1920);
    assert(f.send(2, operation::drain) == 0 && f.send(3, operation::drain) == 0);
    assert(f.send(0, operation::write, 10, 1234) == 10);
    assert(f.core.render(mixed, 480, 2400));
    for (u32 i = 10 * frame_bytes; i < sizeof(mixed); ++i) assert(mixed[i] == 0);
    assert(f.status(0).underruns == 1);
    f.core.complete(2400);
    assert(f.send(0, operation::write, 960, 4321) == 960);
    assert(f.send(0, operation::cancel) == 0);
    assert(f.status(0).cancelled == 960 && f.send(0, operation::drain) == 0);
    assert(!f.core.render(mixed, 480, 2880));

    f.send(1, operation::write, 1);
    f.input.sequence = ++f.sequences[1]; f.input.deadline = 10;
    assert(f.core.dispatch(1, f.input, header_bytes + frame_bytes, 10, f.output));
    assert(f.output.result == timeout);
    f.input.sequence = ++f.sequences[1]; f.input.deadline = 1000000000; f.input.object = old_generation;
    assert(f.core.dispatch(1, f.input, header_bytes + frame_bytes, 11, f.output));
    assert(f.output.result == denied);
    f.input.sequence = ++f.sequences[1]; f.input.object = f.generations[1]; f.input.rate = 44100;
    assert(f.core.dispatch(1, f.input, header_bytes + frame_bytes, 11, f.output));
    assert(f.output.result == unsupported);
    assert(f.send(1, operation::stop) == denied && !f.core.stopping());
    assert(f.send(max_sessions, operation::stop) == 0 && f.core.stopping());
    assert(!f.core.render(mixed, 480, 2880));
    for (u32 i = 0; i < session_slots; ++i) f.core.detach(i);
    assert(f.core.session_count() == 0);
    std::puts("PCM_CORE_HOST_PASS admission domain_quota leases isolation mixing clipping silence drain cancel reuse authority");
}
