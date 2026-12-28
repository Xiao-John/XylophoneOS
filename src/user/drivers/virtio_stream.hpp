// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include "virtio_stream_queue.hpp"
#include <xos/device.hpp>
#include <xos/thread_abi.hpp>

namespace xos::virtio_stream {
inline constexpr u64 timeout_ns = 1000000000;
struct window { u64 address; u32 length; };
inline u64 now() { return static_cast<u64>(sdk::syscall(sys_clock_monotonic)); }
inline bool rest() { return sdk::syscall(sys_sleep_until, now() + thread_tick_ns) >= 0; }

// These modern devices share the same narrow VZ PCI transport. Each
// process has its own grant, DMA region and reset lifetime.
template<u32 identity, u32 buffer_size>
struct port {
    static constexpr bool socket = identity == 0x10531af4;
    static constexpr bool balloon = identity == 0x10451af4;
    static_assert((socket || balloon || identity == 0x10431af4) && buffer_size > 4);
    u64 grant;
    window common, notify, config;
    u32 multiplier, doorbell[3];
    split_queue<buffer_size> rx, tx;
    split_queue<4> event;

    template<class t> volatile t& field(u32 offset) {
        return *reinterpret_cast<volatile t*>(common.address + offset);
    }
    bool live() {
        u32 id = 0;
        return !device::configuration(grant, 0, id) && id == identity;
    }
    bool map_capability(u32 offset, u32 kind) {
        u32 bar, start, length;
        if (device::configuration(grant, offset + 4, bar) || (bar & 255) ||
            device::configuration(grant, offset + 8, start) ||
            device::configuration(grant, offset + 12, length)) return false;
        window& target = kind == 1 ? common : kind == 2 ? notify : config;
        // VZ v1 uses distinct, page-aligned windows in BAR0.
        if (target.address || start % 4096 || length < (kind == 1 ? 56u : kind == 2 ? 2u : 8u) || length > 4096) return false;
        if (kind == 2 && device::configuration(grant, offset + 16, multiplier)) return false;
        device_output mapping{};
        const u64 rights = kind == 4 && !balloon ? device_memory_read : device_memory_read | device_memory_write;
        if (device::map(grant, 0, start, 4096, rights, mapping) ||
            !mapping.address || mapping.length != 4096) return false;
        target = {mapping.address, length};
        return true;
    }
    bool discover() {
        u32 value;
        if (!live() || device::configuration(grant, 4, value) || !(value & 0x100000) ||
            device::configuration(grant, 0x34, value)) return false;
        u32 pos = value & 255;
        u64 seen = 0;
        while (pos) {
            if (pos < 64 || pos > 252 || pos % 4 || (seen & (u64{1} << (pos / 4)))) return false;
            seen |= u64{1} << (pos / 4);
            if (device::configuration(grant, pos, value)) return false;
            const u32 kind = value >> 24, length = (value >> 16) & 255;
            if ((value & 255) == 9 && (kind == 1 || kind == 2 || ((socket || balloon) && kind == 4))) {
                if (length < (kind == 2 ? 20u : 16u) || length > 256 - pos ||
                    !map_capability(pos, kind)) return false;
            }
            pos = (value >> 8) & 255;
        }
        return common.address && notify.address && (!(socket || balloon) || config.address);
    }

    bool reset() {
        if (!common.address || !live()) return false;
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
    template<u32 bytes>
    bool configure(split_queue<bytes>& ring, const device_output& dma, u16 index, u64 base) {
        using page = split_page<bytes>;
        field<u16>(22) = index;
        if (field<u16>(24) < queue_size || field<u16>(28)) return false;
        const u64 offset = u64{field<u16>(30)} * multiplier;
        if (offset % 2 || offset > notify.length - 2) return false;
        doorbell[index] = static_cast<u32>(offset);
        ring = {reinterpret_cast<page*>(dma.address + base), dma.offset + base, 0, index, false};
        __builtin_memset(ring.memory, 0, sizeof(page));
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
    template<u32 bytes>
    bool post(split_queue<bytes>& ring, u32 size) {
        if (!ring.submit(size)) return false;
        const u16 index = ring.index;
        *reinterpret_cast<volatile u16*>(notify.address + doorbell[index]) = index;
        return true;
    }
    bool initialize() {
        constexpr u64 stride = sizeof(split_page<buffer_size>);
        constexpr u64 total = 2 * stride + (socket ? sizeof(split_page<4>) : 0);
        device_output claim{}, dma{};
        if (balloon ? device::invoke(device_operation::memory_claim, 0, nullptr, 0, &claim)
                    : device::bootstrap_claim(claim)) return false;
        grant = claim.token;
        if (claim.rights != (device_right_query | device_right_mmio | device_right_dma) ||
            !discover() || !reset() ||
            device::dma_allocate(claim.token, total, 4096, device_dma_direction::bidirectional, dma) ||
            !dma.address || dma.address % 4096 || dma.offset % 4096 || dma.length != total)
            return false;
        field<u8>(20) = 1;
        field<u8>(20) = 3;
        field<u32>(0) = 1;
        if (!(field<u32>(4) & 1)) return false;
        // VERSION_1, split rings. VZ requires MUST_TELL_HOST on the balloon.
        field<u32>(8) = 1;
        field<u32>(12) = 1;
        field<u32>(8) = 0;
        if (balloon) {
            field<u32>(0) = 0;
            if (!(field<u32>(4) & 1)) return false;
        }
        field<u32>(12) = balloon ? 1 : 0;
        field<u16>(16) = 0xffff;
        field<u8>(20) = 11;
        if (field<u8>(20) != 11 || field<u16>(18) < (socket ? 3 : 2) ||
            !configure(rx, dma, 0, 0) || !configure(tx, dma, 1, stride) ||
            (socket && !configure(event, dma, 2, 2 * stride))) return false;
        barrier();
        field<u8>(20) = 15;
        if (balloon) rx.outbound = true;
        return ready() && (!socket || post(event, 4)) && (balloon || post(rx, buffer_size));
    }
    bool ready() { return live() && field<u8>(20) == 15; }
    void close() {
        if (grant) {
            (void)reset();
            (void)device::close(grant);
            grant = 0;
        }
    }
};
}
