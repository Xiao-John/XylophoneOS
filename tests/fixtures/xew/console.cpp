// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <cassert>
#include <cstdio>
#include "virtio_console_queue.hpp"

using namespace xos;
using namespace xos::virtio_console;

int main() {
    page memory{};
    queue rx{&memory, 0x2000, 0, true, false};
    u32 bytes = 0;
    assert(!rx.submit(0) && !rx.submit(buffer_size - 1) && !rx.submit(buffer_size + 1));
    for (u32 i = 0; i < 65538; ++i) {
        assert(rx.submit(buffer_size) && !rx.submit(buffer_size));
        assert(memory.available.index == static_cast<u16>(i + 1) && memory.available.heads[i % queue_size] == 0);
        assert(memory.descriptors[0].flags == 2 && memory.descriptors[0].length == buffer_size);
        assert(rx.poll(bytes) == 0 && rx.pending);
        memory.used.entries[i % queue_size] = {0, i % (buffer_size + 1)};
        ++memory.used.index;
        assert(rx.poll(bytes) == 1 && !rx.pending && bytes == i % (buffer_size + 1));
        assert(rx.poll(bytes) == 0);
    }
    assert(rx.submit(buffer_size));
    auto& entry = memory.used.entries[rx.head % queue_size];
    ++memory.used.index;
    entry = {1, 1};
    assert(rx.poll(bytes) == device_io && rx.pending);
    entry = {0, buffer_size + 1};
    assert(rx.poll(bytes) == device_io && rx.pending);
    entry = {0, 1};
    ++memory.used.index;
    assert(rx.poll(bytes) == device_io && rx.pending);
    queue tx{&memory, 0x3000, memory.used.index, false, false};
    assert(tx.submit(1) && !memory.descriptors[0].flags);
    auto& sent = memory.used.entries[tx.head % queue_size];
    sent = {0, 1};
    ++memory.used.index;
    assert(tx.poll(bytes) == device_io);
    sent = {0, 0};
    assert(tx.poll(bytes) == 1 && !bytes);
    ++memory.used.index;
    assert(tx.poll(bytes) == device_io && !tx.submit(1));
    input_buffer input{256, 0};
    assert(input.advance(7) && !input.empty() && input.remaining() == 249);
    assert(input.advance(0) && !input.advance(-1) && !input.advance(250) && input.remaining() == 249);
    assert(input.advance(249) && input.empty());
    std::puts("[xew] split queue wrap, ownership, completion and partial writes PASS");
}
