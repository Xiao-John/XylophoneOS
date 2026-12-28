// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include "virtio_stream.hpp"

namespace xos::virtio_balloon {
using namespace virtio_stream;
inline port<0x10451af4, 1024> transport{};
inline u32 frames[49152], count;
inline bool failed;

inline bool free_pages(u32& pages) {
    thread_stats stats{};
    if (sdk::syscall(sys_thread_stats, reinterpret_cast<u64>(&stats))) return false;
    pages = stats.free_pages;
    return true;
}

inline bool move(bool inflate, bool& exhausted) {
    auto& ring = inflate ? transport.rx : transport.tx;
    device_output extent{};
    if (inflate) {
        if (count >= 49152) return false;
        const auto result = device::invoke(device_operation::lend_extent, transport.grant, nullptr, 0, &extent);
        if (result == device_resources) { exhausted = true; return true; }
        if (result || extent.length != (1u << 20) || (extent.offset & 0xfffff)) return false;
        frames[count] = static_cast<u32>(extent.offset >> 12);
    } else if (!count) return false;
    const u32 base = frames[inflate ? count : count - 1];
    for (u32 i = 0; i < 256; ++i) {
        const u32 pfn = base + i;
        __builtin_memcpy(ring.memory->data + 4 * i, &pfn, 4);
    }
    if (!transport.post(ring, 1024)) return false;
    const u64 start = now();
    for (;;) {
        u32 bytes;
        const auto status = ring.poll(bytes);
        if (status > 0) break;
        if (status < 0 || now() - start >= timeout_ns) return false;
        sdk::yield();
    }
    // Never release the backing frames before the deflate used entry.
    if (inflate) ++count;
    else {
        if (device::invoke(device_operation::return_extent, transport.grant, nullptr, 0)) return false;
        --count;
    }
    barrier();
    reinterpret_cast<volatile u32*>(transport.config.address)[1] = count * 256;
    barrier();
    return true;
}

inline bool adjust(u32 pages, u32 (&stats)[3]) {
    if (failed || pages % 256 || pages > 49152 * 256) return false;
    failed = true;
    if (!transport.grant) return false;
    if (!transport.ready() || !free_pages(stats[1])) return false;
    auto* config = reinterpret_cast<volatile u32*>(transport.config.address);
    const u64 start = now();
    while (config[0] != pages) {
        if (now() - start >= timeout_ns || !rest()) return false;
    }
    bool exhausted = false;
    while (!exhausted && count * 256 != pages) {
        if (config[0] != pages || !move(count * 256 < pages, exhausted)) return false;
    }
    stats[0] = count * 256;
    if (!free_pages(stats[2])) return false;
    failed = false;
    return true;
}
}
