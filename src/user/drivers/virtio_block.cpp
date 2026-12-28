// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "virtio_block.hpp"

namespace xos::virtio_block {
namespace {
constexpr u64 reset_timeout = 1000000000ull, request_timeout = 5000000000ull;
constexpr u32 feature_ro = 1u << 5, feature_block_size = 1u << 6, feature_flush = 1u << 9;
void barrier() { __atomic_thread_fence(__ATOMIC_SEQ_CST); }
// The payload is ordinary coherent DMA memory. Sector sizes are whole
// words, but callers may pass an unaligned FatFs buffer.
static_assert(sector_bytes % sizeof(u64) == 0);
void copy_sectors(u8* destination, const u8* source, u32 bytes) {
    for (u32 offset = 0; offset < bytes; offset += sizeof(u64)) {
        u64 word = 0;
        if (source) __builtin_memcpy(&word, source + offset, sizeof(word));
        __builtin_memcpy(destination + offset, &word, sizeof(word));
    }
}
u64 deadline_after(u64 now, u64 duration) { return now > ~u64{0} - duration ? ~u64{0} : now + duration; }
}

i64 driver::control(device_operation op, u64 token, const void* input, u32 length, device_output* out) {
    if (out) *out = {};
    return io_.control(io_.context, op, token, input, length, out);
}
i64 driver::config(u32 offset, u32& value) {
    const device_resource_input input{device_configuration_index + offset / 4, 0};
    device_output out{};
    const i64 result = control(device_operation::query, grant_, &input, sizeof(input), &out);
    value = static_cast<u32>(out.attributes >> 32);
    return result;
}
u64 driver::load(const region& area, u32 offset, u32 bytes) const {
    return io_.read(io_.context, area.address + offset, bytes);
}
void driver::store(const region& area, u32 offset, u32 bytes, u64 value) {
    io_.write(io_.context, area.address + offset, bytes, value);
}
void driver::store_address(u32 offset, u64 value) {
    store(common_, offset, 4, static_cast<u32>(value));
    store(common_, offset + 4, 4, static_cast<u32>(value >> 32));
}
bool driver::alive() {
    u32 identity = 0;
    return grant_ && config(0, identity) == 0;
}
bool driver::read_geometry(u64& sectors, u32& logical_block_bytes) {
    for (u32 attempt = 0; attempt < 8; ++attempt) {
        const u8 generation = static_cast<u8>(load(common_, 21, 1));
        const u64 low = load(configuration_, 0, 4), high = load(configuration_, 4, 4);
        u32 block_size = sector_bytes;
        if (block_size_feature_) {
            if (configuration_.length < 24) return false;
            block_size = static_cast<u32>(load(configuration_, 20, 4));
        }
        barrier();
        if (generation == load(common_, 21, 1)) {
            const u64 capacity = low | (high << 32);
            if (!capacity || (block_size != sector_bytes && block_size != 4096) ||
                capacity % (block_size / sector_bytes)) return false;
            sectors = capacity;
            logical_block_bytes = block_size;
            return true;
        }
    }
    return false;
}
i64 driver::check() {
    if (!ready_) return device_closed;
    if (active_) return device_busy;
    if (!alive() || load(common_, 20, 1) != 15) return fail(device_closed);
    u64 capacity = 0;
    u32 block_bytes = 0;
    // This profile does not implement online filesystem resize. Retire the
    // old queue rather than sending requests against cached geometry.
    if (!read_geometry(capacity, block_bytes) || capacity != sectors_ ||
        block_bytes != logical_block_bytes_) return fail(device_closed);
    return 0;
}
bool driver::reset() {
    observation_.flags &= ~block_observation::last_reset_confirmed;
    if (!common_.address || !alive()) return false;
    observation_.increment(observation_.reset_attempts);
    store(common_, 20, 1, 0);
    const u64 end = deadline_after(io_.now(io_.context), reset_timeout);
    do {
        if (load(common_, 20, 1) == 0) {
            barrier();
            observation_.increment(observation_.reset_completed);
            observation_.flags |= block_observation::last_reset_confirmed;
            return true;
        }
        if (io_.now(io_.context) >= end) return false;
        io_.wait(io_.context);
        if (!alive()) return false;
    } while (true);
}
i64 driver::map(region& area, bool writable) {
    const u64 first = area.offset & ~u64{4095}, within = area.offset - first;
    const u64 length = (within + area.length + 4095) & ~u64{4095};
    if (!length || length > device_mapping_slot_bytes) return device_invalid;
    const device_map_input input{area.bar, first, length,
        device_memory_read | (writable ? device_memory_write : 0)};
    device_output out{};
    const i64 result = control(device_operation::map, grant_, &input, sizeof(input), &out);
    if (result) return result;
    if (!out.address || out.length < length || out.address > ~u64{0} - within) return device_io;
    area.address = out.address + within;
    return 0;
}
i64 driver::discover() {
    u32 identity = 0, value = 0;
    if (config(0, identity) || static_cast<u16>(identity) != 0x1af4 ||
        (static_cast<u16>(identity >> 16) != 0x1042 && static_cast<u16>(identity >> 16) != 0x1001))
        return device_no_device;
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
            const device_resource_input input{candidate.bar, 0};
            device_output out{};
            if (control(device_operation::query, grant_, &input, sizeof(input), &out) ||
                !candidate.length || candidate.offset > out.length ||
                candidate.length > out.length - candidate.offset) return device_invalid;
            region* target = kind == 1 ? &common_ : kind == 2 ? &notify_ : kind == 3 ? &isr_ : &configuration_;
            const u32 minimum = kind == 1 ? 56 : kind == 2 ? 2 : kind == 3 ? 1 : 8;
            const u32 alignment = kind == 1 || kind == 4 ? 4 : kind == 2 ? 2 : 1;
            if (target->length || candidate.length < minimum || candidate.offset % alignment) return device_invalid;
            *target = candidate;
            if (kind == 2 && config(offset + 16, notify_multiplier_)) return device_io;
        }
        offset = next;
    }
    if (offset || !common_.length || !notify_.length || !isr_.length || !configuration_.length)
        return device_no_device;
    i64 result = map(common_, true);
    if (!result) result = map(notify_, true);
    if (!result) result = map(isr_, false);
    if (!result) result = map(configuration_, false);
    return result;
}

i64 driver::open(const transport& io) {
    if (grant_ || ready_ || active_) return device_busy;
    if (failed_) return device_closed; // No silent regrant after an uncertain request.
    if (!io.control || !io.now || !io.wait || !io.read || !io.write) return device_invalid;
    io_ = io;
    device_output out{};
    i64 result = control(device_operation::bootstrap_claim, 0, nullptr, 0, &out);
    if (result) return result;
    grant_ = out.token;
    if (!grant_ || (out.rights & (device_right_query | device_right_mmio | device_right_dma)) !=
        (device_right_query | device_right_mmio | device_right_dma)) return fail(device_denied);
    result = discover();
    if (result) return fail(result);
    if (!reset()) return fail(device_unknown);
    // Firmware may have left an enabled queue. The kernel admits the sealed
    // bootstrap grant with bus mastering disabled, and permits its first DMA
    // activation only while the independently observed device status is zero.
    // Keep that proof visible until allocation has completed; negotiate and
    // publish our queue only afterwards.
    const device_dma_input input{dma_bytes, 4096, device_dma_direction::bidirectional, 0};
    result = control(device_operation::dma_alloc, grant_, &input, sizeof(input), &out);
    if (result) return fail(result);
    if (!out.address || (out.address & 4095) || (out.offset & 4095) || out.length != dma_bytes ||
        out.offset > ~u64{0} - dma_bytes) return fail(device_io);
    dma_ = reinterpret_cast<u8*>(out.address); dma_physical_ = out.offset;
    store(common_, 20, 1, 1);
    store(common_, 20, 1, 3);
    store(common_, 0, 4, 1);
    if (!(load(common_, 4, 4) & 1)) return fail(device_no_device); // VIRTIO_F_VERSION_1
    store(common_, 0, 4, 0);
    const u32 offered = static_cast<u32>(load(common_, 4, 4));
    if (!(offered & feature_flush)) return fail(device_no_device);
    const u32 accepted = offered & (feature_ro | feature_block_size | feature_flush);
    read_only_ = (accepted & feature_ro) != 0;
    block_size_feature_ = (accepted & feature_block_size) != 0;
    store(common_, 8, 4, 1); store(common_, 12, 4, 1);
    store(common_, 8, 4, 0); store(common_, 12, 4, accepted);
    store(common_, 16, 2, 0xffff); // No MSI-X vector; this profile polls.
    store(common_, 20, 1, 11);
    if (load(common_, 20, 1) != 11) return fail(device_io);
    if (!read_geometry(sectors_, logical_block_bytes_)) return fail(device_no_device);
    observation_.sectors = sectors_;
    observation_.logical_block_bytes = logical_block_bytes_;
    observation_.flags |= block_observation::geometry_known;
    store(common_, 22, 2, 0);
    if (load(common_, 18, 2) < 1 || load(common_, 24, 2) < queue_size || load(common_, 28, 2))
        return fail(device_no_device);
    const u64 notification = load(common_, 30, 2) * static_cast<u64>(notify_multiplier_);
    if (notification & 1 || notification > notify_.length || 2 > notify_.length - notification)
        return fail(device_invalid);
    notify_offset_ = static_cast<u32>(notification);
    for (u32 index = 0; index < dma_bytes; ++index) dma_[index] = 0;
    *reinterpret_cast<u16*>(dma_ + available_offset) = 1; // VIRTQ_AVAIL_F_NO_INTERRUPT
    available_ = used_ = 0;
    store(common_, 24, 2, queue_size); store(common_, 26, 2, 0xffff);
    store_address(32, dma_physical_); store_address(40, dma_physical_ + available_offset);
    store_address(48, dma_physical_ + used_offset);
    barrier(); store(common_, 28, 2, 1);
    if (load(common_, 28, 2) != 1 || load(common_, 24, 2) != queue_size) return fail(device_io);
    store(common_, 20, 1, 15);
    if (load(common_, 20, 1) != 15) return fail(device_io);
    ready_ = true;
    return 0;
}

i64 driver::fail(i64 result) {
    if (active_) observation_.increment(observation_.failures);
    failed_ = true;
    (void)close();
    return result;
}
i64 driver::close() {
    ready_ = false;
    if (!grant_) return reopen_blocked_ ? device_unknown : 0;
    // The kernel independently observes reset status zero before returning DMA
    // pages. If reset stalls, close quarantines them. Never dma_release a live ring.
    const bool stopped = reset();
    const i64 result = control(device_operation::close, grant_);
    grant_ = 0; dma_ = nullptr; dma_physical_ = 0;
    common_ = {}; notify_ = {}; isr_ = {}; configuration_ = {};
    sectors_ = 0; logical_block_bytes_ = 0; active_ = false;
    if (!stopped || result) failed_ = reopen_blocked_ = true;
    observation_.flags |= block_observation::close_result_known;
    observation_.last_close_result = result ? result : stopped ? 0 : device_unknown;
    return observation_.last_close_result;
}
i64 driver::reopen(const transport& io) {
    if (grant_ || ready_ || active_) return device_busy;
    if (reopen_blocked_) return device_unknown;
    // The old request result and counters survive. Recovery never republishes
    // its descriptor or treats an unknown write as absent from the medium.
    failed_ = false; read_only_ = false; block_size_feature_ = false;
    notify_multiplier_ = notify_offset_ = 0;
    available_ = used_ = 0;
    return open(io);
}
i64 driver::read(u64 sector, void* data, u32 count, u64 deadline) {
    return record_result(request(0, sector, data, count, deadline));
}
i64 driver::write(u64 sector, const void* data, u32 count, u64 deadline) {
    return record_result(request(1, sector, const_cast<void*>(data), count, deadline));
}
i64 driver::flush(u64 deadline) { return record_result(request(4, 0, nullptr, 0, deadline)); }
i64 driver::record_result(i64 result) {
    observation_.last_result = result;
    observation_.flags |= block_observation::result_known;
    return result;
}
block_observation::snapshot driver::observe() const {
    auto result = observation_;
    result.backend = block_observation::backend_virtio;
    result.flags |= block_observation::counters_known;
    if (ready_) result.flags |= block_observation::ready;
    if (failed_) result.flags |= block_observation::failed;
    if (read_only_) result.flags |= block_observation::read_only;
    result.queue_capacity = queue_size;
    result.in_flight = active_ ? 1 : 0;
    result.available_index = available_;
    result.used_index = used_;
    return result;
}

i64 driver::request(u32 type, u64 sector, void* data, u32 count, u64 deadline) {
    if (!ready_) return device_closed;
    if (active_) return device_busy;
    if (type != 4 && (!data || !count || count > max_sectors || sector >= sectors_ || count > sectors_ - sector))
        return device_invalid;
    // No read/modify/write emulation: callers must submit complete logical
    // blocks. Keep the sector value in protocol units when writing the header.
    const u32 block_sectors = logical_block_bytes_ / sector_bytes;
    if (type != 4 && (sector % block_sectors || count % block_sectors)) return device_invalid;
    if (type == 1 && read_only_) return device_denied;
    const u64 now = io_.now(io_.context);
    if (!deadline) deadline = deadline_after(now, request_timeout);
    if (now >= deadline) return device_timeout; // No descriptor has been published.
    const i64 checked = check();
    if (checked) return checked;
    auto* used_index = reinterpret_cast<volatile u16*>(dma_ + used_offset + 2);
    if (*used_index != used_) return fail(device_io);
    const u32 bytes = count * sector_bytes;
    auto* descriptors = reinterpret_cast<descriptor*>(dma_);
    *reinterpret_cast<u32*>(dma_ + header_offset) = type;
    *reinterpret_cast<u32*>(dma_ + header_offset + 4) = 0;
    *reinterpret_cast<u64*>(dma_ + header_offset + 8) = sector;
    if (type == 1) copy_sectors(dma_ + data_offset, static_cast<const u8*>(data), bytes);
    // A failed read must never disclose bytes left by an older request.
    if (type == 0) copy_sectors(dma_ + data_offset, nullptr, bytes);
    dma_[status_offset] = 0xff;
    descriptors[0] = {dma_physical_ + header_offset, 16, 1, static_cast<u16>(type == 4 ? 2 : 1)};
    descriptors[1] = {dma_physical_ + data_offset, bytes, static_cast<u16>(type == 0 ? 3 : 1), 2};
    descriptors[2] = {dma_physical_ + status_offset, 1, 2, 0};
    auto* available = reinterpret_cast<volatile u16*>(dma_ + available_offset);
    available[2 + available_ % queue_size] = 0;
    active_ = true; barrier();
    available[1] = ++available_; barrier();
    observation_.increment(observation_.submitted);
    if (type == 4) observation_.increment(observation_.flush_submitted);
    store(notify_, notify_offset_, 2, 0);
#ifdef XOS_VZ_BLOCK_RECHECKS
    // VZ often completes just after the first used-index read. Keep the
    // normal device checks and deadline on every retry, including flush.
    u32 rechecks = XOS_VZ_BLOCK_RECHECKS;
#else
    bool first_poll = true;
#endif
    for (;;) {
        if (!alive()) return fail(device_unknown);
        if (load(common_, 20, 1) != 15) return fail(device_unknown);
        u64 capacity = 0;
        u32 block_bytes = 0;
        if (!read_geometry(capacity, block_bytes) || capacity != sectors_ ||
            block_bytes != logical_block_bytes_) return fail(device_unknown);
        const u16 observed = *used_index;
        if (observed != used_) {
            barrier();
            const auto* element = reinterpret_cast<volatile used_element*>(dma_ + used_offset + 4) + used_ % queue_size;
            const u32 id = element->id, length = element->length;
            const u8 status = *reinterpret_cast<volatile u8*>(dma_ + status_offset);
            const u32 maximum = type == 0 ? bytes + 1 : 1;
            // Exactly one head is in flight. Device-provided IDs/lengths never
            // become array indexes or read-copy lengths without validation.
            if (static_cast<u16>(observed - used_) != 1 || id != 0 || !length || length > maximum ||
                status > 2 || (status == 0 && length != maximum)) return fail(device_unknown);
            ++used_; active_ = false;
            observation_.increment(observation_.completed);
            (void)load(isr_, 0, 1);
            if (status) { observation_.increment(observation_.failures); return device_io; }
            if (type == 4) observation_.increment(observation_.flush_completed);
            if (type == 0) copy_sectors(static_cast<u8*>(data), dma_ + data_offset, bytes);
            return 0;
        }
        if (io_.now(io_.context) >= deadline) return fail(device_unknown);
#ifdef XOS_VZ_BLOCK_RECHECKS
        if (rechecks) { --rechecks; continue; }
#else
        // Short completions can arrive between the first check and a timer
        // tick. Probe only DMA memory, once per request, then revalidate the
        // device and descriptor through the normal completion path.
        if (first_poll) {
            first_poll = false;
            for (u32 probe = 0; probe < 16384 && *used_index == used_; ++probe) {}
            continue;
        }
#endif
        io_.wait(io_.context);
    }
}
}
