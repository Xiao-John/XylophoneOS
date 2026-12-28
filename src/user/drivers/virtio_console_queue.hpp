// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include "virtio_stream_queue.hpp"

namespace xos::virtio_console {
using virtio_stream::queue_size;
inline constexpr u32 buffer_size = 256;
using queue = virtio_stream::split_queue<buffer_size>;
using page = queue::page;

// Preserve the RX buffer across short writes until the last byte is consumed.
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
}
