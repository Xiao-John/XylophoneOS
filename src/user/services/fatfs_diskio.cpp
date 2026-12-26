// SPDX-License-Identifier: MIT AND LicenseRef-MITNC-1.0
// Historical MIT content and prior Apache-2.0 grants are retained.
#include "ff.h"
#include "diskio.h"
#include <xos/sdk.hpp>
#include "block_backend.hpp"

#if XOS_FILES_PRIVATE_STORAGE_PROBE
#include "files_private_storage.hpp"
#endif
#if XOS_FILES_PRIVATE_CLIENT_PROBE
#include "files_private_broker.hpp"
#endif

using xos::u64;
using xos::i64;
static DSTATUS g_status = STA_NOINIT;
static u64 g_sectors;
static u64 g_backend_sectors;

static DRESULT io_result(i64 result) {
    if (result == 0) return RES_OK;
    // A failed write/flush must not be followed by a claimed successful sync
    // from cached state. Only explicit initialization can admit a fresh epoch.
    g_status = STA_NOINIT;
    g_sectors = g_backend_sectors = 0;
    if (result == xos::block_error_no_device) {
        g_status |= STA_NODISK;
        return RES_NOTRDY;
    }
    return RES_ERROR;
}

#if XOS_FILES_PRIVATE_STORAGE_PROBE
namespace xos::user::files_private_storage {
namespace {
region private_region;
}

#if XOS_FILES_PRIVATE_CLIENT_PROBE
slot_io private_slot_io() {
    return {&private_region,
            [](void* context, u32 slot, u8 (&bytes)[slot_bytes]) {
                return static_cast<region*>(context)->read_slot(slot, bytes);
            },
            [](void* context, u32 slot, const u8 (&bytes)[slot_bytes]) {
                return static_cast<region*>(context)->write_slot(slot, bytes);
            }};
}
#else
namespace {
u8 test_byte(u32 slot, u32 index) {
    return static_cast<u8>(0x47 + 29 * slot + 13 * index + index / sector_bytes);
}

bool matches_test_slot(u32 slot, const u8 (&data)[slot_bytes], bool& blank) {
    blank = true;
    bool valid = true;
    for (u32 index = 0; index < slot_bytes; ++index) {
        blank = blank && data[index] == 0;
        valid = valid && data[index] == test_byte(slot, index);
    }
    return valid || blank;
}
}

bool verify_test_slots() {
    u8 data[slot_bytes]{};
    bool blank[slot_count]{};
    for (u32 slot = 0; slot < slot_count; ++slot) {
        if (!private_region.read_slot(slot, data) || !matches_test_slot(slot, data, blank[slot])) {
            return false;
        }
    }
    if (blank[0] && !blank[1]) {
        return false;
    }
    if (!blank[1]) {
        return true;
    }
    const u32 slot = blank[0] ? 0 : 1;
    for (u32 index = 0; index < slot_bytes; ++index) {
        data[index] = test_byte(slot, index);
    }
    bool still_blank = false;
    return private_region.write_slot(slot, data) && private_region.read_slot(slot, data) &&
        matches_test_slot(slot, data, still_blank) && !still_blank;
}
#endif
}
#endif

extern "C" DSTATUS disk_status(BYTE pdrv) {
    if (pdrv != 0) { return STA_NOINIT | STA_NODISK; }
    if (!(g_status & STA_NOINIT)) {
        xos::user::block_backend::geometry current{};
        const i64 result = xos::user::block_backend::query_geometry(current);
        if (result != 0 || current.sectors != g_backend_sectors ||
            current.logical_block_bytes != xos::user::block_backend::sector_bytes) {
            (void)io_result(result ? result : xos::block_error_no_device);
        }
    }
    return g_status;
}

extern "C" DSTATUS disk_initialize(BYTE pdrv) {
    if (pdrv != 0) { return STA_NOINIT | STA_NODISK; }
    g_status = STA_NOINIT;
    g_sectors = g_backend_sectors = 0;
    xos::user::block_backend::geometry current{};
    const xos::i64 result = xos::user::block_backend::query_geometry(current);
    u64 sectors = current.sectors;
    if (result != 0 || sectors == 0) {
        g_status = STA_NOINIT | STA_NODISK;
        g_sectors = 0;
        return g_status;
    }
    // This FatFs build and its private-slot layout use fixed 512-byte sectors.
    // A raw 4 KiB backend is usable by aware clients, but must never be mounted
    // through this adapter or probed with a partial logical-block request.
    if (current.logical_block_bytes != xos::user::block_backend::sector_bytes) return g_status;
    const u64 backend_sectors = sectors;
#if XOS_FILES_PRIVATE_STORAGE_PROBE
    auto& region = xos::user::files_private_storage::private_region;
    if (!region.open(sectors)) {
        g_status = STA_NOINIT;
        g_sectors = 0;
        return g_status;
    }
    sectors = region.public_sectors();
#endif
#if XOS_APPLICATION_VOLUME_BLOCKS
    // The application region is a sealed, disjoint tail (or the whole device).
    // Clamp every FatFs read/write before it can reach application metadata.
    constexpr u64 application_start = XOS_APPLICATION_VOLUME_START;
    constexpr u64 application_blocks = XOS_APPLICATION_VOLUME_BLOCKS;
    if (!application_start || application_start > sectors / 8 ||
        application_blocks > sectors / 8 - application_start) return g_status;
    sectors = application_start * 8;
#endif
    g_sectors = sectors;
    g_backend_sectors = backend_sectors;
    g_status = xos::user::block_backend::read_only() ? STA_PROTECT : 0;
    return g_status;
}

extern "C" DRESULT disk_read(BYTE pdrv, BYTE* buffer, LBA_t sector, UINT count) {
    if (pdrv != 0 || buffer == nullptr || count == 0) return RES_PARERR;
    if (disk_status(pdrv) & STA_NOINIT) return RES_NOTRDY;
    if (static_cast<u64>(sector) >= g_sectors || count > g_sectors - static_cast<u64>(sector)) {
        return RES_PARERR;
    }
    u64 offset = 0;
    while (offset < count) {
        const UINT remaining = static_cast<UINT>(count - offset);
        const UINT chunk = remaining > 8 ? 8 : remaining;
        const xos::i64 result = xos::user::block_backend::read(
            static_cast<xos::u64>(sector) + offset, buffer + offset * 512, chunk);
        if (result != 0) {
            return io_result(result);
        }
        offset += chunk;
    }
    return RES_OK;
}

extern "C" DRESULT disk_write(BYTE pdrv, const BYTE* buffer, LBA_t sector, UINT count) {
    if (pdrv != 0 || buffer == nullptr || count == 0) return RES_PARERR;
    if (disk_status(pdrv) & STA_NOINIT) return RES_NOTRDY;
    if (static_cast<u64>(sector) >= g_sectors || count > g_sectors - static_cast<u64>(sector)) {
        return RES_PARERR;
    }
    if (g_status & STA_PROTECT) return RES_WRPRT;
    u64 offset = 0;
    while (offset < count) {
        const UINT remaining = static_cast<UINT>(count - offset);
        const UINT chunk = remaining > 8 ? 8 : remaining;
        const xos::i64 result = xos::user::block_backend::write(
            static_cast<xos::u64>(sector) + offset, buffer + offset * 512, chunk);
        if (result != 0) {
            return io_result(result);
        }
        offset += chunk;
    }
    return RES_OK;
}

extern "C" DRESULT disk_ioctl(BYTE pdrv, BYTE command, void* buffer) {
    if (pdrv != 0) { return RES_PARERR; }
    if (command != CTRL_SYNC && command != GET_SECTOR_COUNT &&
        command != GET_SECTOR_SIZE && command != GET_BLOCK_SIZE) return RES_PARERR;
    if (command != CTRL_SYNC && buffer == nullptr) return RES_PARERR;
    if (disk_status(pdrv) & STA_NOINIT) return RES_NOTRDY;
    switch (command) {
    case CTRL_SYNC: {
        const xos::i64 result = xos::user::block_backend::sync();
        return io_result(result);
    }
    case GET_SECTOR_COUNT:
        if (buffer == nullptr) { return RES_PARERR; }
        // FF_LBA64=0 makes LBA_t 32-bit; report the addressable maximum
        // rather than silently wrapping a larger device's sector count.
        *static_cast<LBA_t*>(buffer) = g_sectors > 0xffffffffu
            ? 0xffffffffu : static_cast<LBA_t>(g_sectors);
        return RES_OK;
    case GET_SECTOR_SIZE:
        if (buffer == nullptr) { return RES_PARERR; }
        *static_cast<WORD*>(buffer) = 512;
        return RES_OK;
    case GET_BLOCK_SIZE:
        if (buffer == nullptr) { return RES_PARERR; }
        *static_cast<DWORD*>(buffer) = 1;
        return RES_OK;
    default:
        return RES_PARERR;
    }
}
