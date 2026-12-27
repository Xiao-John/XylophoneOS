// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/device_abi.hpp>

namespace xos::virtio_console {
// One live buffer per direction. A short write to the XOS input queue keeps
// ownership of the completed RX buffer until its last byte has been copied.
inline constexpr u16 queue_size = 8;
inline constexpr u32 buffer_size = 256;
struct descriptor { u64 address; u32 length; u16 flags, next; };
struct completion { u32 id, length; };
struct alignas(4096) page {
    descriptor descriptors[queue_size];
    struct { u16 flags, index, heads[queue_size], used_event; } available;
    struct { u16 flags, index; completion entries[queue_size]; u16 available_event; } used;
    u8 data[buffer_size];
};
static_assert(sizeof(descriptor) == 16 && sizeof(completion) == 8 && sizeof(page) == 4096);
static_assert(__builtin_offsetof(page, available) % 2 == 0 && __builtin_offsetof(page, used) % 4 == 0);
inline void barrier() { __atomic_thread_fence(__ATOMIC_SEQ_CST); }

struct input_buffer {
    u32 received, consumed;
    bool empty() const { return consumed == received; }
    u32 remaining() const { return received - consumed; }
    bool advance(i64 count) {
        if (count < 0 || count > remaining()) return false;
        consumed += static_cast<u32>(count);
        return true;
    }
};

struct queue {
    page* memory;
    u64 address;
    u16 head;
    bool receiving;
    bool pending;

    bool submit(u32 length) {
        if (pending || !length || length > buffer_size || (receiving && length != buffer_size) ||
            static_cast<volatile page*>(memory)->used.index != head) return false;
        memory->descriptors[0] = {address + __builtin_offsetof(page, data), length,
                                  static_cast<u16>(receiving ? 2 : 0), 0};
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
        if (entry.id || bytes > (receiving ? buffer_size : 0)) return device_io;
        length = bytes;
        ++head;
        pending = false;
        return 1;
    }
};
}
