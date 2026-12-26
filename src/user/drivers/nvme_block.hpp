// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/device_abi.hpp>
#include "block_observation.hpp"

namespace xos::nvme_block {
struct transport {
    void* context;
    i64 (*control)(void*, device_operation, u64, const void*, u32, device_output*);
    u64 (*now)(void*);
    void (*wait)(void*);
    u64 (*read)(void*, u64, u32);
    void (*write)(void*, u64, u32, u64);
};
transport native_transport();
inline constexpr u32 queue_size = 8, dma_bytes = 6 * 4096;
inline constexpr u32 admin_sq_offset = 0, admin_cq_offset = 4096;
inline constexpr u32 io_sq_offset = 8192, io_cq_offset = 12288;
inline constexpr u32 identify_offset = 16384, data_offset = 20480;
struct command { u32 words[16]; };
struct completion { u32 result, reserved; u16 sq_head, sq_id, command_id, status; };
static_assert(sizeof(command) == 64 && sizeof(completion) == 16);

// PCIe NVM command-set controller, fixed namespace 1, one request at a time.
// Public sector arguments retain the common backend's 512-byte units; NVMe
// command LBAs are converted to the namespace's 512/4096-byte logical blocks.
class driver {
public:
    i64 open(const transport& io);
    i64 read(u64 sector, void* data, u32 count, u64 deadline = 0);
    i64 write(u64 sector, const void* data, u32 count, u64 deadline = 0);
    i64 flush(u64 deadline = 0);
    i64 check();
    i64 close();
    i64 reopen(const transport& io);
    u64 sectors() const { return sectors_; }
    u32 logical_block_bytes() const { return logical_block_bytes_; }
    bool read_only() const { return read_only_; }
    bool ready() const { return ready_; }
    block_observation::snapshot observe() const;
private:
    struct queue {
        u32 sq_offset, cq_offset;
        u16 id, tail, head, next_command;
        bool phase;
    };
    transport io_{};
    queue admin_{admin_sq_offset, admin_cq_offset, 0, 0, 0, 1, true};
    queue data_{io_sq_offset, io_cq_offset, 1, 0, 0, 1, true};
    u64 grant_ = 0, registers_ = 0, register_bytes_ = 0, dma_address_ = 0, sectors_ = 0;
    u64 reset_timeout_ = 1000000000;
    u8* dma_ = nullptr;
    u32 stride_ = 0, logical_block_bytes_ = 0;
    bool ready_ = false, active_ = false, failed_ = false, reopen_blocked_ = false, read_only_ = false;
    block_observation::snapshot observation_{};
    i64 control(device_operation, u64 token, const void* = nullptr, u32 = 0, device_output* = nullptr);
    i64 config(u32 offset, u32& value);
    u32 load(u32 offset) const;
    void store(u32 offset, u32 value);
    void store_address(u32 offset, u64 value);
    bool alive();
    bool controller_ready();
    bool wait_ready(bool enabled, u64 deadline);
    bool reset();
    i64 submit(queue&, command&, u64 deadline, bool observed = false);
    i64 identify(u32 kind, u64 deadline);
    i64 geometry(u64& sectors, u32& bytes, bool& read_only, u64 deadline);
    i64 validate_geometry(u64 deadline);
    i64 request(u8 opcode, u64 sector, void* data, u32 count, u64 deadline);
    i64 fail(i64 result);
    i64 record_result(i64 result);
};
}
