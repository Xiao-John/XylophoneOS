// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Host regression for the FatFs diskio 32-bit sector arithmetic guards.
#include <cstdio>
#include <cstring>
#include "ff.h"
#include "diskio.h"
#include <xos/sdk.hpp>

namespace {
xos::u64 total_sectors = 100;
xos::u64 last_sector;
unsigned calls;
unsigned sync_calls, checks;
xos::i64 info_error, transfer_error, sync_error;
int failures;

void require(bool value, const char* stage) {
    ++checks;
    if (value) { return; }
    std::fprintf(stderr, "FAIL %s sector=%llu calls=%u\n", stage,
                 static_cast<unsigned long long>(last_sector), calls);
    ++failures;
}
}

namespace xos::sdk {
i64 syscall(u64 number, u64 first, u64 second, u64 third) {
    if (number == xos::sys_block_info) {
        if (info_error) return info_error;
        *reinterpret_cast<u64*>(first) = total_sectors;
        return 0;
    }
    if (number == xos::sys_block_read || number == xos::sys_block_write) {
        last_sector = first;
        ++calls;
        (void)second;
        // The kernel also rejects out-of-range requests; returning an error
        // here makes a missed local check visible as RES_ERROR rather than a
        // silently accepted access.
        if (transfer_error) return transfer_error;
        return first + third <= total_sectors ? 0 : -1;
    }
    if (number == xos::sys_block_sync) { ++sync_calls; return sync_error; }
    return 0;
}
}

int main() {
    BYTE buffer[32 * 512]{};
    LBA_t untouched = 123;
    require(disk_read(0, buffer, 0, 1) == RES_NOTRDY && calls == 0, "read before initialize");
    require(disk_write(0, buffer, 0, 1) == RES_NOTRDY && calls == 0, "write before initialize");
    require(disk_ioctl(0, CTRL_SYNC, nullptr) == RES_NOTRDY && sync_calls == 0,
            "sync before initialize submits nothing");
    require(disk_ioctl(0, GET_SECTOR_COUNT, &untouched) == RES_NOTRDY && untouched == 123,
            "uninitialized geometry preserves output");
    require(disk_initialize(0) == 0, "initialize");
    require(total_sectors == 100, "sector count fixture");

    calls = 0;
    require(disk_read(0, buffer, 0xfffffffeu, 4) == RES_PARERR, "read wraparound");
    require(disk_read(0, buffer, 99, 4) == RES_PARERR, "read past end");
    require(disk_read(0, buffer, 96, 4) == RES_OK && calls == 1 && last_sector == 96,
            "read in range");

    calls = 0;
    require(disk_write(0, buffer, 0xfffffffeu, 4) == RES_PARERR, "write wraparound");
    require(disk_write(0, buffer, 99, 4) == RES_PARERR, "write past end");
    require(disk_write(0, buffer, 96, 4) == RES_OK && calls == 1 && last_sector == 96,
            "write in range");

    // A device larger than 2^32 sectors must be clamped in GET_SECTOR_COUNT
    // while the read path keeps a 64-bit absolute sector.
    total_sectors = 0x200000000ull;
    require(disk_initialize(0) == 0, "large initialize");
    LBA_t reported = 0;
    require(disk_ioctl(0, GET_SECTOR_COUNT, &reported) == RES_OK &&
            reported == 0xffffffffu, "sector count clamp");
    calls = 0;
    require(disk_read(0, buffer, 0xfffffff0u, 32) == RES_OK,
            "large device read");
    require(calls == 4 && last_sector == 0x100000008ull,
            "64-bit sector arithmetic");

    transfer_error = xos::block_error_no_device;
    require(disk_read(0, buffer, 0, 1) == RES_NOTRDY, "device loss propagates");
    const auto before = calls;
    require((disk_status(0) & (STA_NOINIT | STA_NODISK)) == (STA_NOINIT | STA_NODISK),
            "device loss clears initialized epoch");
    require(disk_read(0, buffer, 0, 1) == RES_NOTRDY && calls == before,
            "no retry from cached geometry");
    transfer_error = 0;
    require(disk_initialize(0) == 0, "explicit recovery after device loss");
    sync_error = xos::block_error_io;
    require(disk_ioctl(0, CTRL_SYNC, nullptr) == RES_ERROR, "flush error is not success");
    const auto synced = sync_calls;
    require(disk_ioctl(0, CTRL_SYNC, nullptr) == RES_NOTRDY && sync_calls == synced,
            "failed flush retires epoch");
    sync_error = 0;
    require(disk_initialize(0) == 0, "explicit recovery after completed flush error");
    total_sectors = 200;
    untouched = 123;
    require(disk_ioctl(0, GET_SECTOR_COUNT, &untouched) == RES_NOTRDY && untouched == 123,
            "changed geometry not silently adopted");
    require(disk_initialize(0) == 0, "explicit geometry admission");
    require(disk_ioctl(0, GET_SECTOR_COUNT, &untouched) == RES_OK && untouched == 200,
            "new epoch reports actual geometry");
    total_sectors = 0;
    require(disk_initialize(0) & STA_NODISK, "zero capacity rejected");
    untouched = 123;
    require(disk_ioctl(0, GET_SECTOR_COUNT, &untouched) == RES_NOTRDY && untouched == 123,
            "zero capacity never fabricates geometry");
    require(disk_read(1, buffer, 0, 1) == RES_PARERR && disk_ioctl(0, 255, &untouched) == RES_PARERR,
            "invalid drive and command remain invalid");
    if (failures != 0) { return 1; }
    std::printf("FATFS_DISKIO_CASES_PASSED=%u\n", checks);
    return 0;
}
