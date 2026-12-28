// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/sdk.hpp>
#include "../drivers/block_observation.hpp"

// PC builds select a static PCI function. Dynamically discovered platforms
// select the driver here and resolve the sealed function only in the kernel.
#ifndef XOS_BLOCK_VIRTIO_BACKEND
#define XOS_BLOCK_VIRTIO_BACKEND XOS_BLOCK_VIRTIO_INSTANCE
#endif

namespace xos::user::block_backend {
// Sector addresses/counts always use 512-byte units. Consumers must also obey
// the geometry's logical block alignment; no partial-block emulation is done.
// Backend selection is sealed into the system build. Failure never falls back
// to a different disk, which could silently mount or modify the wrong volume.
inline constexpr u32 sector_bytes = 512, max_transfer_sectors = 8;
struct geometry {
    u64 sectors;
    u32 logical_block_bytes;
};
#if XOS_BLOCK_VIRTIO_BACKEND || XOS_BLOCK_NVME_INSTANCE
block_observation::snapshot observe();
i64 query_geometry(geometry& out);
i64 info(u64& sectors);
i64 read(u64 sector, void* data, u32 count);
i64 write(u64 sector, const void* data, u32 count);
i64 sync();
bool read_only();
// Files must retire handles, buffers and mounts before calling these. Neither
// call flushes/replays uncertain writes; reopen requires a prior quiesce.
i64 quiesce();
i64 reopen(geometry& out);
#else
inline block_observation::snapshot observe() {
    block_observation::snapshot result{};
    result.backend = block_observation::backend_ata;
    return result; // ATA does not expose these counters; do not query hardware.
}
inline i64 info(u64& sectors) { return sdk::syscall(sys_block_info, reinterpret_cast<u64>(&sectors)); }
inline i64 query_geometry(geometry& out) {
    out = {};
    u64 sectors = 0;
    const i64 result = info(sectors);
    if (!result) out = {sectors, sector_bytes};
    return result;
}
inline i64 read(u64 sector, void* data, u32 count) {
    return sdk::syscall(sys_block_read, sector, reinterpret_cast<u64>(data), count);
}
inline i64 write(u64 sector, const void* data, u32 count) {
    return sdk::syscall(sys_block_write, sector, reinterpret_cast<u64>(data), count);
}
inline i64 sync() { return sdk::syscall(sys_block_sync); }
inline bool read_only() { return false; }
// Legacy ATA has no explicit reset/reclaim mechanism in its syscall ABI.
inline i64 quiesce() { return block_error_denied; }
inline i64 reopen(geometry& out) { out = {}; return block_error_denied; }
#endif
}
