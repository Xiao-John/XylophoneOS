// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <string.h>
#include <xos/abi_types.hpp>

namespace xos::mwh {

// The broker owns one contiguous VA window per object. Pages are committed on
// growth. Only data lives in the shared pages, never control or reference state.
class linux_memfd {
public:
    static constexpr u32 page = 4096, capacity = 16 * 1024 * 1024;
    static constexpr u32 seal = 1, shrink = 2, grow = 4, write = 8, future_write = 16;
    using page_operation = i64 (*)(u64 address, bool create);

    void open(u8 slot, u64 base, page_operation change, bool allow_sealing) {
        slot_ = slot;
        base_ = base;
        change_ = change;
        seals_ = allow_sealing ? 0 : seal;
        opened_ = true;
    }
    bool active() const { return slot_ != 0; }
    u8 slot() const { return slot_; }
    u32 size() const { return size_; }
    u32 seals() const { return seals_; }
    u64 address(u64 offset) const { return base_ + offset; }
    bool may_write() const { return !(seals_ & (write | future_write)); }
    i64 add_seals(u32 additions) {
        if (additions & ~(seal | shrink | grow | write | future_write)) return -22;
        if (seals_ & seal) return -1;
        // A temporarily read-only view can still be upgraded later.
        if ((additions & write) && writable_views_) return -16;
        seals_ |= additions;
        return 0;
    }

    i64 resize(u64 length, u64 mapped_end = 0) {
        if (static_cast<i64>(length) < 0) return -22;
        if ((length < size_ && (seals_ & shrink)) || (length > size_ && (seals_ & grow))) return -1;
        if (length > capacity) return -27;
        // Truncation through a live shared view requires fault-time SIGBUS.
        if (length < mapped_end) return -16;
        const u32 required = static_cast<u32>((length + page - 1) / page);
        const u32 before = pages_;
        while (pages_ < required) {
            const auto error = change_(address(pages_ * page), true);
            if (error) return discard_to(before) ? -4096 : error;
            ++pages_;
        }
        if (discard_to(required)) return -4096;
        // A short new last page must not reveal old bytes on regrowth.
        if (length < size_ && length % page)
            memset(reinterpret_cast<void*>(address(length)), 0, page - length % page);
        size_ = static_cast<u32>(length);
        return 0;
    }

    i64 read_at(u64 position, void* output, u64 length) const {
        if (static_cast<i64>(position) < 0) return -22;
        if (position >= size_ || !length) return 0;
        const auto available = size_ - position;
        const auto count = length < available ? length : available;
        memcpy(output, reinterpret_cast<const void*>(address(position)), count);
        return static_cast<i64>(count);
    }
    i64 write_at(u64 position, const void* input, u64 length) {
        if (static_cast<i64>(position) < 0) return -22;
        if (!length) return 0;
        if (!may_write()) return -1;
        if (position >= capacity || length > capacity - position) return -27;
        if (position + length > size_) {
            const auto error = resize(position + length);
            if (error) return error;
        }
        memcpy(reinterpret_cast<void*>(address(position)), input, length);
        return static_cast<i64>(length);
    }

    // The final description can disappear while views remain, or vice versa.
    // Duplicate descriptors and queued rights share that one description.
    void retain_view(bool writable) {
        ++views_;
        if (writable) ++writable_views_;
    }
    i64 release_view(bool writable) {
        if (!views_ || (writable ? !writable_views_ : views_ == writable_views_)) return -4096;
        --views_;
        if (writable) --writable_views_;
        return retire();
    }
    i64 close() {
        if (!opened_) return -4096;
        opened_ = false;
        return retire();
    }

private:
    u64 base_ = 0;
    page_operation change_ = nullptr;
    u32 size_ = 0, pages_ = 0, seals_ = 0, views_ = 0, writable_views_ = 0;
    u8 slot_ = 0;
    bool opened_ = false;

    i64 discard_to(u32 keep) {
        while (pages_ > keep) {
            if (change_(address((pages_ - 1) * page), false)) return -4096;
            --pages_;
        }
        return 0;
    }
    i64 retire() {
        if (opened_ || views_) return 0;
        if (discard_to(0)) return -4096;
        *this = {};
        return 0;
    }
};
}
