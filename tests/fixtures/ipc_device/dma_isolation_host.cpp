// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Execute production VT-d tables/register sequencing and grant-store lifetime.
#include "platform/pc/vtd_remapping.hpp"
#include "core/device_grants.hpp"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <utility>
using namespace xos;
namespace {
unsigned checks;
void require(bool value, const char* message) {
    ++checks;
    if (!value) { std::fprintf(stderr, "FAIL %s\n", message); std::exit(1); }
}
struct translation { u64 physical = 0; u32 permissions = 0; };
struct model {
    using page = std::array<u64, 512>;
    u64 registers[512]{};
    std::map<u64, u64*> pointers;
    std::map<u64, page> visible;
    std::map<u64, std::unique_ptr<page>> allocated;
    std::map<std::pair<u64, u64>, translation> cache;
    u64 next = 0x200000, fixed = 0x100000;
    unsigned allocations = 0, releases = 0, pauses = 0, contexts = 0, drains = 0, waits = 0, flushes = 0;
    bool fail_iotlb = false, fail_allocation = false;
    model() {
        registers[1] = 1 | (1u << 7) | (1u << 9) | (31u << 16) | (u64{1} << 54) | (u64{1} << 55);
        registers[2] = 1 | (0x0fu << 8); // coherent, IOTLB invalidate register at 0xf8
    }
    u64 get(u32 offset, u32 bytes) {
        require(offset + bytes <= sizeof(registers) && !(offset % bytes), "bounded VT-d MMIO read");
        u64 result = 0; std::memcpy(&result, reinterpret_cast<u8*>(registers) + offset, bytes); return result;
    }
    void put(u32 offset, u32 bytes, u64 value) {
        require(offset + bytes <= sizeof(registers) && !(offset % bytes), "bounded VT-d MMIO write");
        std::memcpy(reinterpret_cast<u8*>(registers) + offset, &value, bytes);
    }
    u64* page_at(u64 physical) {
        if (!(registers[2] & 1)) {
            const auto found = visible.find(physical);
            return found == visible.end() ? nullptr : found->second.data();
        }
        const auto found = pointers.find(physical);
        return found == pointers.end() ? nullptr : found->second;
    }
    translation walk(u64 instance, u64 address) {
        constexpr u64 mask = 0x000ffffffffff000ull;
        if (!(get(0x1c, 4) & (1u << 31))) return {address, 3};
        auto* root = page_at(get(0x20, 8) & mask);
        if (!root || !instance || instance > 65536 || address >= (u64{1} << 39)) return {};
        const u32 bdf = static_cast<u32>(instance - 1);
        const u64 root_entry = root[2 * (bdf >> 8)];
        if (!(root_entry & 1)) return {};
        auto* context = page_at(root_entry & mask);
        if (!context) return {};
        const u64 low = context[2 * (bdf & 255)], high = context[2 * (bdf & 255) + 1];
        if ((low & 0xfff) != 1 || (high & 7) != 1 || !(high & 0xffff00)) return {};
        u64 physical = low & mask; u32 permissions = 3;
        for (u32 shift = 30;; shift -= 9) {
            auto* table = page_at(physical);
            if (!table) return {};
            const u64 entry = table[(address >> shift) & 511];
            permissions &= entry & 3;
            if (!permissions) return {};
            physical = entry & mask;
            if (shift == 12) return {physical | (address & 4095), permissions};
        }
    }
    bool dma(u64 instance, u64 address, bool write) {
        const auto key = std::pair{instance, address & ~u64{4095}};
        auto found = cache.find(key);
        if (found == cache.end()) found = cache.emplace(key, walk(instance, address & ~u64{4095})).first;
        return (found->second.permissions & (write ? 2u : 1u)) != 0;
    }
    static u64 read(void* context, u32 offset, u32 bytes) { return static_cast<model*>(context)->get(offset, bytes); }
    static void write(void* context, u32 offset, u32 bytes, u64 value) {
        auto& m = *static_cast<model*>(context);
        m.put(offset, bytes, value);
        if (offset == 0x18) {
            require(bytes == 4 && m.pauses == 1 && !m.allocations, "translation enabled before allocator use");
            if (value == (1u << 30)) {
                require(m.page_at(m.get(0x20, 8)), "hardware loads an actual reserved root table");
                m.put(0x1c, 4, 1u << 30);
            } else {
                require(value == (1u << 31) && m.contexts == 1 && m.drains == 1,
                        "root-pointer cache invalidations complete before translation enable");
                m.put(0x1c, 4, (1u << 31) | (1u << 30));
            }
        } else if (offset == 0x28) {
            require(value == ((u64{1} << 63) | (u64{1} << 61)) && !(m.get(0xf8, 8) >> 63),
                    "global context invalidation serialized with IOTLB");
            ++m.contexts; m.put(offset, 8, (u64{1} << 61) | (u64{1} << 59));
        } else if (offset == 0xf8) {
            require(value == ((u64{1} << 63) | (u64{1} << 60) | (u64{1} << 49) | (u64{1} << 48)) &&
                    !(m.get(0x28, 8) >> 63), "IOTLB invalidation requests both read and write draining");
            if (m.fail_iotlb) return; // old positive/negative translations stay cached
            ++m.drains; m.cache.clear(); m.put(offset, 8, (u64{1} << 60) | (u64{1} << 57));
        }
    }
    static void wait(void* context) { ++static_cast<model*>(context)->waits; }
    static bool pause(void* context) { ++static_cast<model*>(context)->pauses; return true; }
    static u64 physical(void* context, const void* address) {
        auto& m = *static_cast<model*>(context);
        const u64 result = m.fixed; m.fixed += 4096;
        m.pointers.emplace(result, const_cast<u64*>(static_cast<const u64*>(address)));
        m.visible.emplace(result, page{}); return result;
    }
    static bool allocate(void* context, u64& physical) {
        auto& m = *static_cast<model*>(context);
        if (m.fail_allocation) return false;
        physical = m.next; m.next += 4096;
        auto page = std::make_unique<model::page>();
        m.pointers.emplace(physical, page->data()); m.allocated.emplace(physical, std::move(page));
        m.visible.emplace(physical, model::page{});
        ++m.allocations; return true;
    }
    static void release(void* context, u64 physical) {
        auto& m = *static_cast<model*>(context);
        require(m.allocated.contains(physical) && m.cache.empty(), "page tables released only after full invalidation");
        m.pointers.erase(physical); m.visible.erase(physical); m.allocated.erase(physical); ++m.releases;
    }
    static u64* pointer(void* context, u64 physical) {
        auto& m = *static_cast<model*>(context);
        const auto found = m.pointers.find(physical);
        return found == m.pointers.end() ? nullptr : found->second;
    }
    static void flush(void* context, const void* address, u64 bytes) {
        auto& m = *static_cast<model*>(context);
        const auto begin = reinterpret_cast<u64>(address);
        for (const auto& [physical, pointer] : m.pointers) {
            const auto page_begin = reinterpret_cast<u64>(pointer);
            if (begin >= page_begin && begin - page_begin < 4096) {
                const auto offset = begin - page_begin;
                require(bytes <= 4096 - offset, "cache writeback covers a bounded actual table range");
                std::memcpy(reinterpret_cast<u8*>(m.visible.at(physical).data()) + offset, address, bytes);
                ++m.flushes; return;
            }
        }
        require(false, "cache writeback address belongs to a translation table");
    }
    vtd::transport io() { return {this, read, write, wait, pause, physical, allocate, release, pointer, flush}; }
};
void isolation() {
    model m; vtd::remapper remapper;
    require(remapper.initialize(m.io()) && remapper.active() && !m.allocations, "deny-all initialized without allocator");
    require(!m.dma(9, 0x1000000, false) && !m.dma(10, 0x1000000, true) && !m.dma(257, 0x1000000, false),
            "unassigned functions and buses start blocked");
    require(remapper.allow(9, 0x1000000, 4096, device_dma_direction::to_device) == 0 &&
            m.dma(9, 0x1000000, false) && !m.dma(9, 0x1000000, true) && !m.dma(10, 0x1000000, false) &&
            !m.dma(9, 0x1001000, false), "per-requester identity IOVA with read-only device direction");
    require(remapper.allow(9, 0x1001000, 4096, device_dma_direction::from_device) == 0 &&
            m.dma(9, 0x1001000, true) && !m.dma(9, 0x1001000, false), "from-device grants are device write-only");
    require(remapper.allow(10, 0x2000000, 4096, device_dma_direction::bidirectional) == 0 &&
            m.dma(10, 0x2000000, true) && !m.dma(9, 0x2000000, false), "different owner has separate domain");
    const auto drains = m.drains;
    require(remapper.forbid(9, 0x1000000, 4096) && m.drains == drains + 1 &&
            !m.dma(9, 0x1000000, false) && m.dma(10, 0x2000000, true), "revocation removes cached authorization");
    require(remapper.allow(9, 0x1001000, 4096, device_dma_direction::bidirectional) == device_invalid &&
            remapper.allow(257, 0x3000000, 4096, device_dma_direction::bidirectional) == device_invalid,
            "colliding and out-of-profile mappings do not widen access");
    require(remapper.revoke(9) && !m.dma(9, 0x1001000, true), "context revocation denies every object of one owner");
    require(remapper.revoke(10) && m.allocations == m.releases && m.allocated.empty(), "confirmed revoke frees owned walk tables");
    model invalid; vtd::remapper rejected; invalid.registers[2] &= ~u64{1};
    auto unsupported = invalid.io(); unsupported.flush = nullptr;
    require(!rejected.initialize(unsupported) && !invalid.pauses && !invalid.allocations,
            "noncoherent unit without writeback rejected before hardware ownership changes");
    model noncoherent; vtd::remapper flushed; noncoherent.registers[2] &= ~u64{1};
    require(flushed.initialize(noncoherent.io()) && noncoherent.flushes == 2 &&
            !noncoherent.dma(9, 0x1000000, false), "noncoherent root and context tables written back before enable");
    require(flushed.allow(9, 0x1000000, 4096, device_dma_direction::bidirectional) == 0 &&
            noncoherent.dma(9, 0x1000000, false) && noncoherent.dma(9, 0x1000000, true),
            "noncoherent hardware walks only explicitly written-back table bytes");
    require(flushed.forbid(9, 0x1000000, 4096) && !noncoherent.dma(9, 0x1000000, false) &&
            flushed.revoke(9) && noncoherent.allocations == noncoherent.releases,
            "noncoherent permission removal written back before invalidation and reuse");
}
struct grant_model {
    model hardware;
    vtd::remapper remapper;
    std::map<u64, u64> cpu;
    u64 next = 0x8000000, last = 0, fail_address = 0;
    unsigned data_releases = 0, starts = 0, inspections = 0, maps = 0, allow_calls = 0, reserved_pages = 0;
    bool fail_second_map = false, known_allow_failure = false;
    grant_model() { require(remapper.initialize(hardware.io()), "grant isolation setup"); }
    static bool authorized(void*, u64 issuer, u64 target) { return issuer == 8 && target == 8; }
    static i64 inspect(void* c, u64, u64, device_grants::description& out) {
        ++static_cast<grant_model*>(c)->inspections; out = {}; out.bars[0] = {0xe0000000, 4096}; return 0;
    }
    static bool enable(void*, u64) { return true; }
    static bool start(void* c, u64 instance) {
        auto& m = *static_cast<grant_model*>(c); ++m.starts;
        require(m.hardware.dma(instance, m.last, false) || m.hardware.dma(instance, m.last, true),
                "DMA is permitted only after translation publication and acknowledgment"); return true;
    }
    static bool stop(void*, u64) { return true; }
    static void disable(void*, u64) {}
    static bool allocate(void* c, u32 pages, u64, u64& physical) {
        auto& m = *static_cast<grant_model*>(c); physical = m.last = m.next; m.next += pages * 4096; return true;
    }
    static void release(void* c, u64 physical) {
        auto& m = *static_cast<grant_model*>(c);
        for (const auto& item : m.cpu) require(item.second != physical, "CPU aliases retired before DMA backing release");
        require(!m.hardware.dma(9, physical, false) && !m.hardware.dma(9, physical, true),
                "hardware permission retired before DMA backing release");
        ++m.data_releases;
    }
    static bool map(void* c, u64, u64 address, u64 physical, bool, bool) {
        auto& m = *static_cast<grant_model*>(c);
        if (m.fail_second_map && ++m.maps == 2) return false;
        m.cpu.emplace(address, physical); return true;
    }
    static bool unmap(void* c, u64, u64 address, bool) {
        auto& m = *static_cast<grant_model*>(c);
        if (address == m.fail_address) return false;
        m.cpu.erase(address); return true;
    }
    static bool pinned(void*, u64, u64, u64) { return false; }
    static void cancel(void*, u64, u64, u64) {}
    static void mask(void*, u8) {}
    static bool unmask(void*, u64, u8) { return true; }
    static void wake(void*, u64, i64, const device_output&) {}
    static i64 allow(void* c, u64 id, u64 physical, u64 bytes, device_dma_direction direction) {
        auto& m = *static_cast<grant_model*>(c); ++m.allow_calls;
        return m.known_allow_failure ? device_resources : m.remapper.allow(id, physical, bytes, direction);
    }
    static bool forbid(void* c, u64 id, u64 physical, u64 bytes) {
        return static_cast<grant_model*>(c)->remapper.forbid(id, physical, bytes);
    }
    static bool revoke(void* c, u64 id) { return static_cast<grant_model*>(c)->remapper.revoke(id); }
    static bool page_reserve(void* c, u64, u32 pages) {
        static_cast<grant_model*>(c)->reserved_pages += pages; return true;
    }
    static void page_release(void* c, u64, u32 pages) {
        auto& m = *static_cast<grant_model*>(c);
        require(pages <= m.reserved_pages, "page reservation release is bounded");
        m.reserved_pages -= pages;
    }
    device_grants::backend io() {
        return {this, authorized, inspect, enable, start, stop, disable, allocate, release, map, unmap,
                pinned, cancel, mask, unmask, wake, allow, forbid, revoke, page_reserve, page_release};
    }
};
void grants() {
    const device_grant_input request{8, 9, 7, 0};
    const device_dma_input allocation{8192, 4096, device_dma_direction::bidirectional, 0};
    for (u32 missing = 0; missing < 3; ++missing) {
        grant_model m; auto io = m.io(); device_grants::store grants; device_output out{};
        if (missing == 0) io.dma_allow = nullptr;
        if (missing == 1) io.dma_forbid = nullptr;
        if (missing == 2) io.dma_revoke = nullptr;
        require(grants.grant(io, 8, request, out) == 0, "incomplete provider grant");
        const auto grant = out.token;
        require(grants.dma_allocate(io, 8, grant, allocation, out) == device_denied &&
                !m.last && !m.starts && !m.allow_calls,
                "incomplete DMA provider is denied before allocation or bus mastering");
        require(grants.close(io, 8, grant, false) == 0, "denied provider grant remains closable");
    }
    {
        grant_model m; auto io = m.io(); device_grants::store grants; device_output out{};
        require(grants.grant(io, 8, request, out) == 0, "normal grant"); const auto grant = out.token;
        require(grants.dma_allocate(io, 8, grant, allocation, out) == 0 && m.starts == 1 && !m.reserved_pages,
                "real grant allocation admits only its data pages");
        require(grants.dma_release(io, 8, out.token) == 0 && m.data_releases == 2 && m.cpu.empty(),
                "DMA release waits for CPU and IOTLB completion");
        require(grants.close(io, 8, grant, false) == 0 && m.hardware.allocated.empty(), "close releases domain tables");
        require(!grants.retains_process(8) && !grants.unmapped_dma_pages(8), "successful close retires process binding and charge");
    }
    {
        grant_model m; auto io = m.io(); device_grants::store grants; device_output out{};
        require(grants.grant(io, 8, request, out) == 0, "unknown mapping grant"); const auto grant = out.token;
        m.hardware.fail_iotlb = true;
        require(grants.dma_allocate(io, 8, grant, allocation, out) == device_unknown && !out.token &&
                !m.starts && !m.data_releases && m.cpu.empty() && m.remapper.failed() && !m.reserved_pages,
                "unconfirmed translation publication quarantines unpublished DMA backing");
        require(grants.grant(io, 8, request, out) == device_unknown && m.inspections == 1,
                "quarantined requester cannot be rebound");
    }
    {
        grant_model m; auto io = m.io(); device_grants::store grants; device_output out{};
        require(grants.grant(io, 8, request, out) == 0, "unknown revoke grant"); const auto grant = out.token;
        require(grants.dma_allocate(io, 8, grant, allocation, out) == 0 && !m.reserved_pages,
                "unknown revoke allocation");
        m.hardware.fail_iotlb = true;
        require(grants.dma_release(io, 8, out.token) == device_unknown && !m.data_releases &&
                !m.hardware.allocated.empty(), "failed IOTLB drain keeps both backing and translation tables");
        require(!grants.mapped(8) && grants.retains_process(8) && grants.unmapped_dma_pages(8) == 2,
                "CPU-empty DMA quarantine retains process identity and the complete page charge");
        grants.revoke_process(io, 8);
        require(grants.retains_process(8) && grants.unmapped_dma_pages(8) == 2 && !m.data_releases,
                "repeated process teardown cannot forget a quarantined allocation");
    }
    {
        grant_model m; auto io = m.io(); device_grants::store grants; device_output out{};
        require(grants.grant(io, 8, request, out) == 0, "known mapping refusal grant"); const auto grant = out.token;
        m.known_allow_failure = true;
        require(grants.dma_allocate(io, 8, grant, allocation, out) == device_resources &&
                m.data_releases == 2 && !m.starts && m.cpu.empty() && !m.reserved_pages &&
                grants.close(io, 8, grant, false) == 0,
                "known prepublication refusal rolls back safely");
    }
    for (bool partial_install : {false, true}) {
        grant_model m; auto io = m.io(); device_grants::store grants; device_output out{};
        require(grants.grant(io, 8, request, out) == 0, "CPU retirement failure grant"); const auto grant = out.token;
        m.fail_address = device_window_begin; m.fail_second_map = partial_install;
        if (partial_install)
            require(grants.dma_allocate(io, 8, grant, allocation, out) == device_unknown &&
                    !m.allow_calls && !m.reserved_pages,
                    "partial CPU install with failed rollback never publishes DMA");
        else {
            require(grants.dma_allocate(io, 8, grant, allocation, out) == 0 && !m.reserved_pages,
                    "CPU retirement failure allocation");
            require(grants.close(io, 8, grant, false) == device_unknown, "CPU TLB timeout is not successful close");
        }
        require(!m.data_releases && m.cpu.size() == 1 && grants.mapped(8) &&
                grants.grant(io, 8, request, out) == device_unknown,
                "failed CPU alias retirement retains data, mapping slot and quarantined owner");
        require(grants.retains_process(8) && grants.unmapped_dma_pages(8) == 1,
                "partial CPU rollback charges the remaining alias plus its unmapped DMA backing");
    }
}
}
int main() {
    isolation(); grants();
    std::printf("DMA_ISOLATION_PASS checks=%u default_deny requester_direction cached_revoke unknown_keeps_pages cpu_tlb_quarantine noncoherent_writeback\n", checks);
}
