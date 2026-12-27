// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "virtio_console_queue.hpp"
#include <xos/device.hpp>
#include <xos/thread_abi.hpp>

namespace xos::virtio_console {
namespace {
constexpr u64 timeout_ns = 1000000000;
struct window { u64 address; u32 length; };
struct port {
    u64 grant;
    window common, notify;
    u32 multiplier, doorbell[2];
    queue rx, tx;
};
port console;

u64 now() { return static_cast<u64>(sdk::syscall(sys_clock_monotonic)); }
bool rest() { return sdk::syscall(sys_sleep_until, now() + thread_tick_ns) >= 0; }
template<class t> volatile t& field(u32 offset) {
    return *reinterpret_cast<volatile t*>(console.common.address + offset);
}
bool live() {
    u32 id = 0;
    return !device::configuration(console.grant, 0, id) && id == 0x10431af4;
}
bool map_capability(u32 offset, u32 kind) {
    u32 bar, start, length;
    if (device::configuration(console.grant, offset + 4, bar) || (bar & 255) ||
        device::configuration(console.grant, offset + 8, start) ||
        device::configuration(console.grant, offset + 12, length)) return false;
    window& target = kind == 1 ? console.common : console.notify;
    // VZ v1 gives common and notify distinct, page-aligned windows in BAR0.
    if (target.address || start % 4096 || length < (kind == 1 ? 56u : 2u) || length > 4096) return false;
    if (kind == 2 && device::configuration(console.grant, offset + 16, console.multiplier)) return false;
    device_output mapping{};
    if (device::map(console.grant, 0, start, 4096, device_memory_read | device_memory_write, mapping) ||
        !mapping.address || mapping.length != 4096) return false;
    target = {mapping.address, length};
    return true;
}
bool discover() {
    u32 value;
    if (!live() || device::configuration(console.grant, 4, value) || !(value & 0x100000) ||
        device::configuration(console.grant, 0x34, value)) return false;
    u32 pos = value & 255;
    u64 seen = 0;
    while (pos) {
        if (pos < 64 || pos > 252 || pos % 4 || (seen & (u64{1} << (pos / 4)))) return false;
        seen |= u64{1} << (pos / 4);
        if (device::configuration(console.grant, pos, value)) return false;
        const u32 kind = value >> 24, length = (value >> 16) & 255;
        if ((value & 255) == 9 && (kind == 1 || kind == 2)) {
            if (length < (kind == 1 ? 16u : 20u) || length > 256 - pos ||
                !map_capability(pos, kind)) return false;
        }
        pos = (value >> 8) & 255;
    }
    return console.common.address && console.notify.address;
}

bool reset() {
    if (!console.common.address || !live()) return false;
    field<u8>(20) = 0;
    barrier();
    const u64 start = now();
    while (field<u8>(20)) {
        if (now() - start >= timeout_ns || !rest() || !live()) return false;
    }
    barrier();
    return true;
}
void set_address(u32 offset, u64 address) {
    field<u32>(offset) = static_cast<u32>(address);
    field<u32>(offset + 4) = static_cast<u32>(address >> 32);
}
bool configure(queue& ring, const device_output& dma, u16 index) {
    field<u16>(22) = index;
    if (field<u16>(24) < queue_size || field<u16>(28)) return false;
    const u64 offset = u64{field<u16>(30)} * console.multiplier;
    if (offset % 2 || offset > console.notify.length - 2) return false;
    console.doorbell[index] = static_cast<u32>(offset);
    const u64 base = index * sizeof(page);
    ring = {reinterpret_cast<page*>(dma.address + base), dma.offset + base, 0, index == 0, false};
    *ring.memory = {};
    ring.memory->available.flags = 1; // VIRTQ_AVAIL_F_NO_INTERRUPT
    field<u16>(24) = queue_size;
    field<u16>(26) = 0xffff;
    set_address(32, ring.address);
    set_address(40, ring.address + __builtin_offsetof(page, available));
    set_address(48, ring.address + __builtin_offsetof(page, used));
    barrier();
    field<u16>(28) = 1;
    return field<u16>(28) == 1 && field<u16>(24) == queue_size;
}
bool post(queue& ring, u32 size) {
    if (!ring.submit(size)) return false;
    const u16 index = ring.receiving ? 0 : 1;
    *reinterpret_cast<volatile u16*>(console.notify.address + console.doorbell[index]) = index;
    return true;
}
bool initialize() {
    device_output grant{}, dma{};
    if (device::bootstrap_claim(grant)) return false;
    console.grant = grant.token;
    if (grant.rights != (device_right_query | device_right_mmio | device_right_dma) ||
        !discover() || !reset() ||
        device::dma_allocate(grant.token, 2 * sizeof(page), 4096, device_dma_direction::bidirectional, dma) ||
        !dma.address || dma.address % 4096 || dma.offset % 4096 || dma.length != 2 * sizeof(page))
        return false;
    field<u8>(20) = 1;
    field<u8>(20) = 3;
    field<u32>(0) = 1;
    if (!(field<u32>(4) & 1)) return false;
    // VERSION_1, split rings, single port. No multiport control queues.
    field<u32>(8) = 1;
    field<u32>(12) = 1;
    field<u32>(8) = 0;
    field<u32>(12) = 0;
    field<u16>(16) = 0xffff;
    field<u8>(20) = 11;
    if (field<u8>(20) != 11 || field<u16>(18) < 2 ||
        !configure(console.rx, dma, 0) || !configure(console.tx, dma, 1)) return false;
    barrier();
    field<u8>(20) = 15;
    return field<u8>(20) == 15 && post(console.rx, buffer_size);
}

int serve() {
    auto& rx = console.rx;
    auto& tx = console.tx;
    input_buffer input{};
    u64 sent_at = 0;
    u8 bytes[buffer_size];
    for (;;) {
        if (!live() || field<u8>(20) != 15) return 2;
        bool progress = false;
        u32 ignored = 0;
        if (tx.poll(ignored) < 0 || (tx.pending && now() - sent_at >= timeout_ns * 5)) return 3;
        if (!tx.pending) {
            const i64 count = sdk::read(0, bytes, sizeof(bytes));
            if (count < 0 || count > buffer_size) return 4;
            if (count) {
                for (i64 i = 0; i < count; ++i) tx.memory->data[i] = bytes[i];
                if (!post(tx, static_cast<u32>(count))) return 5;
                sent_at = now();
                progress = true;
            }
        }
        if (rx.pending && rx.poll(input.received) < 0) return 6;
        if (!rx.pending) {
            if (!input.empty()) {
                const i64 n = sdk::write(1, rx.memory->data + input.consumed, input.remaining());
                if (!input.advance(n)) return 7;
                progress |= n > 0;
            }
            if (input.empty()) {
                input = {};
                if (!post(rx, buffer_size)) return 8;
            }
        }
        if (!progress && !rest()) return 9;
    }
}
}
}
extern "C" int xos_user_main(const xos::startup_info*) {
    using namespace xos::virtio_console;
    const int result = initialize() ? serve() : 1;
    if (console.grant) {
        (void)reset();
        (void)xos::device::close(console.grant);
    }
    return result;
}
