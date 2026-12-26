// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "nvme_block.hpp"

namespace xos::nvme_block {
namespace {
constexpr u64 request_timeout = 5000000000ull;
constexpr u32 namespace_id = 1;
void barrier() { __atomic_thread_fence(__ATOMIC_SEQ_CST); }
u64 after(u64 now, u64 duration) { return now > ~u64{0} - duration ? ~u64{0} : now + duration; }
u64 little(const u8* data, u32 bytes) {
    u64 result = 0;
    for (u32 i = 0; i < bytes; ++i) result |= u64{data[i]} << (8 * i);
    return result;
}
}
i64 driver::control(device_operation op, u64 token, const void* in, u32 bytes, device_output* out) {
    if (out) *out = {};
    return io_.control(io_.context, op, token, in, bytes, out);
}
i64 driver::config(u32 offset, u32& value) {
    const device_resource_input input{device_configuration_index + offset / 4, 0};
    device_output out{};
    const i64 result = control(device_operation::query, grant_, &input, sizeof(input), &out);
    value = static_cast<u32>(out.attributes >> 32);
    return result;
}
u32 driver::load(u32 offset) const { return static_cast<u32>(io_.read(io_.context, registers_ + offset, 4)); }
void driver::store(u32 offset, u32 value) { io_.write(io_.context, registers_ + offset, 4, value); }
void driver::store_address(u32 offset, u64 value) {
    store(offset, static_cast<u32>(value)); store(offset + 4, static_cast<u32>(value >> 32));
}
bool driver::alive() {
    u32 identity = 0;
    return grant_ && config(0, identity) == 0 && static_cast<u16>(identity) != 0xffff;
}
bool driver::controller_ready() {
    if (!registers_ || !alive()) return false;
    const u32 status = load(0x1c), configuration = load(0x14);
    return status != ~u32{0} && configuration != ~u32{0} &&
        (status & 3) == 1 && (configuration & 1);
}
bool driver::wait_ready(bool enabled, u64 deadline) {
    do {
        if (!alive()) return false;
        const u32 status = load(0x1c);
        if (status == ~u32{0}) return false;
        if ((status & 1) == static_cast<u32>(enabled)) { barrier(); return true; }
        if (io_.now(io_.context) >= deadline) return false;
        io_.wait(io_.context);
    } while (true);
}
bool driver::reset() {
    observation_.flags &= ~block_observation::last_reset_confirmed;
    if (!registers_ || !alive()) return false;
    const u32 configuration = load(0x14);
    if (configuration == ~u32{0}) return false;
    // Do not toggle EN while an earlier enable transition is unresolved.
    if ((configuration & 1) && !wait_ready(true, after(io_.now(io_.context), reset_timeout_))) return false;
    observation_.increment(observation_.reset_attempts);
    store(0x14, configuration & ~1u);
    if (!wait_ready(false, after(io_.now(io_.context), reset_timeout_))) return false;
    observation_.increment(observation_.reset_completed);
    observation_.flags |= block_observation::last_reset_confirmed;
    return true;
}
i64 driver::submit(queue& pending, command& entry, u64 deadline, bool observed) {
    if (io_.now(io_.context) >= deadline) return device_timeout;
    if (!controller_ready()) return fail(observed ? device_closed : device_io);
    auto* completion_entry = reinterpret_cast<volatile completion*>(dma_ + pending.cq_offset) + pending.head;
    if ((completion_entry->status & 1) == pending.phase) return fail(device_unknown);
    const u16 command_id = pending.next_command++;
    entry.words[0] = (entry.words[0] & 0xffffu) | (u32{command_id} << 16);
    reinterpret_cast<command*>(dma_ + pending.sq_offset)[pending.tail] = entry;
    pending.tail = static_cast<u16>((pending.tail + 1) % queue_size);
    if (observed) {
        active_ = true;
        observation_.increment(observation_.submitted);
        if ((entry.words[0] & 0xff) == 0) observation_.increment(observation_.flush_submitted);
    }
    barrier(); store(0x1000 + 2 * pending.id * stride_, pending.tail);
    for (;;) {
        if (!controller_ready()) return fail(device_unknown);
        const u16 status = completion_entry->status;
        if ((status & 1) == pending.phase) {
            barrier();
            if (completion_entry->command_id != command_id || completion_entry->sq_id != pending.id ||
                completion_entry->sq_head != pending.tail) return fail(device_unknown);
            pending.head = static_cast<u16>((pending.head + 1) % queue_size);
            if (!pending.head) pending.phase = !pending.phase;
            barrier(); store(0x1000 + (2 * pending.id + 1) * stride_, pending.head);
            if (observed) observation_.increment(observation_.completed);
            if (status & ~u16{1}) {
                if (observed) { observation_.increment(observation_.failures); active_ = false; }
                return device_io;
            }
            if (observed && (entry.words[0] & 0xff) == 0) observation_.increment(observation_.flush_completed);
            return 0;
        }
        if (io_.now(io_.context) >= deadline) return fail(device_unknown);
        io_.wait(io_.context);
    }
}
i64 driver::identify(u32 kind, u64 deadline) {
    for (u32 i = 0; i < 4096; ++i) dma_[identify_offset + i] = 0;
    command entry{};
    entry.words[0] = 6;
    entry.words[1] = kind ? 0 : namespace_id;
    entry.words[6] = static_cast<u32>(dma_address_ + identify_offset);
    entry.words[7] = static_cast<u32>((dma_address_ + identify_offset) >> 32);
    entry.words[10] = kind;
    return submit(admin_, entry, deadline);
}
i64 driver::geometry(u64& sectors, u32& bytes, bool& read_only, u64 deadline) {
    const i64 result = identify(0, deadline);
    if (result) return result;
    const u8* ns = dma_ + identify_offset;
    const u64 blocks = little(ns, 8), capacity = little(ns + 8, 8);
    const u32 format = ns[26] & 15;
    if (!blocks || !capacity || capacity > blocks || ns[25] >= 16 || format > ns[25] ||
        (ns[26] & 0xf0) || (ns[29] & 7)) return device_no_device;
    const u8* lba = ns + 128 + 4 * format;
    if (little(lba, 2) || (lba[2] != 9 && lba[2] != 12)) return device_no_device;
    bytes = u32{1} << lba[2];
    const u32 ratio = bytes / 512;
    if (blocks > ~u64{0} / ratio) return device_no_device;
    sectors = blocks * ratio; read_only = (ns[99] & 1) != 0;
    return 0;
}
i64 driver::validate_geometry(u64 deadline) {
    u64 sectors = 0; u32 bytes = 0; bool read_only = false;
    const i64 result = geometry(sectors, bytes, read_only, deadline);
    if (result || sectors != sectors_ || bytes != logical_block_bytes_ || read_only != read_only_)
        return fail(active_ ? device_unknown : device_closed);
    return 0;
}
i64 driver::check() {
    if (!ready_) return device_closed;
    if (active_) return device_busy;
    return validate_geometry(after(io_.now(io_.context), request_timeout));
}
i64 driver::open(const transport& io) {
    if (grant_ || ready_ || active_) return device_busy;
    if (failed_) return device_closed;
    if (!io.control || !io.now || !io.wait || !io.read || !io.write) return device_invalid;
    io_ = io;
    device_output out{};
    i64 result = control(device_operation::bootstrap_claim, 0, nullptr, 0, &out);
    if (result) return result;
    grant_ = out.token;
    if (!grant_ || (out.rights & 7) != 7) return fail(device_denied);
    u32 value = 0;
    if (config(8, value) || (value >> 8) != 0x010802 || config(12, value) || (value & 0x7f0000))
        return fail(device_no_device);
    const device_resource_input resource{0, 0};
    result = control(device_operation::query, grant_, &resource, sizeof(resource), &out);
    if (result || !(out.attributes & device_attribute_mmio) || out.length < 8192) return fail(device_no_device);
    register_bytes_ = out.length < 0x100000 ? out.length : 0x100000;
    const device_map_input mapping{0, 0, register_bytes_, device_memory_read | device_memory_write};
    result = control(device_operation::map, grant_, &mapping, sizeof(mapping), &out);
    if (result) return fail(result);
    if (!out.address || (out.address & 4095) || out.length < register_bytes_ ||
        out.address > ~u64{0} - register_bytes_) return fail(device_io);
    registers_ = out.address;
    const u64 capabilities = u64{load(0)} | (u64{load(4)} << 32);
    stride_ = 4u << ((capabilities >> 32) & 15);
    const u32 timeout = static_cast<u32>((capabilities >> 24) & 255);
    reset_timeout_ = u64{timeout ? timeout : 1} * 500000000;
    if ((capabilities & 0xffff) < queue_size - 1 || !(capabilities & (u64{1} << 37)) ||
        ((capabilities >> 48) & 15) || 0x1000u + 3 * stride_ + 4 > register_bytes_ ||
        load(8) < 0x10000) return fail(device_no_device);
    if (!reset()) return fail(device_unknown);
    const device_dma_input allocation{dma_bytes, 4096, device_dma_direction::bidirectional, 0};
    result = control(device_operation::dma_alloc, grant_, &allocation, sizeof(allocation), &out);
    if (result) return fail(result);
    if (!out.address || (out.address & 4095) || (out.offset & 4095) || out.length != dma_bytes ||
        out.offset > ~u64{0} - dma_bytes) return fail(device_io);
    dma_ = reinterpret_cast<u8*>(out.address); dma_address_ = out.offset;
    for (u32 i = 0; i < dma_bytes; ++i) dma_[i] = 0;
    admin_ = {admin_sq_offset, admin_cq_offset, 0, 0, 0, 1, true};
    data_ = {io_sq_offset, io_cq_offset, 1, 0, 0, 1, true};
    store(0x0c, ~u32{0}); // poll; do not enable INTx or MSI/MSI-X
    store(0x24, (queue_size - 1) | ((queue_size - 1) << 16));
    store_address(0x28, dma_address_ + admin_sq_offset);
    store_address(0x30, dma_address_ + admin_cq_offset);
    barrier(); store(0x14, 1 | (6 << 16) | (4 << 20));
    if (!wait_ready(true, after(io_.now(io_.context), reset_timeout_)) || !controller_ready()) return fail(device_io);
    result = identify(1, after(io_.now(io_.context), request_timeout));
    if (result) return fail(result);
    const u8* controller = dma_ + identify_offset;
    if (!little(controller + 516, 4) || (controller[512] & 15) > 6 || (controller[512] >> 4) < 6 ||
        (controller[513] & 15) > 4 || (controller[513] >> 4) < 4) return fail(device_no_device);
    result = geometry(sectors_, logical_block_bytes_, read_only_, after(io_.now(io_.context), request_timeout));
    if (result) return fail(result);
    command entry{};
    entry.words[0] = 9; entry.words[10] = 7; // Number of Queues: one SQ and one CQ
    result = submit(admin_, entry, after(io_.now(io_.context), request_timeout));
    if (result) return fail(result);
    entry = {}; entry.words[0] = 5; // Create I/O Completion Queue, physically contiguous, no interrupt
    entry.words[6] = static_cast<u32>(dma_address_ + io_cq_offset);
    entry.words[7] = static_cast<u32>((dma_address_ + io_cq_offset) >> 32);
    entry.words[10] = 1 | ((queue_size - 1) << 16); entry.words[11] = 1;
    result = submit(admin_, entry, after(io_.now(io_.context), request_timeout));
    if (result) return fail(result);
    entry = {}; entry.words[0] = 1; // Create I/O Submission Queue associated with CQ 1
    entry.words[6] = static_cast<u32>(dma_address_ + io_sq_offset);
    entry.words[7] = static_cast<u32>((dma_address_ + io_sq_offset) >> 32);
    entry.words[10] = 1 | ((queue_size - 1) << 16); entry.words[11] = 1 | (1 << 16);
    result = submit(admin_, entry, after(io_.now(io_.context), request_timeout));
    if (result) return fail(result);
    observation_.sectors = sectors_; observation_.logical_block_bytes = logical_block_bytes_;
    observation_.flags |= block_observation::geometry_known;
    ready_ = true;
    return 0;
}
i64 driver::fail(i64 result) {
    if (active_) observation_.increment(observation_.failures);
    failed_ = true; (void)close(); return result;
}
i64 driver::close() {
    ready_ = false;
    if (!grant_) return reopen_blocked_ ? device_unknown : 0;
    const bool stopped = reset();
    const i64 result = control(device_operation::close, grant_);
    grant_ = registers_ = register_bytes_ = dma_address_ = sectors_ = 0;
    dma_ = nullptr; logical_block_bytes_ = 0; active_ = false;
    if (!stopped || result) failed_ = reopen_blocked_ = true;
    observation_.flags |= block_observation::close_result_known;
    observation_.last_close_result = result ? result : stopped ? 0 : device_unknown;
    return observation_.last_close_result;
}
i64 driver::reopen(const transport& io) {
    if (grant_ || ready_ || active_) return device_busy;
    if (reopen_blocked_) return device_unknown;
    failed_ = read_only_ = false;
    return open(io);
}
i64 driver::record_result(i64 result) {
    observation_.last_result = result; observation_.flags |= block_observation::result_known; return result;
}
i64 driver::read(u64 sector, void* bytes, u32 count, u64 deadline) { return record_result(request(2, sector, bytes, count, deadline)); }
i64 driver::write(u64 sector, const void* bytes, u32 count, u64 deadline) {
    return record_result(request(1, sector, const_cast<void*>(bytes), count, deadline));
}
i64 driver::flush(u64 deadline) { return record_result(request(0, 0, nullptr, 0, deadline)); }
i64 driver::request(u8 opcode, u64 sector, void* bytes, u32 count, u64 deadline) {
    if (!ready_) return device_closed;
    if (active_) return device_busy;
    const u32 ratio = logical_block_bytes_ / 512;
    if (opcode && (!bytes || !count || count > 8 || sector >= sectors_ || count > sectors_ - sector ||
                   sector % ratio || count % ratio)) return device_invalid;
    if (opcode == 1 && read_only_) return device_denied;
    const u64 now = io_.now(io_.context);
    if (!deadline) deadline = after(now, request_timeout);
    if (now >= deadline) return device_timeout;
    const i64 checked = validate_geometry(deadline);
    if (checked) return checked;
    command entry{}; entry.words[0] = opcode; entry.words[1] = namespace_id;
    if (opcode) {
        for (u32 i = 0; i < count * 512; ++i)
            dma_[data_offset + i] = opcode == 1 ? static_cast<const u8*>(bytes)[i] : 0;
        entry.words[6] = static_cast<u32>(dma_address_ + data_offset);
        entry.words[7] = static_cast<u32>((dma_address_ + data_offset) >> 32);
        const u64 lba = sector / ratio;
        entry.words[10] = static_cast<u32>(lba); entry.words[11] = static_cast<u32>(lba >> 32);
        entry.words[12] = count / ratio - 1;
    }
    const i64 result = submit(data_, entry, deadline, true);
    if (result) return result;
    const i64 current = validate_geometry(deadline);
    if (current) return current;
    active_ = false;
    if (opcode == 2) for (u32 i = 0; i < count * 512; ++i) static_cast<u8*>(bytes)[i] = dma_[data_offset + i];
    return 0;
}
block_observation::snapshot driver::observe() const {
    auto result = observation_;
    result.backend = block_observation::backend_nvme;
    result.flags |= block_observation::counters_known;
    if (ready_) result.flags |= block_observation::ready;
    if (failed_) result.flags |= block_observation::failed;
    if (read_only_) result.flags |= block_observation::read_only;
    result.queue_capacity = queue_size; result.in_flight = active_ ? 1 : 0;
    result.available_index = data_.tail; result.used_index = data_.head;
    return result;
}
}
