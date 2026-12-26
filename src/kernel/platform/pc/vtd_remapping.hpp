// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/device_abi.hpp>

namespace xos::vtd {
// Legacy VT-d second-level translation, explicit table coherency, 39-bit walk and
// DMA32 IOVAs. Root-bus PCI functions each receive a separate domain. Other
// buses, unassigned functions and every unmapped page remain non-present.
struct transport {
    void* context;
    u64 (*read)(void*, u32 offset, u32 bytes);
    void (*write)(void*, u32 offset, u32 bytes, u64 value);
    void (*wait)(void*);
    bool (*pause_devices)(void*);
    u64 (*physical)(void*, const void*);
    bool (*allocate)(void*, u64& physical);
    void (*release)(void*, u64 physical);
    u64* (*pointer)(void*, u64 physical);
    void (*flush)(void*, const void*, u64 bytes) = nullptr;
};
class remapper {
    static constexpr u32 page_bytes = 4096, domain_limit = 16, table_limit = 64, poll_limit = 1000000;
    static constexpr u64 address_mask = 0x000ffffffffff000ull;
    struct domain {
        u64 instance = 0, root = 0;
        u64 tables[table_limit]{};
        u32 table_count = 0, mapped_pages = 0;
    };
    alignas(4096) u64 roots_[512]{};
    alignas(4096) u64 contexts_[512]{};
    domain domains_[domain_limit]{};
    transport io_{};
    u32 iotlb_ = 0;
    bool attempted_ = false, enabled_ = false, failed_ = false, coherent_ = true;
    void barrier() { __atomic_thread_fence(__ATOMIC_SEQ_CST); }
    void synchronize(const void* address, u64 bytes) {
        barrier();
        if (!coherent_) io_.flush(io_.context, address, bytes);
        barrier();
    }
    u64 read(u32 offset, u32 bytes = 8) { return io_.read(io_.context, offset, bytes); }
    void write(u32 offset, u64 value, u32 bytes = 8) { io_.write(io_.context, offset, bytes, value); }
    bool poison() { failed_ = true; return false; }
    bool wait(u32 offset, u64 mask, u64 expected, u32 bytes = 8) {
        for (u32 n = 0; n < poll_limit; ++n) {
            const u64 value = read(offset, bytes);
            if (value == (bytes == 4 ? u64{~u32{0}} : ~u64{0})) return poison();
            if ((value & mask) == expected) return true;
            io_.wait(io_.context);
        }
        return poison();
    }
    bool invalidate() {
        constexpr u64 busy = u64{1} << 63;
        barrier();
        if ((read(0x28) & busy) || (read(iotlb_) & busy)) return poison();
        // Context invalidation must finish before IOTLB invalidation. Check
        // actual granularity, not merely that the request bit became clear.
        write(0x28, busy | (u64{1} << 61));
        if (!wait(0x28, busy, 0) || ((read(0x28) >> 59) & 3) != 1) return poison();
        write(iotlb_, busy | (u64{1} << 60) | (u64{1} << 49) | (u64{1} << 48));
        if (!wait(iotlb_, busy, 0) || ((read(iotlb_) >> 57) & 3) != 1) return poison();
        barrier(); return true;
    }
    domain* find(u64 instance, bool create) {
        domain* free = nullptr;
        for (auto& item : domains_) {
            if (item.instance == instance) return &item;
            if (!item.instance && !free) free = &item;
        }
        if (!create || !free) return nullptr;
        free->instance = instance;
        return free;
    }
    static bool valid_page(u64 physical) {
        return physical && !(physical & 4095) && physical < (u64{1} << 32);
    }
    u64 new_table(domain& owner) {
        if (owner.table_count == table_limit) return 0;
        u64 physical = 0;
        if (!io_.allocate(io_.context, physical)) return 0;
        auto* bytes = io_.pointer(io_.context, physical);
        if (!valid_page(physical) || !bytes) { io_.release(io_.context, physical); return 0; }
        for (u32 n = 0; n < 512; ++n) bytes[n] = 0;
        synchronize(bytes, page_bytes);
        owner.tables[owner.table_count++] = physical;
        return physical;
    }
    u64* leaf(domain& owner, u64 address, bool create) {
        if (!owner.root) {
            if (!create || !(owner.root = new_table(owner))) return nullptr;
        }
        u64 current = owner.root;
        for (u32 shift = 30; shift > 12; shift -= 9) {
            auto* entries = io_.pointer(io_.context, current);
            if (!entries) return nullptr;
            auto& entry = entries[(address >> shift) & 511];
            if (!entry) {
                if (!create) return nullptr;
                const u64 page = new_table(owner);
                if (!page) return nullptr;
                barrier(); entry = page | 3;
                synchronize(&entry, sizeof(entry));
            }
            if ((entry & ~address_mask) != 3) return nullptr;
            current = entry & address_mask;
        }
        auto* entries = io_.pointer(io_.context, current);
        return entries ? &entries[(address >> 12) & 511] : nullptr;
    }
    static bool range(u64 instance, u64 physical, u64 bytes) {
        return instance && instance <= 256 && valid_page(physical) && bytes && !(bytes & 4095) &&
            bytes <= u64{device_dma_max_pages} * page_bytes && bytes <= (u64{1} << 32) - physical;
    }
public:
    bool initialize(const transport& io) {
        if (attempted_) return false;
        attempted_ = true;
        if (!io.read || !io.write || !io.wait || !io.pause_devices || !io.physical ||
            !io.allocate || !io.release || !io.pointer) return false;
        io_ = io;
        const u64 cap = read(8), ext = read(0x10), status = read(0x1c, 4);
        coherent_ = (ext & 1) != 0;
        // No firmware-owned translation/IRQ/QI state is replaced. This profile
        // needs coherent or explicitly flushed tables and hardware draining.
        if (!(cap & (u64{1} << 9)) || ((cap >> 16) & 63) < 31 ||
            !(cap & (u64{1} << 54)) || !(cap & (u64{1} << 55)) ||
            (cap & 16) || !(cap & 7) || (cap & 7) == 7 || (!coherent_ && !io_.flush) ||
            (status & 0x96000000u) || ((cap & 0x60) && (read(0x64, 4) & 0x80000001u))) return false;
        iotlb_ = static_cast<u32>((ext >> 8) & 1023) * 16 + 8;
        if (iotlb_ < 0x88 || iotlb_ + 8 > page_bytes) return false;
        const u64 root = io_.physical(io_.context, roots_), context = io_.physical(io_.context, contexts_);
        if (!valid_page(root) || !valid_page(context) || root == context) return false;
        for (auto& item : roots_) item = 0;
        for (auto& item : contexts_) item = 0;
        roots_[0] = context | 1; // all 256 context entries remain absent
        synchronize(contexts_, sizeof(contexts_));
        synchronize(roots_, sizeof(roots_));
        if (!io_.pause_devices(io_.context)) return false;
        write(0x38, read(0x38, 4) | (1u << 31), 4); // masked fault interrupt, no unbound MSI
        barrier(); write(0x20, root);
        write(0x18, 1u << 30, 4);
        if (!wait(0x1c, 1u << 30, 1u << 30, 4) || !invalidate()) return false;
        write(0x18, 1u << 31, 4);
        if (!wait(0x1c, 1u << 31, 1u << 31, 4)) return false;
        enabled_ = true;
        return true;
    }
    bool active() const { return enabled_ && !failed_; }
    bool failed() const { return failed_; }
    i64 allow(u64 instance, u64 physical, u64 bytes, device_dma_direction direction) {
        if (!active()) return device_unknown;
        const u64 permissions = static_cast<u64>(direction);
        if (!range(instance, physical, bytes) || permissions < 1 || permissions > 3) return device_invalid;
        domain* owner = find(instance, true);
        const u32 pages = static_cast<u32>(bytes / page_bytes);
        if (!owner || pages > device_dma_max_pages - owner->mapped_pages) return device_resources;
        // Allocate all walk tables and reject collisions before any data page
        // becomes visible. Empty tables stay owned until grant revocation.
        for (u64 n = 0; n < bytes; n += page_bytes) {
            const auto* entry = leaf(*owner, physical + n, true);
            if (!entry) return device_resources;
            if (*entry) return device_invalid;
        }
        for (u64 n = 0; n < bytes; n += page_bytes) {
            auto* entry = leaf(*owner, physical + n, false);
            *entry = (physical + n) | permissions;
            synchronize(entry, sizeof(*entry));
        }
        const u32 slot = static_cast<u32>(owner - domains_);
        contexts_[2 * (instance - 1) + 1] = 1 | (u64{slot + 1} << 8); // AGAW 39, unique nonzero DID
        barrier(); contexts_[2 * (instance - 1)] = owner->root | 1; // second-level translation, present last
        synchronize(contexts_ + 2 * (instance - 1), 16);
        owner->mapped_pages += pages;
        return invalidate() ? 0 : device_unknown;
    }
    bool forbid(u64 instance, u64 physical, u64 bytes) {
        if (!active() || !range(instance, physical, bytes)) return false;
        domain* owner = find(instance, false);
        if (!owner || bytes / page_bytes > owner->mapped_pages) return false;
        for (u64 n = 0; n < bytes; n += page_bytes) {
            const auto* entry = leaf(*owner, physical + n, false);
            if (!entry || !(*entry & 3) || (*entry & address_mask) != physical + n) return false;
        }
        for (u64 n = 0; n < bytes; n += page_bytes) {
            auto* entry = leaf(*owner, physical + n, false);
            *entry = 0;
            synchronize(entry, sizeof(*entry));
        }
        owner->mapped_pages -= static_cast<u32>(bytes / page_bytes);
        return invalidate(); // only completed read/write draining permits reuse
    }
    bool revoke(u64 instance) {
        if (!active()) return false;
        if (!instance || instance > 256) return true; // this profile never creates such a domain
        domain* owner = find(instance, false);
        if (!owner) return true;
        contexts_[2 * (instance - 1)] = 0;
        barrier(); contexts_[2 * (instance - 1) + 1] = 0;
        synchronize(contexts_ + 2 * (instance - 1), 16);
        if (!invalidate()) return false;
        for (u32 n = 0; n < owner->table_count; ++n) io_.release(io_.context, owner->tables[n]);
        *owner = {};
        return true;
    }
};
}
