// SPDX-License-Identifier: Apache-2.0
#include "../../../src/user/audio/pcm_core.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>

using namespace xos;
using namespace xos::pcm;
namespace {
struct fixture {
    service_core core;
    u64 sequences[session_slots]{}, generations[session_slots]{};
    message input{}, output{};
    fixture() {
        core.initialize(77);
        for (u32 i = 0; i < max_sessions; ++i) assert(core.attach(100 + i) == i);
        assert(core.attach(200) == resources);
        assert(core.attach(100) == resources);
        assert(core.attach(77) == max_sessions);
        for (u32 i = 0; i < session_slots; ++i) {
            send(i, operation::information);
            assert(!output.result && output.frames == sizeof(snapshot));
            generations[i] = output.object;
        }
    }
    i64 send(u32 slot, operation action, u32 count = 0, i32 sample = 0) {
        input = {}; input.revision = version; input.action = action;
        input.sequence = ++sequences[slot]; input.deadline = 1000000000;
        input.object = generations[slot];
        if (action == operation::write) {
            input.frames = count; input.rate = sample_rate; input.channel_count = channels; input.format = format_s16le;
            for (u32 frame = 0; frame < count; ++frame) for (u32 channel = 0; channel < channels; ++channel) {
                const u16 encoded = u16(sample);
                input.data[frame * frame_bytes + channel * 2] = u8(encoded);
                input.data[frame * frame_bytes + channel * 2 + 1] = u8(encoded >> 8);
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
}
int main() {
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
    assert(f.core.attach(100) == 0);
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
    std::puts("PCM_CORE_HOST_PASS admission isolation mixing clipping silence drain cancel reuse authority");
}
