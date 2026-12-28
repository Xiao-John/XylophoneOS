// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <cassert>
#include <cstdio>
#include <cstring>
#include "xew_command.hpp"
#include "virtio_socket_wire.hpp"

using namespace xos;

namespace {
void messages() {
    using namespace xew;
    header h{signature, version, 3, 0, 1, max_payload};
    assert(h.valid(1) && !h.valid(2));
    ++h.length;
    assert(!h.valid(1));
    h.length = 0;
    h.flags = 1;
    assert(!h.valid(1));
    h.flags = 0;
    h.type |= response_bit;
    assert(!h.valid(1));
    h.type = 7;
    assert(h.valid(1) && static_cast<operation>(h.type) == operation::open_console);
    h.type = 8;
    assert(h.valid(1) && static_cast<operation>(h.type) == operation::exec_stdin);
    ++h.type;
    assert(h.valid(1) && static_cast<operation>(h.type) == operation::memory);
    ++h.type;
    assert(!h.valid(1));
    h.type = 1;
    h.id = ~u64{0};
    assert(!h.valid(h.id));
    h.id = 0;
    assert(!h.valid(0));
    u8 valid[]{3, 0, 0, 0, 'd', 'e', 'm', 'o', 0, 'a', ' ', 'b', 0, 0};
    arguments args{};
    assert(args.parse(valid, sizeof(valid)) && !std::strcmp(args.path, "/xew/demo") &&
           args.count == 3 && !std::strcmp(args.values[1], "a b") && !*args.values[2]);
    for (u32 i = 0; i < sizeof(valid); ++i) assert(!args.parse(valid, i));
    command request{};
    u8 body[max_payload + 1]{sizeof(valid)};
    std::memcpy(body + 4, valid, sizeof(valid));
    const u32 prefix = 4 + sizeof(valid);
    for (u32 i = 0; i < prefix; ++i) assert(!request.parse(operation::exec_stdin, body, i));
    assert(request.parse(operation::exec_stdin, body, prefix) && !request.input_bytes);
    body[prefix] = 0xff;
    body[prefix + max_stdin - 1] = 0xa5;
    assert(request.parse(operation::exec_stdin, body, prefix + max_stdin));
    assert(request.input_bytes == max_stdin && request.input[0] == 255 && request.input[1] == 0 &&
           request.input[max_stdin - 1] == 0xa5 && !std::strcmp(request.args.values[1], "a b"));
    assert(!request.parse(operation::exec_stdin, body, prefix + max_stdin + 1));
    assert(!request.parse(operation::exec_stdin, body, sizeof(body)));
    assert(!request.parse(operation::execute, body, prefix + 1));
    assert(!request.parse(operation::query, body, prefix));
    assert(request.parse(operation::execute, valid, sizeof(valid)) && !request.input && !request.input_bytes);
    const u32 bad_sizes[]{0, 1, sizeof(valid) + 1, ~u32{0}};
    for (u32 size : bad_sizes) {
        std::memcpy(body, &size, 4);
        assert(!request.parse(operation::exec_stdin, body, prefix + 1));
    }
    valid[0] = 2;
    assert(!args.parse(valid, sizeof(valid)));
    valid[0] = 3;
    valid[9] = 0xff;
    assert(!args.parse(valid, sizeof(valid)));
    u8 oversized[261]{1};
    std::memset(oversized + 4, 'a', 256);
    assert(!args.parse(oversized, sizeof(oversized)));
    const char* rejected[]{"", ".", "..", "/absolute", "a/../b", ".hidden", "dir\\path", "a:", "a.", "A B", "xos.TMP", "XOSabc.TmP"};
    for (auto* name : rejected) assert(!file_name(reinterpret_cast<const u8*>(name), std::strlen(name)));
    assert(!file_name(reinterpret_cast<const u8*>("a\0b"), 3));
}

void stream() {
    using namespace virtio_socket;
    flow f{3, 4050, 0, 0, 0, 0, false};
    header h{host_cid, 3, 4050, local_port, 0, 1, operation::response, 0, 4096, 0};
    assert(!f.accept(h, 0));
    h.destination = 4;
    assert(!f.accept(h, sizeof(h)));
    h.destination = 3;
    assert(f.accept(h, sizeof(h)) && f.available() == 4096 && !f.accept(h, sizeof(h)));
    h.op = operation::data;
    h.length = 17;
    assert(f.accept(h, sizeof(h) + 17) && !f.accept(h, sizeof(h) + 18));
    h.length = capacity + 1;
    assert(!f.accept(h, sizeof(h) + h.length));
    h.length = 0;
    h.op = operation::credit;
    f.sent = 4096;
    assert(f.available() == 0);
    h.forwarded = 4097;
    assert(!f.accept(h, sizeof(h)));
    h.forwarded = 4095;
    assert(f.accept(h, sizeof(h)) && f.available() == 4095);
    h.forwarded = 4094;
    assert(!f.accept(h, sizeof(h)));
    f.sent = 5; f.peer_forwarded = ~u32{0} - 4;
    h.forwarded = 3;
    assert(f.accept(h, sizeof(h)) && f.available() == 4094);
    h.type = 2;
    assert(!f.accept(h, sizeof(h)));
    h.type = 1; h.flags = 3;
    assert(!f.accept(h, sizeof(h)));
    h.op = operation::shutdown;
    assert(f.accept(h, sizeof(h)));
    h.flags = 4;
    assert(!f.accept(h, sizeof(h)));
    h.flags = 0;
    assert(!f.accept(h, sizeof(h)));
    h.op = static_cast<operation>(8);
    assert(!f.accept(h, sizeof(h)));
    h.op = operation::credit;
    h.length = 1;
    assert(!f.accept(h, sizeof(h) + 1));
}
}

int main() {
    messages();
    stream();
    std::puts("[xew] bounded XEW1 frames, argv, filenames, CID and credit wrap PASS");
}
