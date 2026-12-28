// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Device-side MMIO/DMA model around the unmodified production sound driver.
#include "drivers/virtio_sound.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

using namespace xos;
namespace vs = xos::virtio_sound;
namespace {
u32 assertions = 0;
void require(bool condition, const char* message) {
    ++assertions;
    if (!condition) { std::fprintf(stderr, "FAIL %s\n", message); std::exit(1); }
}
struct model {
    alignas(4096) u8 registers[16384]{};
    alignas(4096) u8 memory[vs::dma_bytes]{};
    u8 queue_registers[4][32]{};
    u32 configuration[64]{};
    u16 offered[4]{}, completed[4]{};
    u32 selected = 0, feature_select = 0, accepted_select = 0, accepted[2]{};
    u64 time = 1000, physical = 0x600000;
    u32 resets = 0, allocations = 0, closes = 0, quarantines = 0, controls = 0, starts = 0, packets = 0;
    u32 high_features = 1, formats = 1u << 5;
    bool closed = false, missing = false, refuse_reset = false, stall_control = false;
    bool complete_on_wait = false;
    u8 captured[vs::hardware_periods][vs::period_bytes]{};
    model() {
        configuration[0] = 0x10591af4; configuration[1] = 0x00100000;
        configuration[2] = 0x04010000; configuration[0x34 / 4] = 0x40;
        capability(0x40, 0x50, 1, 16, 0, 56);
        capability(0x50, 0x64, 2, 20, 4096, 64); configuration[0x60 / 4] = 4;
        capability(0x64, 0x74, 3, 16, 8192, 1);
        capability(0x74, 0, 4, 16, 12288, 12);
        put(18, 2, 4); put(12288 + 4, 4, 1);
        reset_queues();
    }
    void capability(u32 offset, u32 next, u32 kind, u32 length, u32 start, u32 bytes) {
        configuration[offset / 4] = 9 | (next << 8) | (length << 16) | (kind << 24);
        configuration[offset / 4 + 1] = 0;
        configuration[offset / 4 + 2] = start; configuration[offset / 4 + 3] = bytes;
    }
    u64 queue_get(u32 index, u32 offset, u32 bytes) const {
        require(index < 4 && offset >= 24 && offset + bytes <= 56, "queue register bounds");
        u64 value = 0; std::memcpy(&value, queue_registers[index] + (offset - 24), bytes); return value;
    }
    void queue_put(u32 index, u32 offset, u32 bytes, u64 value) {
        require(index < 4 && offset >= 24 && offset + bytes <= 56, "queue write bounds");
        std::memcpy(queue_registers[index] + (offset - 24), &value, bytes);
    }
    void reset_queues() {
        std::memset(queue_registers, 0, sizeof(queue_registers));
        for (u32 i = 0; i < 4; ++i) {
            queue_put(i, 24, 2, vs::queue_size); queue_put(i, 30, 2, i * 2);
            offered[i] = completed[i] = 0;
        }
    }
    u64 get(u64 offset, u32 bytes) const {
        require(offset <= sizeof(registers) && bytes <= sizeof(registers) - offset, "MMIO read bounds");
        if (offset >= 24 && offset + bytes <= 56) return queue_get(selected, u32(offset), bytes);
        u64 value = 0; std::memcpy(&value, registers + offset, bytes); return value;
    }
    void put(u64 offset, u32 bytes, u64 value) {
        require(offset <= sizeof(registers) && bytes <= sizeof(registers) - offset, "MMIO write bounds");
        if (offset >= 24 && offset + bytes <= 56) { queue_put(selected, u32(offset), bytes, value); return; }
        std::memcpy(registers + offset, &value, bytes);
    }
    u8* dma(u64 address, u32 bytes) {
        require(address >= physical && address - physical <= sizeof(memory) &&
                bytes <= sizeof(memory) - (address - physical), "physical DMA bounds");
        return memory + (address - physical);
    }
    vs::descriptor* descriptors(u32 index) { return reinterpret_cast<vs::descriptor*>(memory + index * 4096); }
    void complete(u32 queue, u32 head, u32 length) {
        auto* used = reinterpret_cast<vs::used_element*>(memory + queue * 4096 + vs::used_offset + 4);
        used[completed[queue] % vs::queue_size] = {head, length};
        *reinterpret_cast<u16*>(memory + queue * 4096 + vs::used_offset + 2) = ++completed[queue];
    }
    void finish_tx(u32 head, u32 reported_head = ~u32{0}, u32 length = 8, u32 status = 0x8000) {
        require(head == 0 || head == 3, "fixture TX head");
        auto* reply = dma(descriptors(2)[head + 2].address, 8);
        std::memcpy(reply, &status, 4);
        complete(2, reported_head == ~u32{0} ? head : reported_head, length);
    }
    void command(u32 head) {
        ++controls;
        require(head == 0, "control descriptor head");
        auto* chain = descriptors(0);
        require(chain[0].flags == 1 && chain[0].next == 1 && chain[1].flags == 2,
                "control descriptor directions");
        auto* request = dma(chain[0].address, chain[0].length);
        auto* reply = dma(chain[1].address, chain[1].length);
        u32 code = 0; std::memcpy(&code, request, 4);
        if (stall_control) return;
        std::memset(reply, 0, chain[1].length);
        const u32 status = 0x8000; std::memcpy(reply, &status, 4);
        if (code == 0x100) {
            const u32 expected[]{0x100, 0, 1, 32};
            require(chain[0].length == sizeof(expected) && !std::memcmp(request, expected, sizeof(expected)) &&
                    chain[1].length == 36, "inspect one real stream");
            const u64 format = formats, rate = 1ull << 7;
            std::memcpy(reply + 12, &format, 8); std::memcpy(reply + 20, &rate, 8);
            reply[28] = 0; reply[29] = 1; reply[30] = 2;
        } else if (code == 0x101) {
            const u32 expected[]{0x101, 0, vs::hardware_periods * vs::period_bytes, vs::period_bytes, 0};
            require(chain[0].length == 24 && !std::memcmp(request, expected, sizeof(expected)) &&
                    request[20] == 2 && request[21] == 5 && request[22] == 7 && !request[23],
                    "fixed PCM format and bounded two-period buffer");
        } else {
            require((code == 0x102 || code == 0x104) && chain[0].length == 8 &&
                    *reinterpret_cast<u32*>(request + 4) == 0, "prepare or start selected stream");
            if (code == 0x104) ++starts;
        }
        complete(0, head, chain[1].length);
    }
    void notify(u32 index) {
        require(index < 4 && get(20, 1) == 15 && queue_get(index, 28, 2) == 1,
                "DRIVER_OK and queue enabled before notification");
        require(queue_get(index, 32, 8) == physical + index * 4096 &&
                queue_get(index, 40, 8) == physical + index * 4096 + vs::available_offset &&
                queue_get(index, 48, 8) == physical + index * 4096 + vs::used_offset,
                "device receives physical ring addresses");
        require(accepted[1] == 1 && accepted[0] == 0, "only VERSION_1 negotiated");
        auto* available = reinterpret_cast<u16*>(memory + index * 4096 + vs::available_offset);
        require(available[0] == 1 && u16(available[1] - offered[index]) <= vs::queue_size,
                "bounded suppressed-interrupt available ring");
        while (offered[index] != available[1]) {
            const u16 head = available[2 + offered[index] % vs::queue_size]; ++offered[index];
            if (index == 0) command(head);
            else if (index == 1) {
                require(head < vs::queue_size && descriptors(1)[head].flags == 2 &&
                        descriptors(1)[head].length == 8, "writable event buffers");
            } else if (index == 2) {
                require(head == 0 || head == 3, "bounded independent PCM heads");
                auto* chain = descriptors(2);
                require(chain[head].flags == 1 && chain[head].length == 4 && chain[head].next == head + 1 &&
                        chain[head + 1].flags == 1 && chain[head + 1].length == vs::period_bytes &&
                        chain[head + 1].next == head + 2 && chain[head + 2].flags == 2 &&
                        chain[head + 2].length == 8, "PCM request/data/status chain");
                require(*reinterpret_cast<u32*>(dma(chain[head].address, 4)) == 0, "PCM stream identity");
                std::memcpy(captured[head / 3], dma(chain[head + 1].address, vs::period_bytes), vs::period_bytes);
                ++packets;
            } else require(false, "capture queue must not receive playback data");
        }
    }
    static i64 control(void* context, device_operation op, u64 token, const void* input, u32 bytes, device_output* out) {
        auto& m = *static_cast<model*>(context);
        require(token == 7 && !m.closed, "existing grant lifetime");
        if (op == device_operation::close) {
            ++m.closes; m.closed = true;
            if (m.missing || m.get(20, 1) != 0) { ++m.quarantines; return device_unknown; }
            return 0;
        }
        if (m.missing) return device_no_device;
        if (op == device_operation::query) {
            require(bytes == sizeof(device_resource_input) && out, "query shape");
            const auto index = static_cast<const device_resource_input*>(input)->index;
            if (index >= device_configuration_index && index < device_configuration_index + 64)
                out->attributes = u64(m.configuration[index - device_configuration_index]) << 32;
            else if (!index) { out->length = sizeof(m.registers); out->attributes = device_attribute_mmio; }
            else return device_no_device;
            return 0;
        }
        if (op == device_operation::map) {
            const auto& value = *static_cast<const device_map_input*>(input);
            require(bytes == sizeof(value) && !value.index && !(value.offset & 4095) &&
                    value.offset <= sizeof(m.registers) && value.length <= sizeof(m.registers) - value.offset,
                    "bounded page-aligned MMIO mapping");
            out->address = reinterpret_cast<u64>(m.registers + value.offset); out->length = value.length; return 0;
        }
        if (op == device_operation::dma_alloc) {
            const auto& value = *static_cast<const device_dma_input*>(input);
            require(bytes == sizeof(value) && value.length == vs::dma_bytes && value.alignment == 4096 &&
                    value.direction == device_dma_direction::bidirectional && m.resets && !m.get(20, 1),
                    "reset before bounded DMA allocation");
            ++m.allocations; out->address = reinterpret_cast<u64>(m.memory);
            out->offset = m.physical; out->length = sizeof(m.memory); return 0;
        }
        require(false, "no unexpected grant or unsafe individual DMA release"); return device_invalid;
    }
    static u64 now(void* context) { return static_cast<model*>(context)->time; }
    static void wait(void* context) {
        auto& m = *static_cast<model*>(context); m.time += 100000000;
        if (m.complete_on_wait) {
            m.complete_on_wait = false;
            for (u32 slot = 0; slot < vs::hardware_periods; ++slot)
                if (m.descriptors(2)[slot * 3 + 2].length) m.finish_tx(slot * 3);
        }
    }
    static u64 read(void* context, u64 address, u32 bytes) {
        auto& m = *static_cast<model*>(context); require(!m.closed && !m.missing, "live MMIO read");
        const u64 offset = address - reinterpret_cast<u64>(m.registers);
        if (offset == 4) return m.feature_select ? m.high_features : 0;
        return m.get(offset, bytes);
    }
    static void write(void* context, u64 address, u32 bytes, u64 value) {
        auto& m = *static_cast<model*>(context); require(!m.closed && !m.missing, "live MMIO write");
        const u64 offset = address - reinterpret_cast<u64>(m.registers);
        if (offset == 0) m.feature_select = u32(value);
        else if (offset == 8) m.accepted_select = u32(value);
        else if (offset == 12) { require(m.accepted_select < 2, "feature selector"); m.accepted[m.accepted_select] = u32(value); }
        else if (offset == 22) { require(value < 4, "queue selector"); m.selected = u32(value); }
        else if (offset == 20 && !value) {
            ++m.resets;
            if (m.refuse_reset && m.resets > 1) return;
            m.reset_queues(); m.put(20, 1, 0); return;
        }
        m.put(offset, bytes, value);
        if (offset >= 4096 && offset < 4160) {
            require(value < 4 && offset == 4096 + m.queue_get(u32(value), 30, 2) * 4, "notify offset");
            m.notify(u32(value));
        }
    }
    vs::transport transport() { return {this, control, now, wait, read, write}; }
};

void successful_stream() {
    model m; vs::driver driver;
    require(driver.open(m.transport(), 7) == 0 && driver.ready() && m.controls == 3, "discover/inspect/prepare");
    require(driver.open(m.transport(), 7) == device_busy, "duplicate open");
    u8 first[vs::period_bytes]{}, second[vs::period_bytes]{};
    for (u32 i = 0; i < vs::period_bytes; ++i) { first[i] = u8(i * 13); second[i] = u8(i * 7 + 9); }
    require(driver.submit(nullptr, vs::period_frames) == device_invalid &&
            driver.submit(first, vs::period_frames - 1) == device_invalid, "fixed period rejects invalid writes");
    require(driver.submit(first, vs::period_frames) == 0 && driver.submit(second, vs::period_frames) == 0,
            "two periods admitted");
    require(m.starts == 1 && m.packets == 2 && !std::memcmp(first, m.captured[0], sizeof(first)) &&
            !std::memcmp(second, m.captured[1], sizeof(second)), "actual PCM bytes reach distinct DMA chains");
    require(driver.submit(first, vs::period_frames) == device_busy && driver.in_flight() == 2,
            "third period backpressured");
    m.finish_tx(3);
    require(driver.poll() == 0 && driver.consumed_frames() == 0 && driver.in_flight() == 2,
            "later completion cannot move consumption frontier");
    require(driver.drain(m.time) == device_timeout && driver.ready(), "drain waits for older period");
    require(driver.submit(first, vs::period_frames) == device_busy, "later completed slot not reused early");
    m.finish_tx(0);
    require(driver.drain(m.time) == 0 && driver.consumed_frames() == 960 && !driver.in_flight(),
            "ordered consumption after both complete");
    m.complete(1, 2, 8);
    require(driver.poll() == 0 && m.offered[1] == vs::queue_size + 1, "event buffer recycled");
    require(driver.submit(second, vs::period_frames) == 0, "reclaimed slot reused");
    m.finish_tx(0);
    require(driver.drain(m.time + 1) == 0 && driver.consumed_frames() == 1440 && driver.submitted_frames() == 1440,
            "reused slot has fresh frontier");
    require(driver.close() == 0 && m.closes == 1 && !m.quarantines && m.allocations == 1,
            "reset and close release single bounded DMA object");
    require(driver.close() == 0 && driver.submit(first, vs::period_frames) == device_closed && m.closes == 1,
            "idempotent close and no stale submission");
}
void rejected_profiles() {
    for (u32 kind = 0; kind < 3; ++kind) {
        model m; vs::driver driver;
        if (kind == 0) m.high_features = 0;
        if (kind == 1) m.formats = 0;
        if (kind == 2) m.configuration[0x74 / 4] |= 0x7400;
        require(driver.open(m.transport(), 7) != 0 && !driver.ready() && m.closes == 1,
                "unsupported version/format or capability loop closes grant");
    }
}
void invalid_completions() {
    for (u32 kind = 0; kind < 5; ++kind) {
        model m; vs::driver driver; u8 data[vs::period_bytes]{};
        require(driver.open(m.transport(), 7) == 0 && driver.submit(data, vs::period_frames) == 0,
                "completion failure setup");
        m.finish_tx(0, kind == 0 ? 2u : 0u, kind == 1 ? 7u : 8u, kind == 4 ? 0x8003u : 0x8000u);
        if (kind == 2) m.finish_tx(0);
        if (kind == 3) { m.finish_tx(0); m.finish_tx(0); }
        require(driver.poll() == (kind == 4 ? device_io : device_unknown) && !driver.ready() && m.closes == 1,
                "bad id/length/duplicate/index/status fails closed");
        require(driver.open(m.transport(), 7) == device_closed && driver.consumed_frames() == 0,
                "failed queue cannot silently retry or report consumption");
    }
}
void bounded_failures() {
    for (bool refuses : {false, true}) {
        model m; vs::driver driver; m.stall_control = true; m.refuse_reset = refuses;
        require(driver.open(m.transport(), 7) == device_unknown && !driver.ready() &&
                m.time <= 2000001000ull && m.closes == 1 && m.quarantines == u32(refuses),
                "control timeout bounded; reset refusal quarantines");
    }
    model m; vs::driver driver; u8 data[vs::period_bytes]{};
    require(driver.open(m.transport(), 7) == 0 && driver.submit(data, vs::period_frames) == 0,
            "device loss setup");
    m.missing = true;
    require(driver.poll() == device_unknown && !driver.ready() && m.closes == 1 && m.quarantines == 1,
            "device disappearance closes without unsafe MMIO or invented consumption");
}
}
int main() {
    successful_stream(); rejected_profiles(); invalid_completions(); bounded_failures();
    std::printf("VIRTIO_SOUND_HOST_PASS assertions=%u\n", assertions);
}
