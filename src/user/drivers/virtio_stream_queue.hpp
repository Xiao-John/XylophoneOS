// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/device_abi.hpp>

namespace xos::virtio_stream {
// One live descriptor per direction. Reuse requires a matching used entry.
inline constexpr u16 queue_size = 8;
struct descriptor { u64 address; u32 length; u16 flags, next; };
struct completion { u32 id, length; };
template<u32 capacity>
struct alignas(4096) split_page {
    descriptor descriptors[queue_size];
    struct { u16 flags, index, heads[queue_size], used_event; } available;
    struct { u16 flags, index; completion entries[queue_size]; u16 available_event; } used;
    alignas(8) u8 data[capacity];
};
using page = split_page<256>;
static_assert(sizeof(descriptor) == 16 && sizeof(completion) == 8 && sizeof(page) == 4096);
static_assert(__builtin_offsetof(page, available) % 2 == 0 && __builtin_offsetof(page, used) % 4 == 0);
inline void barrier() { __atomic_thread_fence(__ATOMIC_SEQ_CST); }

template<u32 buffer_size>
struct split_queue {
    using page = split_page<buffer_size>;
    page* memory;
    u64 address;
    u16 head;
    u16 index;
    bool pending;
    bool outbound = false;

    bool receiving() const { return !outbound && index != 1; }

    bool submit(u32 length) {
        if (pending || !length || length > buffer_size || (receiving() && length != buffer_size) ||
            static_cast<volatile page*>(memory)->used.index != head) return false;
        memory->descriptors[0] = {address + __builtin_offsetof(page, data), length,
                                  static_cast<u16>(receiving() ? 2 : 0), 0};
        memory->available.heads[head % queue_size] = 0;
        pending = true;
        barrier();
        *static_cast<volatile u16*>(&memory->available.index) = static_cast<u16>(head + 1);
        barrier();
        return true;
    }
    // 1 = consumed, 0 = still pending, negative = inconsistent device state.
    i64 poll(u32& length) {
        const auto& used = static_cast<volatile page*>(memory)->used;
        const u16 current = used.index;
        if (current == head) return 0;
        barrier();
        if (!pending || static_cast<u16>(current - head) != 1) return device_io;
        const auto& entry = used.entries[head % queue_size];
        const u32 bytes = entry.length;
        if (entry.id || bytes > (receiving() ? buffer_size : 0)) return device_io;
        length = bytes;
        ++head;
        pending = false;
        return 1;
    }
};
}
