// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Device-side model around the production driver. DMA addresses deliberately
// differ from host pointers; incorrect physical-pointer dereferences fail.
#include "drivers/virtio_block.hpp"
#include "services/block_backend.hpp"
#include "ff.h"
#include "diskio.h"
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <initializer_list>

using namespace xos;
namespace vb = xos::virtio_block;
namespace {
unsigned assertions = 0;
void require(bool value, const char* stage) {
    ++assertions;
    if (!value) { std::fprintf(stderr, "FAIL %s\n", stage); std::exit(1); }
}
enum class completion { good, io_error, unsupported, bad_id, long_length, short_length,
                        zero_length, bad_index, bad_status, stalled, needs_reset };
struct model {
    alignas(4096) u8 registers[16384]{};
    alignas(4096) u8 memory[vb::dma_bytes]{};
    u8 disk[128 * vb::sector_bytes]{};
    u32 configuration[64]{};
    u32 low_features = (1u << 9) | (1u << 6), high_features = 1;
    u32 feature_select = 0, accepted_select = 0, accepted[2]{};
    u16 maximum_queue = 16, completions = 0;
    u64 time = 1000, physical = 0x400000, allocation_bytes = 0;
    unsigned claims = 0, allocations = 0, closes = 0, resets = 0, quarantines = 0, requests = 0, flushes = 0;
    bool claimed = false, closed = false, reject_features = false, refuse_reset = false, refuse_initial_reset = false;
    bool unstable_config = false, deny_claim = false, malformed_dma = false, reset_seen_before_dma = false;
    u32 delay_checks = 0, pending_checks = 0;
    bool resize_on_notify = false;
    bool defer_index = false, pending_index = false;
    u32 block_size_on_notify = 0;
    completion next = completion::good;
    const vb::driver* observer = nullptr;
    block_observation::snapshot at_notify{};

    model() {
        configuration[0] = 0x10421af4;
        configuration[1] = 0x00100000;
        configuration[0x34 / 4] = 0x40;
        capability(0x40, 0x50, 1, 16, 0, 56);
        capability(0x50, 0x64, 2, 20, 4096, 64);
        configuration[0x60 / 4] = 4;
        capability(0x64, 0x74, 3, 16, 8192, 1);
        capability(0x74, 0, 4, 16, 12288, 24);
        put(18, 2, 1); put(24, 2, maximum_queue); put(30, 2, 2);
        put(12288, 4, 128); put(12288 + 20, 4, 512);
        for (unsigned i = 0; i < sizeof(disk); ++i) disk[i] = static_cast<u8>(i * 17 + i / 512);
    }
    void capability(u32 offset, u32 following, u32 kind, u32 length, u32 start, u32 bytes) {
        configuration[offset / 4] = 9 | (following << 8) | (length << 16) | (kind << 24);
        configuration[offset / 4 + 1] = 0;
        configuration[offset / 4 + 2] = start;
        configuration[offset / 4 + 3] = bytes;
    }
    u64 get(u64 offset, u32 bytes) const {
        require(offset <= sizeof(registers) && bytes <= sizeof(registers) - offset, "MMIO read bounds");
        u64 value = 0; std::memcpy(&value, registers + offset, bytes); return value;
    }
    void put(u64 offset, u32 bytes, u64 value) {
        require(offset <= sizeof(registers) && bytes <= sizeof(registers) - offset, "MMIO write bounds");
        std::memcpy(registers + offset, &value, bytes);
    }
    u8* dma(u64 address, u32 bytes) {
        require(address >= physical && address - physical <= sizeof(memory) &&
                bytes <= sizeof(memory) - (address - physical), "device DMA bounds");
        return memory + (address - physical);
    }
    void notify() {
        ++requests;
        if (observer) at_notify = observer->observe();
        require(get(20, 1) == 15 && get(28, 2) == 1, "DRIVER_OK before notification");
        require(get(32, 8) == physical && get(40, 8) == physical + vb::available_offset &&
                get(48, 8) == physical + vb::used_offset, "device sees physical ring addresses");
        require(accepted[1] == 1 && (accepted[0] & (1u << 9)), "VERSION_1 and FLUSH accepted");
        require(get(16, 2) == 0xffff && get(26, 2) == 0xffff, "polling vectors");
        const auto* descriptors = reinterpret_cast<const vb::descriptor*>(memory);
        const auto* available = reinterpret_cast<const u16*>(memory + vb::available_offset);
        require(available[0] == 1 && static_cast<u16>(available[1] - completions) == 1 &&
                available[2 + completions % vb::queue_size] == 0, "one published head and interrupt suppression");
        require(descriptors[0].flags == 1 && descriptors[0].length == 16 &&
                descriptors[2].flags == 2 && descriptors[2].length == 1, "header and status descriptor directions");
        const auto* header = dma(descriptors[0].address, descriptors[0].length);
        u32 type = 0; u64 sector = 0;
        std::memcpy(&type, header, 4); std::memcpy(&sector, header + 8, 8);
        require(*reinterpret_cast<const u32*>(header + 4) == 0, "reserved header is zero");
        u32 written = 1;
        if (type == 4) {
            ++flushes;
            require(sector == 0 && descriptors[0].next == 2, "FLUSH omits data descriptor");
        } else {
            require(type <= 1 && descriptors[0].next == 1 && descriptors[1].next == 2 &&
                    descriptors[1].length && descriptors[1].length <= vb::sector_bytes * vb::max_sectors &&
                    descriptors[1].length % vb::sector_bytes == 0, "bounded data chain");
            require(descriptors[1].flags == (type == 0 ? 3 : 1), "read/write data direction");
            const u32 logical_bytes = accepted[0] & (1u << 6) ? get(12288 + 20, 4) : 512;
            require(sector % (logical_bytes / 512) == 0 && descriptors[1].length % logical_bytes == 0,
                    "request uses complete aligned logical blocks in 512-byte protocol sectors");
            auto* buffer = dma(descriptors[1].address, descriptors[1].length);
            require(sector < 128 && descriptors[1].length <= sizeof(disk) - sector * 512, "disk request extent");
            if (type == 0) { std::memcpy(buffer, disk + sector * 512, descriptors[1].length); written += descriptors[1].length; }
            else std::memcpy(disk + sector * 512, buffer, descriptors[1].length);
        }
        if (resize_on_notify) put(12288, 4, 64);
        if (block_size_on_notify) put(12288 + 20, 4, block_size_on_notify);
        if (next == completion::needs_reset) { put(20, 1, 79); return; }
        if (next == completion::stalled) return;
        *dma(descriptors[2].address, 1) = next == completion::io_error ? 1 :
            next == completion::unsupported ? 2 : next == completion::bad_status ? 7 : 0;
        auto* used = reinterpret_cast<vb::used_element*>(memory + vb::used_offset + 4);
        used[completions % vb::queue_size] = {next == completion::bad_id ? 8u : 0u,
            next == completion::long_length ? written + 1 : next == completion::short_length ? written - 1 :
            next == completion::zero_length ? 0 : written};
        completions = static_cast<u16>(completions + (next == completion::bad_index ? 2 : 1));
        if (defer_index) {
            pending_index = true;
            return;
        }
        *reinterpret_cast<u16*>(memory + vb::used_offset + 2) = completions;
    }
    static i64 control(void* context, device_operation op, u64 token, const void* input, u32 bytes, device_output* out) {
        auto& m = *static_cast<model*>(context);
        if (op == device_operation::bootstrap_claim) {
            ++m.claims;
            require(!token && !input && !bytes && out, "claim has no caller-selected authority");
            if (m.deny_claim) return device_denied;
            if (m.quarantines) return device_unknown;
            if (m.claimed) return device_busy;
            m.claimed = true; m.closed = false;
            out->token = 1; out->rights = device_right_query | device_right_mmio | device_right_dma;
            return 0;
        }
        if (!m.claimed || m.closed || token != 1) return device_stale;
        if (op == device_operation::query) {
            require(bytes == sizeof(device_resource_input), "query request shape");
            const auto index = static_cast<const device_resource_input*>(input)->index;
            if (index >= device_configuration_index && index < device_configuration_index + 64)
                out->attributes = static_cast<u64>(m.configuration[index - device_configuration_index]) << 32;
            else if (index == 0) { out->length = sizeof(m.registers); out->attributes = device_attribute_mmio; }
            else return device_no_device;
            return 0;
        }
        if (op == device_operation::map) {
            const auto& request = *static_cast<const device_map_input*>(input);
            require(bytes == sizeof(request) && request.index == 0 && !(request.offset & 4095) &&
                    request.offset <= sizeof(m.registers) && request.length <= sizeof(m.registers) - request.offset,
                    "BAR mapping is page-bounded");
            out->address = reinterpret_cast<u64>(m.registers + request.offset); out->length = request.length; return 0;
        }
        if (op == device_operation::dma_alloc) {
            const auto& request = *static_cast<const device_dma_input*>(input);
            require(bytes == sizeof(request) && request.length == vb::dma_bytes && request.alignment == 4096 &&
                    request.direction == device_dma_direction::bidirectional, "bounded bidirectional DMA request");
            require(m.resets && m.get(20, 1) == 0, "observed reset zero precedes DMA activation and negotiation");
            ++m.allocations; m.allocation_bytes = request.length; m.reset_seen_before_dma = true;
            out->address = reinterpret_cast<u64>(m.memory); out->length = vb::dma_bytes;
            out->offset = m.physical + (m.malformed_dma ? 1 : 0); return 0;
        }
        if (op == device_operation::close) {
            ++m.closes; m.closed = true;
            if (m.get(20, 1) != 0) { ++m.quarantines; return device_unknown; }
            m.claimed = false; return 0;
        }
        require(false, "no unsafe DMA release or unexpected device operation"); return device_invalid;
    }
    static u64 now(void* context) {
        auto& m = *static_cast<model*>(context);
        // Publish just as the driver checks its deadline after a missed poll.
        if (m.pending_index) {
            *reinterpret_cast<u16*>(m.memory + vb::used_offset + 2) = m.completions;
            m.pending_index = false;
        }
        // Complete just after a miss on the used ring.
        if (m.pending_checks && !--m.pending_checks) m.notify();
        return m.time;
    }
    static void wait(void* context) { static_cast<model*>(context)->time += 100000000; }
    static u64 read(void* context, u64 address, u32 bytes) {
        auto& m = *static_cast<model*>(context);
        require(!m.closed, "no MMIO after grant close");
        const u64 offset = address - reinterpret_cast<u64>(m.registers);
        if (offset == 4) return m.feature_select ? m.high_features : m.low_features;
        if (offset == 21 && m.unstable_config) { const auto old = m.get(offset, 1); m.put(offset, 1, old + 1); return old; }
        return m.get(offset, bytes);
    }
    static void write(void* context, u64 address, u32 bytes, u64 value) {
        auto& m = *static_cast<model*>(context);
        require(!m.closed, "no MMIO write after grant close");
        const u64 offset = address - reinterpret_cast<u64>(m.registers);
        if (offset == 0) m.feature_select = value;
        else if (offset == 8) m.accepted_select = value;
        else if (offset == 12) { require(m.accepted_select <= 1, "feature selector bound"); m.accepted[m.accepted_select] = value; }
        else if (offset == 20 && value == 0) {
            ++m.resets;
            if (m.refuse_initial_reset || (m.refuse_reset && m.requests)) return;
            m.put(20, 1, 0); m.put(28, 2, 0); m.put(24, 2, m.maximum_queue); m.completions = 0;
            return;
        } else if (offset == 20 && value == 11 && m.reject_features) value = 3;
        m.put(offset, bytes, value);
        if (offset == 4096 + 8) {
            if (m.delay_checks) m.pending_checks = m.delay_checks;
            else m.notify();
        }
    }
    vb::transport transport() { return {this, control, now, wait, read, write}; }
};

void delayed_completion() {
#ifdef XOS_VZ_BLOCK_RECHECKS
    constexpr u32 budget = XOS_VZ_BLOCK_RECHECKS;
#else
    constexpr u32 budget = 1;
#endif
    model m; vb::driver driver;
    require(driver.open(m.transport()) == 0, "delayed setup");
    const auto start = m.time;
    m.delay_checks = budget + 1;
    require(driver.flush() == 0 && m.flushes == 1 && m.time == start + 100000000,
            "one sleep after bounded rechecks, no resubmission");
    if (budget) {
        m.delay_checks = budget;
        require(driver.flush() == 0 && m.flushes == 2 && m.time == start + 100000000,
                "fresh recheck budget on next request");
    }
    require(driver.close() == 0, "delayed close");
}
void success_paths() {
    model m; vb::driver driver; u8 buffer[4096]{};
    m.put(20, 1, 15); m.put(28, 2, 1); // Firmware's old enabled queue.
    require(driver.open(m.transport()) == 0 && driver.sectors() == 128 && !driver.read_only(), "modern open");
    std::printf("VIRTIO_BLOCK_DMA bytes=%llu allocations=%u\n",
                static_cast<unsigned long long>(m.allocation_bytes), m.allocations);
    require(m.allocations == 1 && m.allocation_bytes == 8192, "one two-page DMA allocation");
    require(driver.open(m.transport()) == device_busy, "duplicate open rejected");
    m.defer_index = true;
    const auto before_read = m.time;
    require(driver.read(3, buffer, 8) == 0 && !std::memcmp(buffer, m.disk + 3 * 512, sizeof(buffer)), "read through real ring");
    require(m.time == before_read && !m.pending_index, "short completion avoids sleeping");
    m.defer_index = false;
    const auto* descriptors = reinterpret_cast<const vb::descriptor*>(m.memory);
    require(descriptors[0].address == m.physical + vb::header_offset &&
            descriptors[2].address == m.physical + vb::status_offset &&
            descriptors[1].address == m.physical + 4096 && descriptors[1].length == 4096,
            "request metadata in first page and full read in second page");
    std::memset(buffer, 0xa5, sizeof(buffer));
    require(driver.write(7, buffer, 8) == 0 && !std::memcmp(buffer, m.disk + 7 * 512, sizeof(buffer)), "write through real ring");
    require(driver.flush() == 0 && m.flushes == 1, "real flush completion");
    const auto submitted = m.requests;
    require(driver.read(128, buffer, 1) == device_invalid && driver.read(~u64{0}, buffer, 2) == device_invalid &&
            driver.read(127, buffer, 2) == device_invalid && driver.read(0, buffer, 9) == device_invalid &&
            driver.read(0, nullptr, 1) == device_invalid && driver.write(0, buffer, 0) == device_invalid,
            "range/count/null guards");
    require(driver.flush(m.time) == device_timeout && submitted == m.requests, "expired deadline publishes nothing");
    // Exercise both 16-bit producer/consumer wrap and every ring slot using
    // actual descriptor submission, completion parsing, and status checking.
    for (unsigned i = 0; i < 65536; ++i) require(driver.flush() == 0, "queue index wrap");
    require(driver.close() == 0 && m.closes == 1 && !m.quarantines && m.reset_seen_before_dma,
            "normal close proves reset before DMA release");
}
void reject_profiles() {
    for (unsigned scenario = 0; scenario < 15; ++scenario) {
        model m; vb::driver driver;
        if (scenario == 0) m.high_features = 0;
        if (scenario == 1) m.low_features &= ~(1u << 9);
        if (scenario == 2) m.reject_features = true;
        if (scenario == 3) m.put(12288 + 20, 4, 8192);
        if (scenario == 4) m.unstable_config = true;
        if (scenario == 5) m.maximum_queue = 2;
        if (scenario == 6) m.configuration[0x60 / 4] = 0x80000000;
        if (scenario == 7) m.configuration[0x74 / 4] |= 0x7400; // capability loop
        if (scenario == 8) m.configuration[0x40 / 4 + 2] = 0xfffffff0;
        if (scenario == 9) m.deny_claim = true;
        if (scenario == 10) m.malformed_dma = true;
        if (scenario == 11) { m.refuse_initial_reset = true; m.put(20, 1, 15); m.put(28, 2, 1); }
        if (scenario == 12) m.put(12288 + 20, 4, 0);
        if (scenario == 13) m.put(12288 + 20, 4, 768);
        if (scenario == 14) { m.put(12288 + 20, 4, 4096); m.put(12288, 4, 127); }
        require(driver.open(m.transport()) != 0 && !driver.ready() && !m.requests, "unsupported or malformed profile rejected");
        require(m.closes == (scenario == 9 ? 0u : 1u), "failed initialization revokes its grant");
        if (scenario == 11) require(!m.allocations && m.quarantines == 1,
                                    "firmware reset refusal never activates DMA and remains quarantined");
    }
    model legacy; vb::driver driver;
    legacy.configuration[0] = 0x10011af4;
    require(driver.open(legacy.transport()) == 0 && driver.close() == 0, "transitional device through modern capabilities");
    model read_only; vb::driver ro;
    read_only.low_features |= 1u << 5;
    u8 data[512]{};
    require(ro.open(read_only.transport()) == 0 && ro.read_only() && ro.write(0, data, 1) == device_denied &&
            !read_only.requests && ro.read(0, data, 1) == 0 && ro.flush() == 0 && ro.close() == 0, "RO negotiation and enforcement");
}
void logical_block_paths() {
    model m; vb::driver driver; u8 buffer[4096]{};
    m.put(12288 + 20, 4, 4096);
    require(driver.open(m.transport()) == 0 && driver.sectors() == 128 &&
            driver.logical_block_bytes() == 4096, "4 KiB logical geometry preserves 512-byte capacity units");
    require(driver.read(8, buffer, 8) == 0 && !std::memcmp(buffer, m.disk + 8 * 512, sizeof(buffer)),
            "4 KiB read header retains protocol sector rather than logical block index");
    std::memset(buffer, 0x4b, sizeof(buffer));
    require(driver.write(120, buffer, 8) == 0 && !std::memcmp(buffer, m.disk + 120 * 512, sizeof(buffer)),
            "last complete 4 KiB block is writable");
    const auto before = m.requests;
    require(driver.read(1, buffer, 8) == device_invalid && driver.read(8, buffer, 1) == device_invalid &&
            driver.write(8, buffer, 7) == device_invalid && driver.write(8, buffer, 16) == device_invalid &&
            driver.read(128, buffer, 8) == device_invalid && driver.read(~u64{0} - 7, buffer, 8) == device_invalid &&
            m.requests == before, "partial, unaligned, oversized and out-of-range 4 KiB requests publish nothing");
    require(driver.flush() == 0 && m.flushes == 1 && driver.close() == 0 && !m.quarantines &&
            driver.logical_block_bytes() == 0, "4 KiB FLUSH and reset retain lifecycle semantics");

    model no_feature; vb::driver fallback;
    no_feature.low_features &= ~(1u << 6);
    no_feature.put(12288 + 20, 4, 4096);
    require(fallback.open(no_feature.transport()) == 0 && fallback.logical_block_bytes() == 512 &&
            fallback.read(1, buffer, 1) == 0 && fallback.close() == 0,
            "unnegotiated block-size field is ignored and defaults to 512");

    model read_only; vb::driver ro;
    read_only.low_features |= 1u << 5;
    read_only.put(12288 + 20, 4, 4096);
    require(ro.open(read_only.transport()) == 0 && ro.write(8, buffer, 8) == device_denied &&
            !read_only.requests && ro.read(8, buffer, 8) == 0 && ro.flush() == 0 && ro.close() == 0,
            "4 KiB read-only profile rejects writes before publication");

    for (const bool inflight : {false, true}) {
        model changed; vb::driver current; std::memset(buffer, 0xcc, sizeof(buffer));
        changed.put(12288 + 20, 4, 4096);
        require(current.open(changed.transport()) == 0, "4 KiB geometry-change setup");
        if (inflight) changed.block_size_on_notify = 512;
        else changed.put(12288 + 20, 4, 512);
        require(current.read(8, buffer, 8) == (inflight ? device_unknown : device_closed) &&
                !current.ready() && changed.closes == 1 && changed.requests == (inflight ? 1u : 0u),
                "logical size change retires queue with pre/post-publication result");
        for (u8 byte : buffer) require(byte == 0xcc, "logical-size change never copies stale data");
    }
    model stalled; vb::driver uncertain;
    stalled.put(12288 + 20, 4, 4096);
    require(uncertain.open(stalled.transport()) == 0, "4 KiB unknown-completion setup");
    stalled.next = completion::stalled; stalled.refuse_reset = true;
    require(uncertain.write(8, buffer, 8, stalled.time + 200000000) == device_unknown &&
            stalled.closes == 1 && stalled.quarantines == 1 && uncertain.flush() == device_closed,
            "4 KiB timed-out write with unproven reset retains DMA quarantine");
}
void bad_completions() {
    for (completion kind : {completion::bad_id, completion::long_length, completion::short_length,
             completion::zero_length, completion::bad_index, completion::bad_status, completion::needs_reset}) {
        model m; vb::driver driver; u8 data[512]; std::memset(data, 0xcc, sizeof(data));
        require(driver.open(m.transport()) == 0, "malformed completion setup"); m.next = kind;
        require(driver.read(0, data, 1) == device_unknown && !driver.ready() && m.closes == 1,
                "bad completion retires queue and reports uncertain outcome");
        for (u8 byte : data) require(byte == 0xcc, "invalid read never copied to caller");
        require(driver.open(m.transport()) == device_closed && m.claims == 1, "uncertain failure cannot silently regrant");
    }
    for (completion kind : {completion::io_error, completion::unsupported}) {
        model m; vb::driver driver; u8 data[512]; std::memset(data, 0xcc, sizeof(data));
        require(driver.open(m.transport()) == 0, "device error setup"); m.next = kind;
        require(driver.read(0, data, 1) == device_io && driver.ready(), "device status error is not success");
        for (u8 byte : data) require(byte == 0xcc, "failed read never copied to caller");
        m.next = completion::good;
        require(driver.flush() == 0 && driver.close() == 0, "completed error can retire safely");
    }
    for (bool refuses : {false, true}) {
        model m; vb::driver driver; u8 data[512]{};
        require(driver.open(m.transport()) == 0, "timeout setup");
        m.next = completion::stalled; m.refuse_reset = refuses;
        const auto deadline = m.time + 200000000;
        require(driver.write(0, data, 1, deadline) == device_unknown && !driver.ready(), "inflight timeout never implies no write");
        require(m.closes == 1 && m.quarantines == (refuses ? 1u : 0u), "reset refusal quarantines device-owned DMA");
        require(driver.flush() == device_closed && m.requests == 1, "no late retry after timeout");
    }
}
void geometry_lifetime() {
    for (unsigned scenario = 0; scenario < 6; ++scenario) {
        model m; vb::driver driver; u8 data[512]; std::memset(data, 0xcc, sizeof(data));
        require(driver.open(m.transport()) == 0, "geometry setup");
        if (scenario == 0) m.put(12288, 4, 64);
        if (scenario == 1) m.put(12288, 4, 256);
        if (scenario == 2) m.put(12288, 4, 0);
        if (scenario == 3) m.put(12288 + 20, 4, 4096);
        if (scenario == 4) m.unstable_config = true;
        if (scenario == 5) m.put(20, 1, 79);
        require(driver.read(0, data, 1) == device_closed && !driver.ready() &&
                m.requests == 0 && m.closes == 1, "changed geometry retires before submission");
        for (u8 byte : data) require(byte == 0xcc, "geometry rejection preserves caller bytes");
        require(driver.open(m.transport()) == device_closed && m.claims == 1,
                "changed disk never silently regranted");
    }
    model m; vb::driver driver; u8 data[512]; std::memset(data, 0xcc, sizeof(data));
    require(driver.open(m.transport()) == 0, "inflight geometry setup");
    m.resize_on_notify = true;
    require(driver.read(0, data, 1) == device_unknown && !driver.ready() && m.requests == 1,
            "inflight geometry change is uncertain and closes queue");
    for (u8 byte : data) require(byte == 0xcc, "inflight geometry failure copies nothing");
    model unchanged; vb::driver same;
    require(same.open(unchanged.transport()) == 0, "unchanged geometry setup");
    unchanged.put(21, 1, 1);
    require(same.check() == 0 && same.read(0, data, 1) == 0 && same.close() == 0,
            "generation change with identical stable geometry remains usable");
}
model backend_model;
void recovery_paths() {
    u8 data[4096]{};
    model m; vb::driver driver;
    require(driver.open(m.transport()) == 0, "recovery starts with a live queue");
    require(driver.reopen(m.transport()) == device_busy && m.claims == 1,
            "reopen cannot replace a live owner");
    m.next = completion::stalled;
    std::memset(data, 0x73, sizeof(data));
    require(driver.write(0, data, 8, m.time + 200000000) == device_unknown &&
            !m.quarantines && driver.close() == 0,
            "unknown completion can retire only after confirmed reset and grant close");
    const auto requests = m.requests;
    require(driver.open(m.transport()) == device_closed && m.claims == 1,
            "ordinary open still cannot silently recover");
    m.next = completion::good; m.put(12288 + 20, 4, 4096);
    require(driver.reopen(m.transport()) == 0 && m.claims == 2 && m.allocations == 2 &&
            m.requests == requests && driver.logical_block_bytes() == 4096,
            "explicit recovery admits fresh geometry without replaying the unknown write");
    require(driver.observe().last_result == device_unknown && driver.observe().failures == 1 &&
            driver.read(0, data, 8) == 0 && driver.close() == 0,
            "recovery retains unknown history and new queue performs real I/O");

    model stalled; vb::driver blocked;
    require(blocked.open(stalled.transport()) == 0, "quarantine recovery setup");
    stalled.next = completion::stalled; stalled.refuse_reset = true;
    require(blocked.write(0, data, 1, stalled.time + 200000000) == device_unknown && stalled.quarantines == 1,
            "failed stop retains quarantined DMA");
    stalled.refuse_reset = false;
    require(blocked.close() == device_unknown && blocked.reopen(stalled.transport()) == device_unknown &&
            stalled.claims == 1 && stalled.allocations == 1,
            "later recovery cannot erase unproven stop or allocate replacement DMA");
    vb::driver replacement;
    require(replacement.open(stalled.transport()) == device_unknown && stalled.allocations == 1,
            "new driver instance remains subject to kernel quarantine admission");

    namespace backend = xos::user::block_backend;
    backend::geometry geometry{99, 4096};
    require(backend::reopen(geometry) == block_error_denied && !geometry.sectors &&
            !geometry.logical_block_bytes && !backend_model.claims,
            "backend requires service quiescence before explicit reopen");
    require(backend::query_geometry(geometry) == 0 && backend::quiesce() == 0,
            "backend retires an admitted disk");
    require(backend::query_geometry(geometry) == block_error_no_device && !geometry.sectors &&
            backend::read(0, data, 1) == block_error_no_device && backend_model.claims == 1,
            "ordinary requests remain closed between quiesce and reopen");
    backend_model.deny_claim = true;
    require(backend::reopen(geometry) == block_error_denied && !geometry.sectors &&
            backend::query_geometry(geometry) == block_error_no_device,
            "failed fresh claim leaves backend closed");
    backend_model.deny_claim = false; backend_model.put(12288 + 20, 4, 4096);
    require(backend::reopen(geometry) == 0 && geometry.logical_block_bytes == 4096 &&
            backend::read(8, data, 8) == 0 && backend::quiesce() == 0,
            "explicit retry claims new geometry and performs aligned I/O");
}
void observation_paths() {
    model m; vb::driver driver; u8 data[4096]{};
    m.observer = &driver;
    const auto untouched = assertions;
    auto sample = driver.observe();
    require(assertions == untouched && sample.flags == block_observation::counters_known &&
            sample.queue_capacity == 8 && !sample.submitted && !m.claims,
            "unopened observation has no transport side effects");
    m.put(12288 + 20, 4, 4096);
    require(driver.open(m.transport()) == 0, "observation setup");
    sample = driver.observe();
    require(sample.reset_attempts == 1 && sample.reset_completed == 1 && sample.sectors == 128 &&
            sample.logical_block_bytes == 4096 && (sample.flags & block_observation::ready),
            "opened observation records real reset and admitted geometry");
    require(driver.read(8, data, 8) == 0, "observed read");
    sample = driver.observe();
    require(sample.submitted == 1 && sample.completed == 1 && !sample.failures &&
            sample.available_index == 1 && sample.used_index == 1 && !sample.in_flight &&
            m.at_notify.in_flight == 1 && m.at_notify.submitted == 1 && !m.at_notify.completed,
            "queue observation follows actual publication and completion");
    require(driver.flush(m.time) == device_timeout, "unpublished expired flush");
    sample = driver.observe();
    require(sample.submitted == 1 && !sample.flush_submitted && sample.last_result == device_timeout,
            "prepublication failure is not counted as submitted");
    m.next = completion::io_error;
    require(driver.flush() == device_io, "observed completed flush error");
    sample = driver.observe();
    require(sample.submitted == 2 && sample.completed == 2 && sample.failures == 1 &&
            sample.flush_submitted == 1 && !sample.flush_completed && sample.last_result == device_io,
            "failed flush completion is distinct from successful flush");
    m.next = completion::good;
    require(driver.flush() == 0, "observed successful flush");
    m.next = completion::stalled; m.refuse_reset = true;
    require(driver.write(8, data, 8, m.time + 200000000) == device_unknown,
            "observed unknown write and reset refusal");
    const auto after_failure = assertions;
    sample = driver.observe();
    require(assertions == after_failure && sample.submitted == 4 && sample.completed == 3 &&
            sample.failures == 2 && sample.flush_submitted == 2 && sample.flush_completed == 1 &&
            sample.reset_attempts == 2 && sample.reset_completed == 1 &&
            !(sample.flags & (block_observation::ready | block_observation::last_reset_confirmed)) &&
            (sample.flags & (block_observation::failed | block_observation::close_result_known)) &&
            sample.last_close_result == device_unknown && sample.last_result == device_unknown &&
            sample.sectors == 128 && sample.logical_block_bytes == 4096 && !sample.in_flight,
            "failed backend retains truthful diagnostics without MMIO or regrant");
    block_observation::snapshot saturated{};
    saturated.submitted = ~u64{0} - 1;
    saturated.increment(saturated.submitted);
    saturated.increment(saturated.submitted);
    require(saturated.submitted == ~u64{0} && (saturated.flags & block_observation::counters_saturated),
            "observation counters saturate explicitly instead of wrapping");
}
void raw_4k_backend() {
    namespace backend = xos::user::block_backend;
    const auto initial = backend::observe();
    require(!backend_model.claims && !backend_model.requests && !initial.sectors,
            "backend observation never performs lazy initialization");
    backend_model.put(12288 + 20, 4, 4096);
    backend::geometry current{};
    u64 sectors = 0;
    require(backend::query_geometry(current) == 0 && current.sectors == 128 &&
            current.logical_block_bytes == 4096 && backend::info(sectors) == 0 && sectors == 128,
            "backend exposes logical geometry without changing sector API units");
    u8 buffer[4096]{};
    require(backend::read(8, buffer, 8) == 0 && !std::memcmp(buffer, backend_model.disk + 8 * 512, sizeof(buffer)),
            "raw backend reads 4 KiB block");
    std::memset(buffer, 0x6b, sizeof(buffer));
    require(backend::write(16, buffer, 8) == 0 && !std::memcmp(buffer, backend_model.disk + 16 * 512, sizeof(buffer)) &&
            backend::sync() == 0 && backend_model.flushes == 1, "raw backend writes and flushes 4 KiB block");
    const auto submitted = backend_model.requests;
    require(backend::read(1, buffer, 8) == block_error_invalid && backend::write(0, buffer, 1) == block_error_invalid,
            "backend preserves logical alignment failure");
    LBA_t unchanged = 77;
    require(disk_initialize(0) == STA_NOINIT && disk_ioctl(0, GET_SECTOR_COUNT, &unchanged) == RES_NOTRDY &&
            unchanged == 77 && disk_read(0, buffer, 0, 8) == RES_NOTRDY &&
            disk_write(0, buffer, 0, 8) == RES_NOTRDY && disk_ioctl(0, CTRL_SYNC, nullptr) == RES_NOTRDY &&
            backend_model.requests == submitted, "fixed-512 FatFs rejects 4 KiB backend without probing or writing");
    backend_model.put(12288 + 20, 4, 512);
    require(backend::query_geometry(current) == block_error_no_device && !current.sectors &&
            !current.logical_block_bytes && backend_model.claims == 1,
            "backend geometry failure clears output and never reclaims a changed disk");
}
void fatfs_backend(bool read_only, bool missing) {
    backend_model.deny_claim = missing;
    if (read_only) backend_model.low_features |= 1u << 5;
    if (missing) {
        require((disk_initialize(0) & (STA_NOINIT | STA_NODISK)) == (STA_NOINIT | STA_NODISK),
                "missing Virtio backend does not fall back to ATA");
        require(disk_ioctl(0, CTRL_SYNC, nullptr) == RES_NOTRDY, "unavailable backend cannot claim sync success");
        return;
    }
    require(disk_initialize(0) == (read_only ? STA_PROTECT : 0), "FatFs reflects backend write protection");
    LBA_t sectors = 0;
    require(disk_ioctl(0, GET_SECTOR_COUNT, &sectors) == RES_OK && sectors == 128, "FatFs capacity uses selected backend");
    u8 buffer[20 * 512]{};
    require(disk_read(0, buffer, 1, 20) == RES_OK && backend_model.requests == 3 &&
            !std::memcmp(buffer, backend_model.disk + 512, sizeof(buffer)), "FatFs chunks large reads through Virtio");
    std::memset(buffer, 0x52, sizeof(buffer));
    const auto before = backend_model.requests;
    if (read_only) require(disk_write(0, buffer, 1, 20) == RES_WRPRT && backend_model.requests == before,
                           "FatFs write protection publishes nothing");
    else require(disk_write(0, buffer, 1, 20) == RES_OK && backend_model.requests == before + 3 &&
                 !std::memcmp(buffer, backend_model.disk + 512, sizeof(buffer)), "FatFs chunks large writes through Virtio");
    require(disk_ioctl(0, CTRL_SYNC, nullptr) == RES_OK && backend_model.flushes == 1, "FatFs sync submits real FLUSH");
    if (!read_only) {
        backend_model.next = completion::io_error;
        require(disk_ioctl(0, CTRL_SYNC, nullptr) == RES_ERROR, "failed FLUSH remains a failure");
        const auto failed_requests = backend_model.requests;
        sectors = 0x12345678;
        require((disk_status(0) & STA_NOINIT) &&
                disk_ioctl(0, GET_SECTOR_COUNT, &sectors) == RES_NOTRDY && sectors == 0x12345678,
                "failed epoch clears geometry and preserves output");
        require(disk_ioctl(0, CTRL_SYNC, nullptr) == RES_NOTRDY &&
                disk_read(0, buffer, 0, 1) == RES_NOTRDY && backend_model.requests == failed_requests,
                "no implicit retry or fake sync after failure");
        backend_model.next = completion::good;
        require(disk_initialize(0) == 0 && disk_read(0, buffer, 0, 1) == RES_OK,
                "explicit reinitialize can recover completed error");
    }
    const auto stable_requests = backend_model.requests;
    backend_model.put(12288, 4, 64);
    require((disk_status(0) & STA_NOINIT) && disk_ioctl(0, CTRL_SYNC, nullptr) == RES_NOTRDY &&
            disk_initialize(0) & STA_NOINIT, "online geometry change cannot reopen old backend");
    require(backend_model.requests == stable_requests && backend_model.claims == 1,
            "geometry loss causes no request or new claim");
}
}
namespace xos::virtio_block {
transport native_transport() { return backend_model.transport(); }
}
int main(int argc, char** argv) {
    if (argc == 2) {
        if (!std::strcmp(argv[1], "recover")) {
            recovery_paths();
            std::printf("VIRTIO_BLOCK_RECOVERY_PASS assertions=%u fresh_claim no_replay quarantine_closed\n", assertions);
            return 0;
        }
        if (!std::strcmp(argv[1], "4k")) {
            raw_4k_backend();
            std::printf("VIRTIO_BLOCK_4K_BACKEND_PASS assertions=%u\n", assertions);
            return 0;
        }
        const bool read_only = !std::strcmp(argv[1], "readonly"), missing = !std::strcmp(argv[1], "missing");
        require(read_only || missing, "known fixture mode");
        fatfs_backend(read_only, missing);
        std::printf("VIRTIO_BLOCK_FATFS_PASS mode=%s assertions=%u\n", argv[1], assertions);
        return 0;
    }
    delayed_completion(); success_paths(); reject_profiles(); logical_block_paths(); bad_completions(); geometry_lifetime(); observation_paths();
    fatfs_backend(false, false);
    std::printf("VIRTIO_BLOCK_HOST_PASSED assertions=%u logical_block_bytes=512,4096 queue_wrap=65536\n", assertions);
}
