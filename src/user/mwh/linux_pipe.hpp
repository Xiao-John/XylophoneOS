// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/abi_types.hpp>

namespace xos::mwh {

// The descriptor table owns one open description per end. Aliases, queued
// rights and blocked operations keep that end open until its final release.
class linux_pipe {
public:
    static constexpr u32 capacity = 4096; // Also PIPE_BUF in the x86-64 profile.

private:
    friend class linux_descriptors;
    friend struct linux_description;
    u8 bytes_[capacity];
    u32 head_ = 0, used_ = 0;
    bool reader_ = false, writer_ = false;

    void open() {
        head_ = used_ = 0;
        reader_ = writer_ = true;
    }
    void release(bool writer) {
        if (writer) writer_ = false;
        else reader_ = false;
    }
    u32 ready(bool writer) const {
        if (writer)
            return (used_ < capacity ? 0x104u : 0u) | (reader_ ? 0u : 8u);
        return (used_ ? 0x41u : 0u) | (writer_ ? 0u : 0x10u);
    }
    i64 amount(bool write, u64 size) const {
        if (!size) return 0;
        if (write && !reader_) return -32;
        if (!write && !used_ && !writer_) return 0;
        const u32 available = write ? capacity - used_ : used_;
        if (!available || (write && size <= capacity && size > available)) return -11;
        return static_cast<i64>(size < available ? size : available);
    }
    template<class Copy>
    i64 transfer(bool write, u32 count, Copy copy) {
        const u32 start = write ? (head_ + used_) % capacity : head_;
        const u32 first = count < capacity - start ? count : capacity - start;
        const u32 second = count - first;
        // A failed copy can only have written into unused ring storage or
        // the caller's output. Publish or consume bytes after both copies.
        if (copy(0, bytes_ + start, first, !write) != first ||
            (second && copy(first, bytes_, second, !write) != second)) return -14;
        if (write) {
            used_ += count;
        } else {
            head_ = (head_ + count) % capacity;
            used_ -= count;
        }
        return count;
    }
};
}
