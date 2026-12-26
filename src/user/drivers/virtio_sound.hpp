// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/device_abi.hpp>

namespace xos::virtio_sound {
// Modern Virtio sound, fixed 48 kHz stereo signed 16-bit little-endian output.
// The same production driver is exercised through a host MMIO/device seam.
struct transport {
    void* context;
    i64 (*control)(void*, device_operation, u64, const void*, u32, device_output*);
    u64 (*now)(void*);
    void (*wait)(void*);
    u64 (*read)(void*, u64, u32);
    void (*write)(void*, u64, u32, u64);
};
transport native_transport();
inline constexpr u32 sample_rate = 48000, channels = 2, frame_bytes = 4;
inline constexpr u32 period_frames = 480, period_bytes = period_frames * frame_bytes;
inline constexpr u32 queue_size = 8, hardware_periods = 2, dma_bytes = 32768;
inline constexpr u32 available_offset = 128, used_offset = 256;
inline constexpr u32 control_request_offset = 16384, control_reply_offset = 16448;
inline constexpr u32 event_buffer_offset = 16512, pcm_buffer_offset = 20480, pcm_slot_bytes = 2048;
struct descriptor { u64 address; u32 length; u16 flags, next; };
struct used_element { u32 id, length; };
static_assert(sizeof(descriptor) == 16 && sizeof(used_element) == 8);

class driver {
public:
    i64 open(const transport&, u64 grant);
    i64 submit(const void* frames, u32 count);
    // Polling is nonblocking; completions advance only after the device has
    // consumed an entire period, as required by the Virtio sound protocol.
    i64 poll();
    i64 drain(u64 deadline);
    i64 close();
    bool ready() const { return ready_; }
    u64 submitted_frames() const { return submitted_; }
    u64 consumed_frames() const { return consumed_; }
    u32 in_flight() const { return u32(tx_active_[0]) + u32(tx_active_[1]); }
private:
    struct region { u32 bar = 0, offset = 0, length = 0; u64 address = 0; };
    struct queue { u16 available = 0, used = 0; u32 notification = 0; } queues_[4]{};
    transport io_{};
    region common_{}, notify_{}, isr_{}, configuration_{};
    u64 grant_ = 0, physical_ = 0, submitted_ = 0, consumed_ = 0;
    u8* dma_ = nullptr;
    u32 notify_multiplier_ = 0, stream_ = 0;
    u32 tx_frames_[hardware_periods]{};
    u64 tx_end_[hardware_periods]{};
    bool tx_active_[hardware_periods]{}, tx_done_[hardware_periods]{};
    bool ready_ = false, running_ = false, failed_ = false;
    i64 control(device_operation, u64, const void* = nullptr, u32 = 0, device_output* = nullptr);
    i64 config(u32, u32&);
    i64 discover();
    i64 map(region&, bool);
    u64 load(const region&, u32, u32) const;
    void store(const region&, u32, u32, u64);
    void store_address(u32, u64);
    bool alive();
    bool reset();
    i64 fail(i64);
    void publish(u32, u16);
    i64 command(const void*, u32, void*, u32);
    i64 stream_command(u32);
};
}
