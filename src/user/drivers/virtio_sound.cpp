// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "virtio_sound.hpp"

namespace xos::virtio_sound {
namespace {
constexpr u64 command_timeout = 1000000000ull;
constexpr u32 sound_ok = 0x8000, pcm_info = 0x100, pcm_parameters = 0x101;
constexpr u32 pcm_prepare = 0x102, pcm_start = 0x104;
void fence() { __atomic_thread_fence(__ATOMIC_SEQ_CST); }
u64 after(u64 now, u64 duration) { return now > ~u64{0} - duration ? ~u64{0} : now + duration; }
}
i64 driver::control(device_operation op, u64 token, const void* input, u32 size, device_output* out) {
    if (out) *out = {};
    return io_.control(io_.context, op, token, input, size, out);
}
i64 driver::config(u32 offset, u32& value) {
    const device_resource_input input{device_configuration_index + offset / 4, 0};
    device_output out{};
    const i64 result = control(device_operation::query, grant_, &input, sizeof(input), &out);
    value = static_cast<u32>(out.attributes >> 32);
    return result;
}
u64 driver::load(const region& area, u32 offset, u32 size) const {
    return io_.read(io_.context, area.address + offset, size);
}
void driver::store(const region& area, u32 offset, u32 size, u64 value) {
    io_.write(io_.context, area.address + offset, size, value);
}
void driver::store_address(u32 offset, u64 value) {
    store(common_, offset, 4, u32(value)); store(common_, offset + 4, 4, u32(value >> 32));
}
bool driver::alive() {
    u32 identity = 0;
    return grant_ && config(0, identity) == 0 && identity == 0x10591af4;
}
bool driver::reset() {
    if (!common_.address || !alive()) return false;
    store(common_, 20, 1, 0);
    const u64 deadline = after(io_.now(io_.context), command_timeout);
    for (;;) {
        if (load(common_, 20, 1) == 0) { fence(); return true; }
        if (io_.now(io_.context) >= deadline) return false;
        io_.wait(io_.context);
        if (!alive()) return false;
    }
}
i64 driver::map(region& area, bool writable) {
    const u64 first = area.offset & ~u64{4095}, within = area.offset - first;
    const u64 length = (within + area.length + 4095) & ~u64{4095};
    if (!length || length > device_mapping_slot_bytes) return device_invalid;
    const device_map_input input{area.bar, first, length, device_memory_read | (writable ? device_memory_write : 0)};
    device_output out{};
    const i64 result = control(device_operation::map, grant_, &input, sizeof(input), &out);
    if (result) return result;
    if (!out.address || out.length < length || out.address > ~u64{0} - within) return device_io;
    area.address = out.address + within;
    return 0;
}
i64 driver::discover() {
    u32 identity = 0, value = 0;
    if (config(0, identity) || identity != 0x10591af4) return device_no_device;
    if (config(4, value) || !(value & 0x100000)) return device_no_device;
    if (config(0x34, value)) return device_io;
    u32 offset = value & 0xff;
    bool seen[64]{};
    for (u32 count = 0; offset && count < 48; ++count) {
        if (offset < 0x40 || offset > 0xfc || (offset & 3) || seen[offset / 4]) return device_invalid;
        seen[offset / 4] = true;
        u32 head = 0;
        if (config(offset, head)) return device_io;
        const u32 next = (head >> 8) & 0xff, bytes = (head >> 16) & 0xff, kind = head >> 24;
        if ((head & 0xff) == 9 && kind >= 1 && kind <= 4) {
            if (bytes < 16 || offset + bytes > 256 || (kind == 2 && bytes < 20)) return device_invalid;
            region candidate{};
            if (config(offset + 4, value)) return device_io;
            candidate.bar = value & 0xff;
            if (candidate.bar >= 6 || config(offset + 8, candidate.offset) ||
                config(offset + 12, candidate.length)) return device_invalid;
            const device_resource_input input{candidate.bar, 0}; device_output out{};
            if (control(device_operation::query, grant_, &input, sizeof(input), &out) ||
                !candidate.length || candidate.offset > out.length ||
                candidate.length > out.length - candidate.offset) return device_invalid;
            region* target = kind == 1 ? &common_ : kind == 2 ? &notify_ : kind == 3 ? &isr_ : &configuration_;
            const u32 minimum = kind == 1 ? 56 : kind == 2 ? 2 : kind == 3 ? 1 : 12;
            const u32 alignment = kind == 1 || kind == 4 ? 4 : kind == 2 ? 2 : 1;
            if (target->length || candidate.length < minimum || candidate.offset % alignment) return device_invalid;
            *target = candidate;
            if (kind == 2 && config(offset + 16, notify_multiplier_)) return device_io;
        }
        offset = next;
    }
    if (offset || !common_.length || !notify_.length || !isr_.length || !configuration_.length) return device_no_device;
    i64 result = map(common_, true);
    if (!result) result = map(notify_, true);
    if (!result) result = map(isr_, false);
    if (!result) result = map(configuration_, false);
    return result;
}
void driver::publish(u32 index, u16 head) {
    auto& ring = queues_[index];
    auto* available = reinterpret_cast<volatile u16*>(dma_ + index * 4096 + available_offset);
    available[2 + ring.available % queue_size] = head;
    fence(); available[1] = ++ring.available; fence();
    store(notify_, ring.notification, 2, index);
}
i64 driver::command(const void* request, u32 bytes, void* response, u32 response_bytes) {
    if (bytes > 64 || !bytes || response_bytes > 64 || response_bytes < 4) return device_invalid;
    for (u32 i = 0; i < bytes; ++i) dma_[control_request_offset + i] = static_cast<const u8*>(request)[i];
    for (u32 i = 0; i < response_bytes; ++i) dma_[control_reply_offset + i] = 0xff;
    auto* descriptors = reinterpret_cast<descriptor*>(dma_);
    descriptors[0] = {physical_ + control_request_offset, bytes, 1, 1};
    descriptors[1] = {physical_ + control_reply_offset, response_bytes, 2, 0};
    publish(0, 0);
    const u64 deadline = after(io_.now(io_.context), command_timeout);
    auto& ring = queues_[0];
    for (;;) {
        if (!alive() || load(common_, 20, 1) != 15) return fail(device_unknown);
        const u16 completed = *reinterpret_cast<volatile u16*>(dma_ + used_offset + 2);
        if (completed != ring.used) {
            fence();
            const auto& element = reinterpret_cast<volatile used_element*>(dma_ + used_offset + 4)[ring.used % queue_size];
            if (u16(completed - ring.used) != 1 || element.id != 0 || element.length != response_bytes)
                return fail(device_unknown);
            ++ring.used;
            if (*reinterpret_cast<volatile u32*>(dma_ + control_reply_offset) != sound_ok) return fail(device_io);
            for (u32 i = 0; i < response_bytes; ++i) static_cast<u8*>(response)[i] = dma_[control_reply_offset + i];
            return 0;
        }
        if (io_.now(io_.context) >= deadline) return fail(device_unknown);
        io_.wait(io_.context);
    }
}
i64 driver::stream_command(u32 code) {
    const u32 request[]{code, stream_}; u32 response = 0;
    return command(request, sizeof(request), &response, sizeof(response));
}
i64 driver::open(const transport& io, u64 grant) {
    if (grant_ || ready_) return device_busy;
    if (failed_) return device_closed;
    if (!grant || !io.control || !io.now || !io.wait || !io.read || !io.write) return device_invalid;
    io_ = io; grant_ = grant;
    i64 result = discover();
    if (result) return fail(result);
    if (!reset()) return fail(device_unknown);
    const device_dma_input allocation{dma_bytes, 4096, device_dma_direction::bidirectional, 0};
    device_output out{};
    result = control(device_operation::dma_alloc, grant_, &allocation, sizeof(allocation), &out);
    if (result) return fail(result);
    if (!out.address || (out.address & 4095) || (out.offset & 4095) || out.length != dma_bytes ||
        out.offset > ~u64{0} - dma_bytes) return fail(device_io);
    dma_ = reinterpret_cast<u8*>(out.address); physical_ = out.offset;
    for (u32 i = 0; i < dma_bytes; ++i) dma_[i] = 0;
    store(common_, 20, 1, 1); store(common_, 20, 1, 3);
    store(common_, 0, 4, 1);
    if (!(load(common_, 4, 4) & 1)) return fail(device_no_device);
    store(common_, 8, 4, 1); store(common_, 12, 4, 1);
    store(common_, 8, 4, 0); store(common_, 12, 4, 0);
    store(common_, 16, 2, 0xffff); store(common_, 20, 1, 11);
    if (load(common_, 20, 1) != 11 || load(common_, 18, 2) < 4 || load(configuration_, 4, 4) == 0)
        return fail(device_no_device);
    for (u32 index = 0; index < 4; ++index) {
        store(common_, 22, 2, index);
        if (load(common_, 24, 2) < queue_size || load(common_, 28, 2)) return fail(device_no_device);
        const u64 notification = load(common_, 30, 2) * u64{notify_multiplier_};
        if ((notification & 1) || notification > notify_.length || 2 > notify_.length - notification)
            return fail(device_invalid);
        queues_[index] = {0, 0, u32(notification)};
        *reinterpret_cast<u16*>(dma_ + index * 4096 + available_offset) = 1;
        store(common_, 24, 2, queue_size); store(common_, 26, 2, 0xffff);
        store_address(32, physical_ + index * 4096);
        store_address(40, physical_ + index * 4096 + available_offset);
        store_address(48, physical_ + index * 4096 + used_offset);
        fence(); store(common_, 28, 2, 1);
        if (load(common_, 28, 2) != 1 || load(common_, 24, 2) != queue_size) return fail(device_io);
    }
    auto* event_descriptors = reinterpret_cast<descriptor*>(dma_ + 4096);
    auto* event_available = reinterpret_cast<u16*>(dma_ + 4096 + available_offset);
    for (u16 i = 0; i < queue_size; ++i) {
        event_descriptors[i] = {physical_ + event_buffer_offset + i * 8u, 8, 2, 0};
        event_available[2 + i] = i;
    }
    fence(); event_available[1] = queues_[1].available = queue_size; fence();
    store(common_, 20, 1, 15);
    if (load(common_, 20, 1) != 15) return fail(device_io);
    store(notify_, queues_[1].notification, 2, 1);
    // Stream zero is explicitly inspected, not assumed to be a playback stream.
    const u32 information[]{pcm_info, 0, 1, 32};
    alignas(8) u8 reply[40]{};
    result = command(information, sizeof(information), reply, 36);
    if (result) return result;
    u64 formats = 0, rates = 0;
    __builtin_memcpy(&formats, reply + 12, 8); __builtin_memcpy(&rates, reply + 20, 8);
    if (!(formats & (1ull << 5)) || !(rates & (1ull << 7)) ||
        reply[28] != 0 || reply[29] > channels || reply[30] < channels) return fail(device_no_device);
    struct parameters { u32 code, stream, buffer, period, features; u8 count, format, rate, reserved; };
    static_assert(sizeof(parameters) == 24);
    const parameters selected{pcm_parameters, stream_, hardware_periods * period_bytes, period_bytes, 0, channels, 5, 7, 0};
    u32 status = 0;
    result = command(&selected, sizeof(selected), &status, sizeof(status));
    if (!result) result = stream_command(pcm_prepare);
    if (result) return result;
    ready_ = true; submitted_ = consumed_ = 0;
    return 0;
}
i64 driver::submit(const void* frames, u32 count) {
    if (!ready_) return device_closed;
    if (!frames || count != period_frames) return device_invalid;
    const i64 checked = poll(); if (checked) return checked;
    u32 slot = 0;
    while (slot < hardware_periods && tx_active_[slot]) ++slot;
    if (slot == hardware_periods) return device_busy;
    if (submitted_ > ~u64{0} - count) return fail(device_resources);
    const u32 offset = pcm_buffer_offset + slot * pcm_slot_bytes;
    *reinterpret_cast<u32*>(dma_ + offset) = stream_;
    for (u32 i = 0; i < period_bytes; ++i) dma_[offset + 4 + i] = static_cast<const u8*>(frames)[i];
    *reinterpret_cast<u32*>(dma_ + offset + 4 + period_bytes) = ~u32{0};
    *reinterpret_cast<u32*>(dma_ + offset + 8 + period_bytes) = 0;
    auto* descriptors = reinterpret_cast<descriptor*>(dma_ + 8192);
    const u16 head = u16(slot * 3);
    descriptors[head] = {physical_ + offset, 4, 1, u16(head + 1)};
    descriptors[head + 1] = {physical_ + offset + 4, period_bytes, 1, u16(head + 2)};
    descriptors[head + 2] = {physical_ + offset + 4 + period_bytes, 8, 2, 0};
    tx_active_[slot] = true; tx_done_[slot] = false; tx_frames_[slot] = count;
    submitted_ += count; tx_end_[slot] = submitted_; publish(2, head);
    if (!running_) {
        const i64 result = stream_command(pcm_start);
        if (result) return result;
        running_ = true;
    }
    return 0;
}
i64 driver::poll() {
    if (!ready_) return device_closed;
    if (!alive() || load(common_, 20, 1) != 15) return fail(device_unknown);
    auto& tx = queues_[2];
    const u16 completed = *reinterpret_cast<volatile u16*>(dma_ + 8192 + used_offset + 2);
    fence();
    if (u16(completed - tx.used) > hardware_periods) return fail(device_unknown);
    while (tx.used != completed) {
        const auto& item = reinterpret_cast<volatile used_element*>(dma_ + 8192 + used_offset + 4)[tx.used % queue_size];
        const u32 id = item.id;
        if ((id != 0 && id != 3) || !tx_active_[id / 3] || tx_done_[id / 3] || item.length != 8)
            return fail(device_unknown);
        const u32 offset = pcm_buffer_offset + (id / 3) * pcm_slot_bytes + 4 + period_bytes;
        if (*reinterpret_cast<volatile u32*>(dma_ + offset) != sound_ok) return fail(device_io);
        tx_done_[id / 3] = true; ++tx.used;
    }
    // A device may publish completions out of order. Do not report an older
    // client's drain complete, or reuse a later slot, across a missing period.
    for (u32 pass = 0; pass < hardware_periods; ++pass) {
        for (u32 slot = 0; slot < hardware_periods; ++slot) {
            if (!tx_active_[slot] || !tx_done_[slot] || tx_end_[slot] - tx_frames_[slot] != consumed_) continue;
            consumed_ = tx_end_[slot]; tx_active_[slot] = tx_done_[slot] = false;
        }
    }
    auto& events = queues_[1];
    const u16 event_completed = *reinterpret_cast<volatile u16*>(dma_ + 4096 + used_offset + 2);
    fence();
    if (u16(event_completed - events.used) > queue_size) return fail(device_unknown);
    bool seen[queue_size]{}; u16 heads[queue_size]{}; u32 count = 0;
    while (events.used != event_completed) {
        const auto& item = reinterpret_cast<volatile used_element*>(dma_ + 4096 + used_offset + 4)[events.used % queue_size];
        const u32 id = item.id;
        if (id >= queue_size || seen[id] || item.length != 8) return fail(device_unknown);
        seen[id] = true; heads[count++] = u16(id); ++events.used;
    }
    for (u32 i = 0; i < count; ++i) publish(1, heads[i]);
    (void)load(isr_, 0, 1);
    return 0;
}
i64 driver::drain(u64 deadline) {
    if (!deadline) return device_invalid;
    for (;;) {
        const i64 result = poll(); if (result) return result;
        if (!in_flight()) return 0;
        if (io_.now(io_.context) >= deadline) return device_timeout;
        io_.wait(io_.context);
    }
}
i64 driver::fail(i64 result) { failed_ = true; (void)close(); return result; }
i64 driver::close() {
    ready_ = false;
    if (!grant_) return 0;
    const bool stopped = reset();
    const i64 result = control(device_operation::close, grant_);
    grant_ = 0; dma_ = nullptr; physical_ = 0; running_ = false;
    common_ = {}; notify_ = {}; isr_ = {}; configuration_ = {};
    for (auto& active : tx_active_) active = false;
    if (!stopped || result) failed_ = true;
    return result ? result : stopped ? 0 : device_unknown;
}
}
