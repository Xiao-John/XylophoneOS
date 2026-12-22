// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Production NVMe queues with device-owned CQ phase tags and separate DMA VAs.
#include "drivers/nvme_block.hpp"
#include "services/block_backend.hpp"
#include "ff.h"
#include "diskio.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
using namespace xos;
namespace nv = xos::nvme_block;
namespace {
unsigned checks = 0;
void require(bool value, const char* stage) {
    ++checks;
    if (!value) { std::fprintf(stderr, "FAIL %s\n", stage); std::exit(1); }
}
enum class fault { none, io_error, bad_cid, bad_sqid, bad_head, stalled };
struct model {
    alignas(4096) u8 registers[16384]{};
    alignas(4096) u8 memory[nv::dma_bytes]{};
    u8 disk[65536]{}, durable[65536]{};
    u64 physical = 0x480000, time = 1000, blocks = 128, last_lba = 0;
    u32 logical_bytes = 512;
    u16 sq_head[2]{}, cq_tail[2]{};
    bool phase[2]{true, true};
    u32 claims = 0, closes = 0, allocations = 0, resets = 0, requests = 0, flushes = 0, admin_commands = 0;
    bool claimed = false, closed = false, quarantined = false, refuse_reset = false, read_only = false;
    bool completion_queue = false, submission_queue = false, metadata = false, change_on_io = false;
    fault next = fault::none;
    model() {
        put(0, 8, 7 | (1u << 16) | (1u << 24) | (u64{1} << 37));
        put(8, 4, 0x10400);
        for (unsigned i = 0; i < sizeof(disk); ++i) disk[i] = static_cast<u8>(i * 13 + i / 512);
        std::memcpy(durable, disk, sizeof(disk));
    }
    void put(u64 offset, u32 bytes, u64 value) {
        require(offset <= sizeof(registers) && bytes <= sizeof(registers) - offset, "MMIO write extent");
        std::memcpy(registers + offset, &value, bytes);
    }
    u64 get(u64 offset, u32 bytes) {
        require(offset <= sizeof(registers) && bytes <= sizeof(registers) - offset, "MMIO read extent");
        u64 value = 0; std::memcpy(&value, registers + offset, bytes); return value;
    }
    u8* dma(u64 address, u32 bytes) {
        require(address >= physical && address - physical <= sizeof(memory) &&
                bytes <= sizeof(memory) - (address - physical), "device DMA extent uses granted address");
        return memory + address - physical;
    }
    void identify(const nv::command& entry) {
        const u64 pointer = u64{entry.words[6]} | (u64{entry.words[7]} << 32);
        require(pointer == physical + nv::identify_offset && !entry.words[8] && !entry.words[9],
                "Identify uses one aligned PRP and no unowned list");
        u8* bytes = dma(pointer, 4096); std::memset(bytes, 0, 4096);
        if (entry.words[10] == 1) {
            require(!entry.words[1], "controller identify has no NSID");
            bytes[512] = 0x66; bytes[513] = 0x44; bytes[516] = 1;
        } else {
            require(!entry.words[10] && entry.words[1] == 1, "sealed namespace identify");
            std::memcpy(bytes, &blocks, 8); std::memcpy(bytes + 8, &blocks, 8);
            bytes[99] = read_only ? 1 : 0;
            bytes[128] = metadata ? 8 : 0; bytes[130] = logical_bytes == 4096 ? 12 : 9;
        }
    }
    void publish(u32 id, u32 tail) {
        require(id <= 1 && tail == (sq_head[id] + 1u) % nv::queue_size, "one SQ entry per publication");
        const u32 sq_offset = id ? nv::io_sq_offset : nv::admin_sq_offset;
        const auto entry = reinterpret_cast<const nv::command*>(memory + sq_offset)[sq_head[id]];
        sq_head[id] = static_cast<u16>(tail);
        const u32 opcode = entry.words[0] & 255;
        if (!id) {
            ++admin_commands;
            if (opcode == 6) identify(entry);
            else if (opcode == 9) require(entry.words[10] == 7 && !entry.words[11], "request one SQ and CQ");
            else if (opcode == 5 || opcode == 1) {
                const u64 address = u64{entry.words[6]} | (u64{entry.words[7]} << 32);
                require(entry.words[10] == (1 | ((nv::queue_size - 1) << 16)), "bounded queue depth and id");
                if (opcode == 5) {
                    require(address == physical + nv::io_cq_offset && entry.words[11] == 1,
                            "I/O CQ is contiguous and interrupt-free");
                    completion_queue = true;
                } else {
                    require(completion_queue && address == physical + nv::io_sq_offset &&
                            entry.words[11] == (1 | (1 << 16)), "I/O SQ associated with existing CQ");
                    submission_queue = true;
                }
            } else require(false, "supported admin opcode");
        } else {
            ++requests;
            require(submission_queue && completion_queue && entry.words[1] == 1, "only admitted namespace and queues");
            if (opcode == 0) {
                require(!entry.words[6] && !entry.words[7] && !entry.words[10] && !entry.words[11] && !entry.words[12],
                        "FLUSH has no data PRP or LBA");
                ++flushes;
                if (next == fault::none) std::memcpy(durable, disk, sizeof(disk));
            } else {
                require(opcode == 1 || opcode == 2, "NVM read/write opcode");
                last_lba = u64{entry.words[10]} | (u64{entry.words[11]} << 32);
                const u32 count = (entry.words[12] & 0xffff) + 1, bytes = count * logical_bytes;
                const u64 pointer = u64{entry.words[6]} | (u64{entry.words[7]} << 32);
                require(last_lba < blocks && count <= blocks - last_lba && bytes <= 4096 &&
                        pointer == physical + nv::data_offset && !entry.words[8] && !entry.words[9],
                        "NVMe logical-block units and bounded single-page PRP");
                // Large-LBA tests use a sparse repeating backing window.
                const auto offset = (last_lba * logical_bytes) % sizeof(disk);
                require(bytes <= sizeof(disk) - offset, "model backing extent");
                if (opcode == 1) std::memcpy(disk + offset, dma(pointer, bytes), bytes);
                else std::memcpy(dma(pointer, bytes), disk + offset, bytes);
            }
            if (change_on_io) { logical_bytes = 4096; blocks = 16; }
            if (next == fault::stalled) return; // writes may already be visible
        }
        const fault current = id ? next : fault::none;
        const u32 cq_offset = id ? nv::io_cq_offset : nv::admin_cq_offset;
        auto& completed = reinterpret_cast<nv::completion*>(memory + cq_offset)[cq_tail[id]];
        completed = {0, 0, static_cast<u16>(current == fault::bad_head ? 99 : tail),
                     static_cast<u16>(current == fault::bad_sqid ? 3 : id),
                     static_cast<u16>((entry.words[0] >> 16) + (current == fault::bad_cid)),
                     static_cast<u16>((phase[id] ? 1 : 0) | (current == fault::io_error ? 2 : 0))};
        cq_tail[id] = static_cast<u16>((cq_tail[id] + 1) % nv::queue_size);
        if (!cq_tail[id]) phase[id] = !phase[id];
    }
    static i64 control(void* context, device_operation op, u64 token, const void* input, u32 bytes, device_output* out) {
        auto& m = *static_cast<model*>(context);
        if (op == device_operation::bootstrap_claim) {
            require(!token && !input && !bytes && out, "no caller-selected bootstrap authority");
            ++m.claims;
            if (m.quarantined) return device_unknown;
            if (m.claimed) return device_busy;
            m.claimed = true; m.closed = false; out->token = 1; out->rights = 7; return 0;
        }
        if (token != 1 || !m.claimed || m.closed) return device_stale;
        if (op == device_operation::query) {
            require(bytes == sizeof(device_resource_input), "query input shape");
            const auto index = static_cast<const device_resource_input*>(input)->index;
            if (index == 0) { out->length = sizeof(m.registers); out->attributes = device_attribute_mmio; }
            else if (index >= device_configuration_index && index < device_configuration_index + 64) {
                const u32 word = index - device_configuration_index;
                out->attributes = u64{word == 0 ? 0x00101b36u : word == 2 ? 0x01080200u : 0} << 32;
            } else return device_no_device;
            return 0;
        }
        if (op == device_operation::map) {
            const auto& map = *static_cast<const device_map_input*>(input);
            require(bytes == sizeof(map) && !map.index && !map.offset && map.length == sizeof(m.registers),
                    "map only bounded controller BAR");
            out->address = reinterpret_cast<u64>(m.registers); out->length = sizeof(m.registers); return 0;
        }
        if (op == device_operation::dma_alloc) {
            const auto& allocation = *static_cast<const device_dma_input*>(input);
            require(bytes == sizeof(allocation) && allocation.length == nv::dma_bytes && allocation.alignment == 4096 &&
                    allocation.direction == device_dma_direction::bidirectional && m.resets &&
                    !(m.get(0x14, 4) & 1) && !(m.get(0x1c, 4) & 1), "kernel observes reset before DMA activation");
            ++m.allocations;
            out->address = reinterpret_cast<u64>(m.memory); out->length = sizeof(m.memory); out->offset = m.physical; return 0;
        }
        if (op == device_operation::close) {
            ++m.closes;
            const bool stopped = !(m.get(0x14, 4) & 1) && !(m.get(0x1c, 4) & 1);
            m.closed = true;
            if (!stopped) { m.quarantined = true; return device_unknown; }
            m.claimed = false; return 0;
        }
        require(false, "no unsafe DMA release"); return device_invalid;
    }
    static u64 now(void* context) { return static_cast<model*>(context)->time; }
    static void wait(void* context) { static_cast<model*>(context)->time += 100000000; }
    static u64 read(void* context, u64 address, u32 bytes) {
        auto& m = *static_cast<model*>(context); require(!m.closed && bytes == 4, "live DWORD MMIO read");
        return m.get(address - reinterpret_cast<u64>(m.registers), bytes);
    }
    static void write(void* context, u64 address, u32 bytes, u64 value) {
        auto& m = *static_cast<model*>(context); require(!m.closed && bytes == 4, "live DWORD MMIO write");
        const u64 offset = address - reinterpret_cast<u64>(m.registers);
        m.put(offset, bytes, value);
        if (offset == 0x14) {
            if (value & 1) {
                require(value == (1 | (6 << 16) | (4 << 20)) && m.get(0x24, 4) == (7 | (7 << 16)) &&
                        m.get(0x28, 8) == m.physical && m.get(0x30, 8) == m.physical + 4096 &&
                        m.get(0x0c, 4) == ~u32{0}, "controller enabled with valid admin queues and interrupts masked");
                m.put(0x1c, 4, 1);
            } else {
                ++m.resets;
                if (!m.refuse_reset) {
                    m.put(0x1c, 4, 0);
                    m.sq_head[0] = m.sq_head[1] = m.cq_tail[0] = m.cq_tail[1] = 0;
                    m.phase[0] = m.phase[1] = true; m.submission_queue = m.completion_queue = false;
                }
            }
        } else if (offset == 0x1000 || offset == 0x1008) m.publish((offset - 0x1000) / 8, value);
        else if (offset == 0x1004 || offset == 0x100c)
            require(value == m.cq_tail[(offset - 0x1004) / 8], "CQ doorbell acknowledges only validated completion");
    }
    nv::transport transport() { return {this, control, now, wait, read, write}; }
};
model backend_model;
void successful() {
    for (u32 logical : {512u, 4096u}) {
        model m; nv::driver driver; u8 data[4096]{};
        m.logical_bytes = logical; m.blocks = sizeof(m.disk) / logical;
        const auto initial = driver.observe();
        require(initial.backend == block_observation::backend_nvme && !m.claims, "pure unopened NVMe observation");
        require(driver.open(m.transport()) == 0 && driver.sectors() == 128 && driver.logical_block_bytes() == logical,
                "namespace geometry admitted");
        require(driver.read(8, data, 8) == 0 && !std::memcmp(data, m.disk + 4096, 4096) && m.last_lba == 4096 / logical,
                "full read translates backend sectors to logical LBAs");
        std::memset(data, 0x5a, sizeof(data));
        require(driver.write(16, data, 8) == 0 && std::memcmp(m.disk, m.durable, sizeof(m.disk)) &&
                driver.flush() == 0 && m.flushes == 1 && !std::memcmp(m.disk, m.durable, sizeof(m.disk)),
                "write and real flush update durable media");
        const auto before = m.requests;
        require(driver.read(128, data, 8) == device_invalid && driver.read(~u64{0}, data, 8) == device_invalid &&
                driver.write(0, data, 9) == device_invalid && driver.flush(m.time) == device_timeout && m.requests == before,
                "prepublication bounds and deadlines submit nothing");
        if (logical == 4096)
            require(driver.read(1, data, 8) == device_invalid && driver.write(8, data, 1) == device_invalid && m.requests == before,
                    "4KiB has no partial-block emulation");
        for (u32 i = 0; i < 17; ++i) require(driver.read(0, data, 8) == 0, "SQ/CQ phase wraps with real Identify checks");
        const auto commands = m.admin_commands, requests = m.requests;
        const auto sample = driver.observe();
        require(sample.submitted == requests && sample.completed == requests && sample.flush_completed == 1 &&
                !sample.failures && m.admin_commands == commands && sample.available_index < nv::queue_size,
                "observations count actual I/O and have no query side effects");
        require(driver.close() == 0 && driver.reopen(m.transport()) == 0 && m.claims == 2 &&
                m.requests == requests && driver.close() == 0, "clean reopen rebuilds queues without replay");
    }
    model large; nv::driver driver; u8 bytes[4096]{};
    large.logical_bytes = 4096; large.blocks = (u64{1} << 32) + 16;
    require(driver.open(large.transport()) == 0 && driver.read((u64{1} << 32) * 8, bytes, 8) == 0 &&
            large.last_lba == (u64{1} << 32) && driver.close() == 0, "64-bit NVMe command LBA is reachable");
    model ro; nv::driver protected_disk; ro.read_only = true;
    require(protected_disk.open(ro.transport()) == 0 && protected_disk.read_only() &&
            protected_disk.write(0, bytes, 1) == device_denied && !ro.requests &&
            protected_disk.read(0, bytes, 1) == 0 && protected_disk.close() == 0, "read-only namespace gates publication");
}
void failures() {
    for (fault next : {fault::bad_cid, fault::bad_sqid, fault::bad_head}) {
        model m; nv::driver driver; u8 bytes[512]; std::memset(bytes, 0xcc, sizeof(bytes));
        require(driver.open(m.transport()) == 0, "malformed CQ setup"); m.next = next;
        require(driver.read(0, bytes, 1) == device_unknown && !driver.ready() && m.closes == 1,
                "malformed completion retires device with unknown outcome");
        for (u8 byte : bytes) require(byte == 0xcc, "malformed read copies no bytes");
    }
    for (bool refuses : {false, true}) {
        model m; nv::driver driver; u8 bytes[512]{};
        require(driver.open(m.transport()) == 0, "timeout setup");
        m.next = fault::stalled; m.refuse_reset = refuses;
        require(driver.write(0, bytes, 1, m.time + 200000000) == device_unknown &&
                m.quarantined == refuses && driver.open(m.transport()) == device_closed, "unknown write is never silently retried");
        m.next = fault::none; m.refuse_reset = false;
        require(driver.reopen(m.transport()) == (refuses ? device_unknown : 0) && m.requests == 1 &&
                m.claims == (refuses ? 1u : 2u), "only proven stop allows explicit new claim");
        if (!refuses) require(driver.close() == 0, "recovered NVMe close");
    }
    model m; nv::driver driver; u8 data[512]; std::memset(data, 0xcc, sizeof(data));
    require(driver.open(m.transport()) == 0, "completed error setup"); m.next = fault::io_error;
    require(driver.read(0, data, 1) == device_io && driver.ready() && driver.observe().failures == 1,
            "validated error remains distinct from unknown");
    for (u8 byte : data) require(byte == 0xcc, "failed read copies no data");
    m.next = fault::none; m.change_on_io = true;
    require(driver.read(0, data, 1) == device_unknown && !driver.ready() && m.requests == 2,
            "geometry changed after completion invalidates old read and cache epoch");
    model changed; nv::driver closed;
    require(closed.open(changed.transport()) == 0, "prepublication geometry setup");
    changed.logical_bytes = 4096; changed.blocks = 16;
    require(closed.read(0, data, 1) == device_closed && !changed.requests, "geometry changed before submission publishes nothing");
    for (bool metadata : {false, true}) {
        model invalid; nv::driver rejected; invalid.metadata = metadata;
        if (!metadata) invalid.put(0, 8, invalid.get(0, 8) | (u64{1} << 48));
        require(rejected.open(invalid.transport()) == device_no_device && !invalid.requests && invalid.closes == 1,
                "unsupported page size or namespace metadata fails initialization");
    }
}
void backend() {
    namespace block = xos::user::block_backend;
    backend_model.logical_bytes = 4096; backend_model.blocks = 16;
    block::geometry geometry{}; u8 bytes[4096]{};
    require(block::query_geometry(geometry) == 0 && geometry.sectors == 128 && geometry.logical_block_bytes == 4096,
            "sealed NVMe backend initialization");
    require(block::read(8, bytes, 8) == 0 && block::write(16, bytes, 8) == 0 && block::sync() == 0,
            "production block adapter executes NVMe I/O");
    const auto requests = backend_model.requests;
    require(disk_initialize(0) == STA_NOINIT && disk_read(0, bytes, 0, 8) == RES_NOTRDY &&
            disk_ioctl(0, CTRL_SYNC, nullptr) == RES_NOTRDY && backend_model.requests == requests,
            "fixed-sector FAT rejects 4Kn before disk I/O");
    require(block::quiesce() == 0 && block::query_geometry(geometry) == block_error_no_device &&
            block::reopen(geometry) == 0 && backend_model.claims == 2 && block::quiesce() == 0,
            "production explicit recovery uses fresh NVMe grant");
}
}
namespace xos::nvme_block { transport native_transport() { return backend_model.transport(); } }
int main(int argc, char**) {
    if (argc > 1) { backend(); std::printf("NVME_BACKEND_PASS checks=%u raw_4k fatfs_reject explicit_reopen\n", checks); }
    else { successful(); failures(); std::printf("NVME_DRIVER_PASS checks=%u namespace_512_4096 real_flush cq_phase unknown_reset\n", checks); }
}
