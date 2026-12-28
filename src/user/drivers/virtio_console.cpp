// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "virtio_console_queue.hpp"
#include "virtio_stream.hpp"

namespace xos::virtio_console {
namespace {
using namespace virtio_stream;
port<0x10431af4, buffer_size> console;

int serve() {
    auto& rx = console.rx;
    auto& tx = console.tx;
    input_buffer input{};
    u32 retries = 0;
    u64 sent_at = 0;
    u8 bytes[buffer_size];
    for (;;) {
        if (!console.ready()) return 2;
        bool progress = false;
        u32 ignored = 0;
        if (tx.poll(ignored) < 0 || (tx.pending && now() - sent_at >= timeout_ns * 5)) return 3;
        if (!tx.pending) {
            const i64 count = sdk::read(0, bytes, sizeof(bytes));
            if (count < 0 || count > buffer_size) return 4;
            if (count) {
                for (i64 i = 0; i < count; ++i) tx.memory->data[i] = bytes[i];
                if (!console.post(tx, static_cast<u32>(count))) return 5;
                sent_at = now();
                progress = true;
            }
        }
        if (rx.pending && rx.poll(input.received) < 0) return 6;
        if (!rx.pending) {
            if (!input.empty()) {
                const i64 n = sdk::write(1, rx.memory->data + input.consumed, input.remaining());
                if (!input.advance(n)) return 7;
                progress |= n > 0;
            }
            if (input.empty()) {
                input = {};
                if (!console.post(rx, buffer_size)) return 8;
            }
        }
        // Give Xsh a chance to respond to the current burst before sleeping.
        if (progress) retries = 4;
        else if (retries) { --retries; sdk::yield(); }
        else if (!rest()) return 9;
    }
}
}
}
extern "C" int xos_user_main(const xos::startup_info*) {
    using namespace xos::virtio_console;
    const int result = console.initialize() ? serve() : 1;
    console.close();
    return result;
}
