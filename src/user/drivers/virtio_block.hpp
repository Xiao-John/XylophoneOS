// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/device_abi.hpp>
#include "block_observation.hpp"

namespace xos::virtio_block {
// The transport seam is also used by the host device model. Production uses
// the same driver and queue code with device_authorization_v1 and volatile MMIO.
struct transport {
    void* context;
    i64 (*control)(void*, device_operation, u64, const void*, u32, device_output*);
    u64 (*now)(void*);
    void (*wait)(void*);
    u64 (*read)(void*, u64, u32);
    void (*write)(void*, u64, u32, u64);
};
transport native_transport();

// Virtio capacity and request sector fields always use 512-byte units, even
// when the negotiated logical block is 4096 bytes.
inline constexpr u32 sector_bytes = 512, max_sectors = 8;
// The split queue and the single in-flight request's metadata share page 0.
// Page 1 holds the entire maximum transfer.
inline constexpr u32 queue_size = 8, dma_bytes = 2 * 4096;
inline constexpr u32 available_offset = 128, used_offset = 256;
inline constexpr u32 header_offset = 512, status_offset = 576, data_offset = 4096;
struct descriptor { u64 address; u32 length; u16 flags, next; };
struct used_element { u32 id, length; };
static_assert(sizeof(descriptor) == 16 && sizeof(used_element) == 8);
static_assert(queue_size * sizeof(descriptor) <= available_offset && available_offset % alignof(u16) == 0);
// Both rings reserve flags, index and the trailing event word.
static_assert(available_offset + (queue_size + 3) * sizeof(u16) <= used_offset);
static_assert(used_offset % alignof(used_element) == 0 &&
              used_offset + 3 * sizeof(u16) + queue_size * sizeof(used_element) <= header_offset);
static_assert(header_offset % alignof(u64) == 0 && header_offset + 16 <= status_offset);
static_assert(status_offset + 1 <= data_offset && data_offset % 4096 == 0);
static_assert(data_offset + max_sectors * sector_bytes <= dma_bytes);

class driver {
public:
    i64 open(const transport& io);
    i64 read(u64 sector, void* data, u32 count, u64 deadline = 0);
    i64 write(u64 sector, const void* data, u32 count, u64 deadline = 0);
    i64 flush(u64 deadline = 0);
    // Verify the same live device geometry without publishing a request.
    i64 check();
    i64 close();
    // Explicit recovery only after close: a failed reset/grant close remains
    // latched. A fresh claim still passes the kernel's owner/quarantine gate.
    i64 reopen(const transport& io);
    u64 sectors() const { return sectors_; }
    u32 logical_block_bytes() const { return logical_block_bytes_; }
    bool read_only() const { return read_only_; }
    bool ready() const { return ready_; }
    block_observation::snapshot observe() const;

private:
    struct region { u32 bar, offset, length; u64 address; };
    transport io_{};
    region common_{}, notify_{}, isr_{}, configuration_{};
    u64 grant_ = 0, dma_physical_ = 0, sectors_ = 0;
    u8* dma_ = nullptr;
    u32 notify_multiplier_ = 0, notify_offset_ = 0;
    u32 logical_block_bytes_ = 0;
    u16 available_ = 0, used_ = 0;
    bool ready_ = false, active_ = false, read_only_ = false, failed_ = false;
    bool reopen_blocked_ = false;
    bool block_size_feature_ = false;
    block_observation::snapshot observation_{};
    i64 control(device_operation op, u64 token, const void* input = nullptr,
                u32 length = 0, device_output* out = nullptr);
    i64 config(u32 offset, u32& value);
    i64 discover();
    i64 map(region& area, bool writable);
    bool reset();
    bool alive();
    bool read_geometry(u64& sectors, u32& logical_block_bytes);
    u64 load(const region& area, u32 offset, u32 bytes) const;
    void store(const region& area, u32 offset, u32 bytes, u64 value);
    void store_address(u32 offset, u64 value);
    i64 fail(i64 result);
    i64 request(u32 type, u64 sector, void* data, u32 count, u64 deadline);
    i64 record_result(i64 result);
};
}
