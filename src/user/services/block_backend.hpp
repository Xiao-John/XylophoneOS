// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <xos/sdk.hpp>

namespace xos::user::block_backend {
// One sector API for FatFs, private slots, maintenance and the block benchmark.
// Backend selection is sealed into the system build. Failure never falls back
// to a different disk, which could silently mount or modify the wrong volume.
inline constexpr u32 sector_bytes = 512, max_transfer_sectors = 8;
#if XOS_BLOCK_VIRTIO_INSTANCE
i64 info(u64& sectors);
i64 read(u64 sector, void* data, u32 count);
i64 write(u64 sector, const void* data, u32 count);
i64 sync();
bool read_only();
#else
inline i64 info(u64& sectors) { return sdk::syscall(sys_block_info, reinterpret_cast<u64>(&sectors)); }
inline i64 read(u64 sector, void* data, u32 count) {
    return sdk::syscall(sys_block_read, sector, reinterpret_cast<u64>(data), count);
}
inline i64 write(u64 sector, const void* data, u32 count) {
    return sdk::syscall(sys_block_write, sector, reinterpret_cast<u64>(data), count);
}
inline i64 sync() { return sdk::syscall(sys_block_sync); }
inline bool read_only() { return false; }
#endif
}
